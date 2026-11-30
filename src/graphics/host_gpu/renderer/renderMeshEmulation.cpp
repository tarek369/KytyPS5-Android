#include "common/alignment.h"
#include "common/assert.h"
#include "common/logging/log.h"
#include "common/emulatorConfig.h"
#include "common/perfWaits.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/vulkanDebugLabel.h"
#include "graphics/host_gpu/renderer/cache/bufferCache.h"
#include "graphics/host_gpu/renderer/cache/meshEmulationRing.h"
#include "graphics/host_gpu/renderer/commandScheduler.h"
#include "graphics/host_gpu/renderer/liveKnobs.h"
#include "graphics/host_gpu/renderer/meshMerge.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineCache.h"
#include "graphics/host_gpu/renderer/pipeline/shaderResourceBarrier.h"
#include "graphics/host_gpu/renderer/render.h"
#include "graphics/host_gpu/renderer/renderContext.h"
#include "graphics/host_gpu/renderer/renderIndirect.h"
#include "graphics/shader/recompiler/ir/MeshEmulationLayout.h"
#include "graphics/shader/recompiler/ir/ShaderIR.h"
#include "graphics/shader/meshStats.h"
#include "graphics/shader/shader.h"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <set>
#include <string>

namespace Libs::Graphics {

namespace {

using ShaderRecompiler::IR::PushData;

bool MeshRingTraceEnabled() {
	static const bool enabled = [] {
		const char* value = std::getenv("KYTY_MESH_RING_TRACE");
		return value != nullptr && std::strcmp(value, "1") == 0;
	}();
	return enabled;
}

struct MeshEmulationSizes {
	uint64_t vertex_bytes = 0;
	uint64_t index_bytes  = 0;
	uint32_t index_count  = 0;
};

MeshEmulationSizes MeshEmulationOutputSizes(const ShaderVertexInputInfo& mesh_input,
                                            uint64_t                     slots) {
	const auto& mesh   = mesh_input.mesh;
	const auto  layout = ShaderRecompiler::IR::BuildMeshEmulationLayout(
        std::span<const ShaderRecompiler::IR::StageOutput>(mesh_input.stage.program->info.outputs));
	const uint64_t indices =
	    slots * mesh.max_primitives * ShaderRecompiler::IR::MeshEmulationIndexDwords;
	if (indices > std::numeric_limits<uint32_t>::max()) {
		EXIT("mesh emulation: draw of %" PRIu64 " workgroups needs %" PRIu64
		     " indices, more than one indexed draw takes\n",
		     slots, indices);
	}
	return {.vertex_bytes = slots * mesh.max_vertices * layout.stride_dwords * sizeof(uint32_t),
	        .index_bytes  = indices * sizeof(uint32_t),
	        .index_count  = static_cast<uint32_t>(indices)};
}

// The values of the descriptors a write list binds: two lists with the same words bind the same
// resources the same way.
void AppendDescriptorSignature(std::vector<uint64_t>&                  out,
                               std::span<const vk::WriteDescriptorSet> writes) {
	const auto handle = [](auto native) {
		return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(native));
	};
	out.clear();
	for (const auto& write: writes) {
		out.push_back(uint64_t {write.dstBinding} | (uint64_t {write.descriptorCount} << 32u) |
		              (uint64_t {static_cast<uint32_t>(write.descriptorType)} << 48u));
		for (uint32_t i = 0; i < write.descriptorCount; i++) {
			if (write.pBufferInfo != nullptr) {
				const auto& info = write.pBufferInfo[i];
				out.insert(out.end(), {handle(static_cast<VkBuffer>(info.buffer)), info.offset,
				                       info.range});
			}
			if (write.pImageInfo != nullptr) {
				const auto& info = write.pImageInfo[i];
				out.insert(out.end(), {handle(static_cast<VkSampler>(info.sampler)),
				                       handle(static_cast<VkImageView>(info.imageView)),
				                       static_cast<uint64_t>(info.imageLayout)});
			}
		}
	}
}

// Why a draw could not join the previous dispatch (logged now and then).
enum class MergeMiss : uint8_t {
	NoBatch, Buffer, Epoch, Program, Full, RingReuse, RingBuffer, Bindings, Writes, Count
};

// Most workgroups one merged dispatch is recorded with (the unused ones return at once).
constexpr uint32_t kMaxMergeGroups = 1024;

constexpr std::array<const char*, static_cast<size_t>(MergeMiss::Count)> kMergeMissNames {
    "no-batch", "cmdbuf", "pass-end", "program", "full", "ring-reuse", "ring-grew",
    "bindings", "writes"};

// Diagnostics for MergeMiss::Bindings: which descriptor differs from the open batch's.
void LogBindingsMiss(const std::vector<uint64_t>& old_words, const std::vector<uint64_t>& new_words,
                     std::span<const vk::WriteDescriptorSet> writes, uint64_t hash,
                     Common::PerfStats::Counter& detail) {
	size_t diff = 0;
	while (diff < old_words.size() && diff < new_words.size() && old_words[diff] == new_words[diff]) {
		diff++;
	}
	size_t word = 0;
	for (const auto& write: writes) {
		const size_t elements = write.descriptorCount;
		const size_t width    = write.pBufferInfo != nullptr ? 3u : (write.pImageInfo != nullptr ? 3u : 0u);
		const size_t end      = word + 1u + elements * width;
		if (diff < end) {
			if (write.descriptorType == vk::DescriptorType::eUniformBuffer) {
				detail = Common::PerfStats::Counter::MergeMissBindingsUbo;
			}
			static std::atomic_uint32_t s_logged = 0;
			if (s_logged.fetch_add(1, std::memory_order_relaxed) >= 60u) {
				return;
			}
			const size_t element = diff > word ? (diff - word - 1u) / std::max<size_t>(width, 1u) : 0u;
			const size_t field   = diff > word ? (diff - word - 1u) % std::max<size_t>(width, 1u) : 0u;
			LOGF("[mesh-merge] MS=0x%016" PRIx64 " bindings differ at binding %u type %u element %zu "
			     "field %zu: 0x%" PRIx64 " -> 0x%" PRIx64 " (words %zu/%zu)\n",
			     hash, write.dstBinding, static_cast<uint32_t>(write.descriptorType), element,
			     field, diff < old_words.size() ? old_words[diff] : 0u,
			     diff < new_words.size() ? new_words[diff] : 0u, old_words.size(), new_words.size());
			return;
		}
		word = end;
	}
	LOGF("[mesh-merge] bindings differ past the writes (%zu/%zu words)\n", old_words.size(),
	     new_words.size());
}

void NoteMergeOutcome(bool joined, MergeMiss miss, Common::PerfStats::Counter detail) {
	if (!joined) {
		Common::PerfStats::Count(detail);
	}
	static std::array<std::atomic_uint64_t, static_cast<size_t>(MergeMiss::Count)> misses {};
	static std::atomic_uint64_t draws = 0, hits = 0;
	if (joined) {
		hits.fetch_add(1, std::memory_order_relaxed);
	} else {
		misses[static_cast<size_t>(miss)].fetch_add(1, std::memory_order_relaxed);
	}
	if (draws.fetch_add(1, std::memory_order_relaxed) % 20000u == 19999u) {
		std::string line;
		for (size_t i = 0; i < misses.size(); i++) {
			line += std::string(" ") + kMergeMissNames[i] + "=" +
			        std::to_string(misses[i].load(std::memory_order_relaxed));
		}
		LOGF("[mesh-merge] draws=%" PRIu64 " joined=%" PRIu64 " new-dispatch:%s\n", draws.load(),
		     hits.load(), line.c_str());
	}
}

} // namespace

// What differs between a direct and an indirect emulated mesh dispatch.
struct MeshDispatchSource {
	std::span<const uint32_t>             draw_data; // direct: the draw prefix
	uint32_t                              groups    = 0;
	uint32_t                              instances = 0;
	const IndirectDrawFixup::MeshRecords* indirect  = nullptr;
};

RenderExecutor::EmulatedMeshDraw RenderExecutor::DispatchEmulatedMesh(
    CommandBuffer& buffer, const ShaderVertexInputInfo& mesh_input,
    const ShaderProgram& mesh_program, PreparedBindings& mesh_bindings,
    std::span<const uint32_t> draw_data, uint32_t groups, uint32_t instances) {
	EXIT_IF(draw_data.size() != PushData::MeshDrawDwordCount || groups == 0 || instances == 0);
	if (mesh_input.mesh.merge) {
		return RecordMergedMesh(buffer, mesh_input, mesh_program, mesh_bindings, draw_data, groups,
		                        instances);
	}
	return RecordEmulatedMesh(buffer, mesh_input, mesh_program, mesh_bindings,
	                          {.draw_data = draw_data, .groups = groups, .instances = instances});
}

RenderExecutor::EmulatedMeshDraw RenderExecutor::DispatchEmulatedMeshIndirect(
    CommandBuffer& buffer, const ShaderVertexInputInfo& mesh_input,
    const ShaderProgram& mesh_program, PreparedBindings& mesh_bindings,
    const IndirectDrawArgs& args, const IndirectDrawSources& sources) {
	const auto& mesh = mesh_input.mesh;
	EXIT_IF(mesh.primitives_per_group == 0 || mesh.fast_launch);
	// The most workgroups one instance can take: every index of INDEX_BUFFER_SIZE drawn.
	const auto primitives = mesh.InputPrimitiveCount(args.index_buffer_size);
	const auto groups     = primitives == 0 ? 1u : (primitives - 1u) / mesh.primitives_per_group + 1u;
	// Outputs of one workgroup slot, and at most a quarter of the mesh ring for one draw.
	const auto     slot_bytes = MeshEmulationOutputSizes(mesh_input, 1);
	const uint64_t per_slot   = slot_bytes.vertex_bytes + slot_bytes.index_bytes;
	const uint64_t max_slots  = std::max<uint64_t>(
        1u, MeshEmulationRing::InitialSize / 4u / std::max<uint64_t>(per_slot, 1u));
	const IndirectDrawFixup::MeshShape shape {
	    .primitive_size       = mesh.InputPrimitiveSize(),
	    .primitive_step       = mesh.InputPrimitiveStep(),
	    .primitives_per_group = mesh.primitives_per_group,
	    .indices_per_group    = slot_bytes.index_count,
	    .slots = m_indirect_fixup->MeshSlots(groups, static_cast<uint32_t>(
	                                                     std::min<uint64_t>(max_slots, UINT32_MAX))),
	};
	const auto records = m_indirect_fixup->RecordMesh(buffer, args, sources, shape);
	auto       draw    = RecordEmulatedMesh(buffer, mesh_input, mesh_program, mesh_bindings,
	                                        {.groups = shape.slots, .instances = 1, .indirect = &records});
	draw.draw_buffer = records.buffer;
	draw.draw_offset = records.draw_offset;
	return draw;
}

RenderExecutor::EmulatedMeshDraw RenderExecutor::RecordMergedMesh(
    CommandBuffer& buffer, const ShaderVertexInputInfo& mesh_input,
    const ShaderProgram& mesh_program, PreparedBindings& mesh_bindings,
    std::span<const uint32_t> draw_data, uint32_t groups, uint32_t instances) {
	using ShaderRecompiler::IR::MeshMergeCountDword;
	using ShaderRecompiler::IR::MeshMergeEndsDword;
	using ShaderRecompiler::IR::MeshMergeTotalDword;
	using ShaderRecompiler::IR::MeshMergeHeaderBytes;
	using ShaderRecompiler::IR::MeshMergeRecordBytes;
	using ShaderRecompiler::IR::MeshMergeRecordDwords;
	auto& pipeline =
	    m_context.GetPipelineCache().GetMeshEmulationPipeline(mesh_input, mesh_program);
	const auto sizes = MeshEmulationOutputSizes(mesh_input, uint64_t {groups} * instances);
	const auto index_offset = Common::AlignUp(sizes.vertex_bytes, MeshEmulationRing::Alignment);
	auto&      ring         = m_context.GetBufferCache().GetMeshEmulationRing();
	const auto output       = ring.Reserve(index_offset + sizes.index_bytes);
	if (MeshRingTraceEnabled()) {
		LOGF("[ring-trace] tick=%" PRIu64 " MS=%016" PRIx64 " off=0x%" PRIx64 " size=0x%" PRIx64
		     " cap=0x%" PRIx64 " reuse=%d pass_open=%d indirect=0 merge=1\n",
		     m_context.GetCommandScheduler().CurrentTick(), mesh_input.stage.program->shader_hash,
		     output.offset, index_offset + sizes.index_bytes, ring.Capacity(),
		     output.reuses_current ? 1 : 0, buffer.IsRendering() ? 1 : 0);
	}

	// Image transitions and the descriptor writes first: what they bind decides whether the
	// draw can join the open dispatch. It reads the same resources then, so nothing is recorded.
	PreparedBindings* stage = &mesh_bindings;
	PrepareBindingWrites(buffer, vk::PipelineBindPoint::eCompute, pipeline, std::span {&stage, 1u});

	// The record the draw's workgroups read: the push data it would have had on its own.
	std::array<uint32_t, MeshMergeRecordDwords> record = m_pending_push_data.dwords;
	// Storage buffers go to the dispatch whole, with the draw's offset in the record, so that
	// draws that keep their data at other offsets of one host buffer share its descriptors.
	const auto& mesh_layout  = mesh_input.stage.program->bindings;
	const auto  offsets_at   = ShaderRecompiler::IR::MeshMergeOffsetDword(mesh_layout);
	auto&       batch        = m_mesh_merge;
	std::vector<BufferWindow> new_windows; // the draw's uniform buffer windows
	if (offsets_at != PushData::NoStart) {
		const auto& limits    = m_context.GetGraphics().GetPhysicalDeviceProperties().limits;
		const auto  max_range = limits.maxStorageBufferRange;
		const auto  storage =
		    mesh_layout.descriptor_counts[static_cast<size_t>(ShaderRecompiler::IR::DescriptorBindingKind::Buffers)];
		// Uniform buffers cannot be bound whole (a 64 KiB window at most): the dispatch's window
		// of each slot is the first draw's, reaching back so that draws that come to lie before
		// it (the constants of consecutive draws are often written in descending order) still fit.
		const bool batch_windows = batch.open && batch.program_id == mesh_program.id &&
		                           batch.uniform_windows.size() == mesh_layout.BufferSlotCount() - storage;
		for (uint32_t slot = 0; slot < mesh_layout.BufferSlotCount(); slot++) {
			auto&      info     = mesh_bindings.buffers[slot];
			const auto capacity = mesh_bindings.buffer_capacity[slot];
			uint32_t   delta    = 0;
			if (slot < storage) {
				if (info.buffer != nullptr && capacity <= max_range && info.offset <= UINT32_MAX &&
				    info.offset + info.range <= capacity) {
					delta = static_cast<uint32_t>(info.offset);
					info  = vk::DescriptorBufferInfo {info.buffer, 0, capacity};
				}
			} else {
				BufferWindow window = batch_windows ? batch.uniform_windows[slot - storage] : BufferWindow {};
				if (info.buffer != nullptr && info.offset + info.range <= capacity) {
					const vk::DeviceSize align = std::max<vk::DeviceSize>(limits.minUniformBufferOffsetAlignment, 1);
					const vk::DeviceSize reach = limits.maxUniformBufferRange / 2u;
					if (window.buffer != info.buffer || info.offset < window.base ||
					    info.offset + info.range > window.base + window.range) {
						window.buffer = info.buffer;
						window.base   = info.offset > reach ? Common::AlignDown(info.offset - reach, align) : 0;
						window.range  = std::min<vk::DeviceSize>(limits.maxUniformBufferRange,
						                                         capacity - window.base);
					}
					if (info.offset + info.range <= window.base + window.range) {
						delta = static_cast<uint32_t>(info.offset - window.base);
						info  = vk::DescriptorBufferInfo {info.buffer, window.base, window.range};
					}
				}
				new_windows.push_back(window);
			}
			record[offsets_at + slot] = delta;
		}
		const auto srt_at = ShaderRecompiler::IR::MeshMergeSrtDword(mesh_layout);
		auto&      srt    = mesh_bindings.flattened_srt;
		const auto srt_capacity = mesh_bindings.flattened_srt_capacity;
		record[srt_at] = 0;
		if (mesh_layout.descriptor_counts[static_cast<size_t>(ShaderRecompiler::IR::DescriptorBindingKind::FlattenedSrt)] != 0 &&
		    srt.buffer != nullptr && srt_capacity <= max_range && srt.offset % 4u == 0 &&
		    srt.offset / 4u <= UINT32_MAX && srt.offset + srt.range <= srt_capacity) {
			record[srt_at] = static_cast<uint32_t>(srt.offset / 4u);
			srt = vk::DescriptorBufferInfo {srt.buffer, 0, srt_capacity};
		}
	}
	static thread_local std::vector<uint64_t> signature;
	AppendDescriptorSignature(signature, m_descriptor_writes);

	std::ranges::copy(draw_data, record.begin());
	const auto vertex_address = output.address;
	const auto index_address  = output.address + index_offset;
	record[PushData::MeshEmulationVertexAddressDword]      = static_cast<uint32_t>(vertex_address);
	record[PushData::MeshEmulationVertexAddressDword + 1u] =
	    static_cast<uint32_t>(vertex_address >> 32u);
	record[PushData::MeshEmulationIndexAddressDword]      = static_cast<uint32_t>(index_address);
	record[PushData::MeshEmulationIndexAddressDword + 1u] =
	    static_cast<uint32_t>(index_address >> 32u);
	record[PushData::MeshEmulationGroupCountDword] = groups;

	const uint64_t per_draw = uint64_t {groups} * instances;
	// A stage that writes buffers or GDS is dispatched alone: draws of one dispatch are unordered.
	bool writes = HasShaderBufferWrites(mesh_input.stage) || mesh_bindings.gds.buffer != nullptr;
	for (const auto& image: mesh_input.stage.program->info.images) {
		writes = writes || image.written;
	}
	// The images the dispatch reads: a barrier on one since the dispatch was recorded (a layout
	// change, e.g. after a pass rendered into it) puts the later draw's reads out of order.
	uint64_t image_stamp = 0;
	for (const auto& image: mesh_bindings.images) {
		if (image.image_id) {
			image_stamp += m_context.GetTextureCache().GetImage(image.image_id).barrier_stamp;
		}
	}
	{
		static std::set<uint64_t> seen;
		if (seen.insert(mesh_program.id).second) {
			const auto& info = mesh_input.stage.program->info;
			LOGF("[mesh-merge] MS=0x%016" PRIx64 " images=%zu buffers=%zu samplers=%zu push=%d "
			     "shader_data_dwords=%u descriptors=%zu writes=%d\n",
			     mesh_input.stage.program->shader_hash, info.images.size(), info.buffers.size(),
			     info.samplers.size(), mesh_input.stage.program->bindings.UsesPushData() ? 1 : 0,
			     mesh_input.stage.program->bindings.ShaderDataDwords(), signature.size(),
			     writes ? 1 : 0);
		}
	}
	using Common::PerfStats::Counter;
	Counter detail = Counter::MergeMissOther;
	const auto miss  = [&]() -> MergeMiss {
		if (writes) return MergeMiss::Writes;
		if (!batch.open) return MergeMiss::NoBatch;
		if (batch.buffer != &buffer || batch.tick != m_context.GetCommandScheduler().CurrentTick())
			return detail = Counter::MergeMissCmdbuf, MergeMiss::Buffer;
		// Anything else recorded on the primary buffer since ended the pass first (and the
		// table's later records would reach a dispatch that ran before its inputs were ready).
		if (batch.epoch != buffer.PrimaryEpoch()) {
			switch (buffer.LastEpochReason()) {
				case PassEnd::Buffer:   detail = Counter::MergeMissEpochBuffer; break;
				case PassEnd::Compute:  detail = Counter::MergeMissEpochCompute; break;
				case PassEnd::ImageCopy: detail = Counter::MergeMissEpochImage; break;
				case PassEnd::Submit:   detail = Counter::MergeMissEpochSubmit; break;
				default:                detail = Counter::MergeMissEpochOther; break;
			}
			return MergeMiss::Epoch;
		}
		if (batch.image_stamp != image_stamp) return detail = Counter::MergeMissStamp, MergeMiss::Epoch;
		if (batch.program_id != mesh_program.id) return detail = Counter::MergeMissProgram, MergeMiss::Program;
		if (batch.count >= batch.capacity || batch.total + per_draw > batch.group_capacity) {
			batch.full = true;
			detail = batch.count >= batch.capacity ? Counter::MergeMissFullDraws
			                                       : Counter::MergeMissFullGroups;
			return MergeMiss::Full;
		}
		if (output.reuses_current) return MergeMiss::RingReuse;
		if (output.buffer != batch.ring_buffer) return MergeMiss::RingBuffer;
		if (batch.bindings != signature) {
			detail = Counter::MergeMissBindingsOther;
			LogBindingsMiss(batch.bindings, signature, m_descriptor_writes,
			                mesh_input.stage.program->shader_hash, detail);
			return MergeMiss::Bindings;
		}
		return MergeMiss::Count;
	}();
	const bool joined = miss == MergeMiss::Count;
	NoteMergeOutcome(joined, miss, detail);
	auto& table = m_context.GetBufferCache().GetMeshMergeTable();

	if (joined) {
		const uint64_t offset = MeshMergeHeaderBytes + uint64_t {batch.count} * MeshMergeRecordBytes;
		std::memcpy(batch.slot.data + offset, record.data(), MeshMergeRecordBytes);
		batch.total += static_cast<uint32_t>(per_draw);
		const uint32_t index = batch.count++;
		std::memcpy(batch.slot.data + (MeshMergeEndsDword + index) * sizeof(uint32_t), &batch.total,
		            sizeof(uint32_t));
		std::memcpy(batch.slot.data + MeshMergeTotalDword * sizeof(uint32_t), &batch.total,
		            sizeof(uint32_t));
		std::memcpy(batch.slot.data + MeshMergeCountDword * sizeof(uint32_t), &batch.count,
		            sizeof(uint32_t));
		table.Flush(batch.slot, 0, MeshMergeHeaderBytes);
		table.Flush(batch.slot, offset, MeshMergeRecordBytes);
		m_descriptor_writes.clear();
		m_pending_push = false;
		Common::PerfStats::Count(Common::PerfStats::Counter::MeshMergedDraws);
	} else {
		// Predict how many workgroups the next dispatch can serve: all of the last one's, and
		// room for more when it filled up.
		if (batch.open) {
			if (MeshStats::Enabled()) {
				ring.NoteMergeBatch(batch.count, batch.group_capacity, batch.total);
			}
			const uint32_t floor = std::min(MeshMerge::GroupFloor(), kMaxMergeGroups);
			m_mesh_merge_capacity = batch.full
			                            ? std::min(std::max(m_mesh_merge_capacity * 2u, batch.total + 8u),
			                                       kMaxMergeGroups)
			                            : std::clamp(batch.total + batch.total / 8u + 1u, 2u,
			                                         kMaxMergeGroups);
			m_mesh_merge_capacity = std::max(m_mesh_merge_capacity, floor);
		}
		batch = {};
		const auto& compute_limits =
		    m_context.GetGraphics().GetPhysicalDeviceProperties().limits;
		if (per_draw > compute_limits.maxComputeWorkGroupCount[0]) {
			EXIT("mesh emulation: draw exceeds host compute workgroup counts: %ux%u\n", groups,
			     instances);
		}
		// A big draw, or one that writes, is dispatched alone.
		const bool alone = per_draw > 64u || writes;
		const uint32_t group_capacity =
		    alone ? static_cast<uint32_t>(per_draw)
		          : static_cast<uint32_t>(std::clamp<uint64_t>(
		                m_mesh_merge_capacity, per_draw,
		                std::min<uint64_t>(kMaxMergeGroups, compute_limits.maxComputeWorkGroupCount[0])));
		const uint32_t capacity = alone ? 1u : MeshMerge::MaxDraws();

		if (output.reuses_current || CommandBuffer::RenderPassMode(m_context.GetGraphics()) < 2) {
			m_context.GetCommandScheduler().EndRendering(PassEnd::Compute);
		}
		const auto vk_buffer = buffer.Handle();
		if (output.reuses_current) {
			vk_buffer.pipelineBarrier(vk::PipelineStageFlagBits::eVertexInput |
			                              vk::PipelineStageFlagBits::eVertexShader,
			                          vk::PipelineStageFlagBits::eComputeShader, {}, 0, nullptr, 0,
			                          nullptr, 0, nullptr);
		}
		RecordBindings(vk_buffer, vk::PipelineBindPoint::eCompute, pipeline);

		batch.slot = table.Acquire();
		const std::array<uint32_t, MeshMergeEndsDword + 1u> header {
		    1u, static_cast<uint32_t>(per_draw), 0u, 0u, static_cast<uint32_t>(per_draw)};
		static_assert(MeshMergeCountDword == 0 && MeshMergeTotalDword == 1);
		std::memcpy(batch.slot.data, header.data(), sizeof(header));
		std::memcpy(batch.slot.data + MeshMergeHeaderBytes, record.data(), MeshMergeRecordBytes);
		table.Flush(batch.slot, 0, MeshMergeHeaderBytes);
		table.Flush(batch.slot, MeshMergeHeaderBytes, MeshMergeRecordBytes);

		// Push dwords 0..1: the table. The shader reads everything else from the draws' records.
		const std::array<uint32_t, 2> push {static_cast<uint32_t>(batch.slot.address),
		                                    static_cast<uint32_t>(batch.slot.address >> 32u)};
		vk_buffer.pushConstants(pipeline.pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0,
		                        sizeof(push), push.data());
		vk_buffer.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline.pipeline);
		buffer.MarkGpu("misc");
		if (!LiveKnobs::SkipMeshDispatch(mesh_input.stage.program->shader_hash)) {
			const ScopedDebugLabel label(vk_buffer, "mesh-cs", mesh_input.stage.program->shader_hash);
			vk_buffer.dispatch(group_capacity, 1, 1);
		}
		buffer.MarkGpu("mesh-cs", mesh_input.stage.program->shader_hash);
		Common::PerfStats::Count(Common::PerfStats::Counter::MeshDispatches);
		// Covers the ranges of every draw the dispatch will serve: they are all in this ring buffer.
		vk::BufferMemoryBarrier written {};
		written.srcAccessMask       = vk::AccessFlagBits::eShaderWrite;
		written.dstAccessMask       = vk::AccessFlagBits::eIndexRead | vk::AccessFlagBits::eShaderRead;
		written.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		written.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		written.buffer              = output.buffer;
		written.offset              = 0;
		written.size                = VK_WHOLE_SIZE;
		vk_buffer.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader,
		                          vk::PipelineStageFlagBits::eVertexInput |
		                              vk::PipelineStageFlagBits::eVertexShader,
		                          {}, 0, nullptr, 1, &written, 0, nullptr);
		batch.open        = true;
		batch.buffer      = &buffer;
		batch.epoch       = buffer.PrimaryEpoch();
		batch.image_stamp = image_stamp;
		batch.tick        = m_context.GetCommandScheduler().CurrentTick();
		batch.program_id  = mesh_program.id;
		batch.ring_buffer = output.buffer;
		batch.bindings    = signature;
		batch.uniform_windows = std::move(new_windows);
		batch.count          = 1;
		batch.capacity       = capacity;
		batch.total          = static_cast<uint32_t>(per_draw);
		batch.group_capacity = group_capacity;
	}
	Common::PerfStats::Count(Common::PerfStats::Counter::MeshIndices, sizes.index_count);
	if (MeshStats::Enabled()) {
		ring.NoteDispatch(mesh_input.stage.program->shader_hash, per_draw,
		                  sizes.index_count / ShaderRecompiler::IR::MeshEmulationIndexDwords,
		                  per_draw * mesh_input.mesh.max_vertices, index_offset + sizes.index_bytes);
		ring.PollStats();
	}
	static std::atomic_uint32_t s_logged = 0;
	if (s_logged.fetch_add(1, std::memory_order_relaxed) < 16) {
		LOGF("Mesh emulation: MS=0x%016" PRIx64 " groups=%ux%u (merge%s) vertices=%" PRIu64
		     " B indices=%u\n",
		     mesh_input.stage.program->shader_hash, groups, instances, joined ? ", joined" : "",
		     sizes.vertex_bytes, sizes.index_count);
	}
	const uint64_t vertex_count = uint64_t {groups} * instances * mesh_input.mesh.max_vertices;
	EXIT_IF(vertex_count > UINT32_MAX);
	ring.PollOutOfRangeCounter();
	ring.PollBoundsLog();
	return {.vertex_address       = vertex_address,
	        .index_buffer         = output.buffer,
	        .index_offset         = output.offset + index_offset,
	        .index_count          = sizes.index_count,
	        .vertex_count         = static_cast<uint32_t>(vertex_count),
	        .out_of_range_counter = ring.OutOfRangeCounterAddress()};
}

RenderExecutor::EmulatedMeshDraw RenderExecutor::RecordEmulatedMesh(
    CommandBuffer& buffer, const ShaderVertexInputInfo& mesh_input,
    const ShaderProgram& mesh_program, PreparedBindings& mesh_bindings,
    const MeshDispatchSource& source) {
	const auto groups    = source.groups;
	const auto instances = source.instances;
	auto& pipeline =
	    m_context.GetPipelineCache().GetMeshEmulationPipeline(mesh_input, mesh_program);
	const auto sizes = MeshEmulationOutputSizes(mesh_input, uint64_t {groups} * instances);
	const auto index_offset =
	    Common::AlignUp(sizes.vertex_bytes, MeshEmulationRing::Alignment);
	auto&      ring = m_context.GetBufferCache().GetMeshEmulationRing();
	const auto output = ring.Reserve(index_offset + sizes.index_bytes);
	if (MeshRingTraceEnabled()) {
		// KYTY_MESH_RING_TRACE=1: every reservation, for overlap analysis per command buffer.
		LOGF("[ring-trace] tick=%" PRIu64 " MS=%016" PRIx64 " off=0x%" PRIx64 " size=0x%" PRIx64
		     " cap=0x%" PRIx64 " reuse=%d pass_open=%d indirect=%d\n",
		     m_context.GetCommandScheduler().CurrentTick(), mesh_input.stage.program->shader_hash,
		     output.offset, index_offset + sizes.index_bytes, ring.Capacity(),
		     output.reuses_current ? 1 : 0, buffer.IsRendering() ? 1 : 0,
		     source.indirect != nullptr ? 1 : 0);
	}

	// The dispatch is recorded on the primary buffer, ahead of the deferred render pass, so
	// consecutive emulated mesh draws keep sharing one pass (see CommandBuffer::BeginRendering).
	if (output.reuses_current || CommandBuffer::RenderPassMode(m_context.GetGraphics()) < 2) {
		// Earlier draws of this command buffer still read the range being rewritten; draws of
		// the open pass would otherwise execute after this dispatch.
		m_context.GetCommandScheduler().EndRendering(PassEnd::Compute);
	}
	const auto vk_buffer = buffer.Handle();
	if (output.reuses_current) {
		vk_buffer.pipelineBarrier(vk::PipelineStageFlagBits::eVertexInput |
		                              vk::PipelineStageFlagBits::eVertexShader,
		                          vk::PipelineStageFlagBits::eComputeShader, {}, 0, nullptr, 0,
		                          nullptr, 0, nullptr);
	}
	PreparedBindings* stage = &mesh_bindings;
	CommitBindings(buffer, vk::PipelineBindPoint::eCompute, pipeline, std::span {&stage, 1u});

	std::array<uint32_t, PushData::MeshEmulationDrawDwordCount> push {};
	if (source.indirect != nullptr) {
		// PushData::MeshIndirect*: the fix-up pass's record replaces the draw prefix.
		push[0] = static_cast<uint32_t>(source.indirect->record);
		push[1] = static_cast<uint32_t>(source.indirect->record >> 32u);
	} else {
		std::ranges::copy(source.draw_data, push.begin());
	}
	const auto vertex_address = output.address;
	const auto index_address  = output.address + index_offset;
	push[PushData::MeshEmulationVertexAddressDword]      = static_cast<uint32_t>(vertex_address);
	push[PushData::MeshEmulationVertexAddressDword + 1u] =
	    static_cast<uint32_t>(vertex_address >> 32u);
	push[PushData::MeshEmulationIndexAddressDword]      = static_cast<uint32_t>(index_address);
	push[PushData::MeshEmulationIndexAddressDword + 1u] =
	    static_cast<uint32_t>(index_address >> 32u);
	push[PushData::MeshEmulationGroupCountDword] = groups;
	vk_buffer.pushConstants(pipeline.pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0,
	                        sizeof(push), push.data());
	vk_buffer.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline.pipeline);
	buffer.MarkGpu("misc");
	// KYTY_LIVE_KNOBS mesh-skip-cs=: the draw reads what the range already holds.
	const bool skip_dispatch = LiveKnobs::SkipMeshDispatch(mesh_input.stage.program->shader_hash);
	if (!skip_dispatch) {
		const ScopedDebugLabel label(vk_buffer, "mesh-cs", mesh_input.stage.program->shader_hash);
		if (source.indirect != nullptr) {
			vk_buffer.dispatchIndirect(source.indirect->buffer, source.indirect->dispatch_offset);
		} else {
			vk_buffer.dispatch(groups, instances, 1);
		}
	}
	buffer.MarkGpu("mesh-cs", mesh_input.stage.program->shader_hash);
	Common::PerfStats::Count(Common::PerfStats::Counter::MeshDispatches);
	Common::PerfStats::Count(Common::PerfStats::Counter::MeshIndices, sizes.index_count);

	vk::BufferMemoryBarrier written {};
	written.srcAccessMask       = vk::AccessFlagBits::eShaderWrite;
	written.dstAccessMask       = vk::AccessFlagBits::eIndexRead | vk::AccessFlagBits::eShaderRead;
	written.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	written.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	written.buffer              = output.buffer;
	written.offset              = output.offset;
	written.size                = index_offset + sizes.index_bytes;
	vk_buffer.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader,
	                          vk::PipelineStageFlagBits::eVertexInput |
	                              vk::PipelineStageFlagBits::eVertexShader,
	                          {}, 0, nullptr, 1, &written, 0, nullptr);
	static std::atomic_uint32_t s_logged = 0;
	if (s_logged.fetch_add(1, std::memory_order_relaxed) < 16) {
		LOGF("Mesh emulation: MS=0x%016" PRIx64 " groups=%ux%u%s vertices=%" PRIu64
		     " B indices=%u\n",
		     mesh_input.stage.program->shader_hash, groups, instances,
		     source.indirect != nullptr ? " (indirect, reserved)" : "", sizes.vertex_bytes,
		     sizes.index_count);
	}
	const uint64_t vertex_count = uint64_t {groups} * instances * mesh_input.mesh.max_vertices;
	EXIT_IF(vertex_count > UINT32_MAX);
	if (MeshStats::Enabled()) {
		ring.NoteDispatch(mesh_input.stage.program->shader_hash, uint64_t {groups} * instances,
		                  sizes.index_count / ShaderRecompiler::IR::MeshEmulationIndexDwords,
		                  vertex_count, index_offset + sizes.index_bytes);
		ring.PollStats();
	}
	ring.PollOutOfRangeCounter();
	ring.PollBoundsLog();
	return {.vertex_address       = vertex_address,
	        .index_buffer         = output.buffer,
	        .index_offset         = output.offset + index_offset,
	        .index_count          = sizes.index_count,
	        .vertex_count         = static_cast<uint32_t>(vertex_count),
	        .out_of_range_counter = ring.OutOfRangeCounterAddress()};
}

} // namespace Libs::Graphics
