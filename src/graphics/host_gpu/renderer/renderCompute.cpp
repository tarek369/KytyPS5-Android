#include "common/assert.h"
#include "common/common.h"
#include "common/emulatorConfig.h"
#include "common/file.h"
#include "common/logging/log.h"
#include "common/perfWaits.h"
#include "common/profiler.h"
#include "common/stringUtils.h"
#include "common/threads.h"
#include "graphics/guest_gpu/gpu_defs.h"
#include "graphics/guest_gpu/graphicsRun.h"
#include "graphics/guest_gpu/hardwareContext.h"
#include "graphics/guest_gpu/pm4.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/vulkanDebugLabel.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineStats.h"
#include "graphics/host_gpu/renderer/dispatchSplit.h"
#include "graphics/host_gpu/renderer/gpuPipeline.h"
#include "graphics/host_gpu/renderer/gpuPipelineItems.h"
#include "graphics/host_gpu/renderer/pipeline/walkFan.h"
#include "graphics/host_gpu/renderer/image/imageInfo.h"
#include "graphics/host_gpu/renderer/liveKnobs.h"
#include "graphics/shader/halfRateTiles.h"
#include "graphics/host_gpu/renderer/pipeline/descriptors.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineCache.h"
#include "graphics/host_gpu/renderer/pipeline/shaderResourceBarrier.h"
#include "graphics/host_gpu/renderer/render.h"
#include "graphics/host_gpu/renderer/renderContext.h"
#include "graphics/host_gpu/renderer/renderIndirect.h"
#include "graphics/host_gpu/vulkanCommon.h"
#include "graphics/shader/recompiler/ir/ShaderIR.h"
#include "graphics/shader/recompiler/ir/passes/ResourceMaterialization.h"
#include "graphics/shader/shader.h"
#include "kernel/eventQueue.h"
#include "kernel/memory.h"
#include "kernel/pthread.h"
#include "libs/errno.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

namespace Libs::Graphics {
static bool FillSourcesDisjoint(std::span<const ShaderRecompiler::IR::DescriptorValue> sources,
                                 GuestRange destination, uint32_t output_buffer = UINT32_MAX) {
	for (uint32_t i = 0; i < sources.size(); ++i) {
		if (i == output_buffer) continue;
		const auto source = DecodeNativeDescriptor<ShaderBufferResource>(sources[i]);
		const auto bytes  = source.GetSize();
		if (source.Base48() < destination.End() && destination.address < source.Base48() + bytes)
			return false;
	}
	return true;
}

void RenderExecutor::UpdateComputeMetaClears(const ShaderComputeInputInfo& input,
                                            const CommandBuffer&          buffer) {
	const auto& program   = *input.stage.program;
	const auto& resources = *input.stage.resources;
	if (resources.buffers.size() != program.info.buffers.size()) {
		EXIT("compute runtime buffer count does not match shader metadata\n");
	}
	auto& cache = buffer.GetContext().GetTextureCache();
	for (uint32_t i = 0; i < program.info.buffers.size(); i++) {
		const auto& resource   = program.info.buffers[i];
		const auto  descriptor = DecodeNativeDescriptor<ShaderBufferResource>(resources.buffers[i]);
		// Reads and transforms of metadata do not establish a clear state.
		if ((!resource.written || resource.read) && cache.IsMeta(descriptor.Base48())) {
			return;
		}
	}

	if (!program.info.has_bitwise_xor) {
		for (uint32_t i = 0; i < program.info.buffers.size(); i++) {
			const auto& resource = program.info.buffers[i];
			if (resource.written) {
				const auto descriptor =
				    DecodeNativeDescriptor<ShaderBufferResource>(resources.buffers[i]);
				(void)cache.ClearMeta(descriptor.Base48());
			}
		}
	}
}

bool ResolveComputeBufferFill(const ShaderComputeInputInfo& input, uint32_t group_x,
                              uint32_t group_y, uint32_t group_z, uint32_t mode,
                              ShaderBufferResource& resolved_descriptor, uint32_t& resolved_clear,
                              uint64_t& resolved_size) {
	const auto& resources = *input.stage.resources;
	const auto& fill      = resources.uniform_fill;
	if (fill.kind != ShaderRecompiler::IR::UniformFillKind::Buffer) {
		return false;
	}
	const auto element_size = fill.words * sizeof(uint32_t);
	const auto descriptor =
	    DecodeNativeDescriptor<ShaderBufferResource>(resources.buffers[fill.resource]);
	constexpr std::array formats {
	    Prospero::BufferFormat::k32UInt, Prospero::BufferFormat::k32_32UInt,
	    Prospero::BufferFormat::k32_32_32UInt, Prospero::BufferFormat::k32_32_32_32UInt};
	// Offset-or-swizzle bounds do not describe the element range proved by the shader.
	if (descriptor.Stride() != element_size || descriptor.Format() != formats[fill.words - 1] ||
	    descriptor.SwizzleEnabled() || descriptor.IndexStride() != 0 || descriptor.AddTid() ||
	    descriptor.OutOfBounds() == 3 || descriptor.Base48() == 0) {
		return false;
	}
	if (input.threads_num[0] == 0 || input.threads_num[0] != fill.group_stride[0] ||
	    input.threads_num[1] != 1 || input.threads_num[2] != 1 || group_x == 0 || group_y != 1 ||
	    group_z != 1 || mode != (input.dispatch_thread_dimensions ? 0x61u : 0x41u)) {
		return false;
	}
	const uint64_t invocations = input.dispatch_thread_dimensions
	                                 ? group_x
	                                 : static_cast<uint64_t>(group_x) * input.threads_num[0];
	const auto     size        = descriptor.GetSize();
	const auto elements = descriptor.NumRecords();
	const bool covered = fill.bounded_elements != 0
	                         ? fill.bounded_elements == elements && invocations >= elements
	                         : invocations == elements;
	if (!covered || invocations > uint64_t {UINT32_MAX} + 1 || size == 0 || size > UINT32_MAX ||
	    (input.dispatch_thread_dimensions &&
	     (group_x % input.threads_num[0] != 0 || input.dispatch_threads_num[0] != group_x ||
	      input.dispatch_threads_num[1] != 1 || input.dispatch_threads_num[2] != 1))) {
		return false;
	}
	if (!FillSourcesDisjoint(resources.buffers, {descriptor.Base48(), size}, fill.resource))
		return false;
	resolved_descriptor = descriptor;
	resolved_clear      = fill.value;
	resolved_size       = size;
	return true;
}

bool RenderExecutor::TryConsumeComputeImageClear(const ShaderComputeInputInfo& input,
                                                CommandBuffer& command, uint32_t group_x,
                                                uint32_t group_y, uint32_t group_z, uint32_t mode) {
	const auto& program   = *input.stage.program;
	const auto& resources = *input.stage.resources;
	const auto& fill      = resources.uniform_fill;
	auto&       cache     = command.GetContext().GetTextureCache();
	if (fill.kind == ShaderRecompiler::IR::UniformFillKind::Image) {
		if (mode != 0x41u || input.dispatch_thread_dimensions || fill.value > 255 ||
		    input.threads_num[2] != 1)
			return false;
		const auto  descriptor = DecodeNativeDescriptor<ShaderTextureResource>(resources.images[0]);
		const auto& resource   = program.info.images[0];
		if (descriptor.IsNull() || descriptor.Format() != Prospero::BufferFormat::k8UInt ||
		    descriptor.Type() != Prospero::ImageType::kColor2DArray || descriptor.MetaCompress() ||
		    descriptor.WriteCompress() || descriptor.BaseLevel() > descriptor.LastLevel() ||
		    descriptor.BaseLevel() > descriptor.MaxMip() ||
		    descriptor.BaseArray5() > descriptor.Depth() || descriptor.DstSelX() != 4)
			return false;
		const std::array extents {
		    std::max(1u, (descriptor.Width5() + 1u) >> descriptor.BaseLevel()),
		    std::max(1u, (descriptor.Height5() + 1u) >> descriptor.BaseLevel()),
		    descriptor.Depth() - descriptor.BaseArray5() + 1u};
		const std::array groups {group_x, group_y, group_z};
		for (uint32_t axis = 0; axis < 3; ++axis) {
			const uint64_t threads = input.threads_num[axis];
			// Guest image writes outside the descriptor dimensions are discarded. Only the
			// final workgroup may extend beyond the selected image view.
			if (threads == 0 || threads != fill.group_stride[axis] ||
			    groups[axis] != (extents[axis] + threads - 1) / threads ||
			    groups[axis] * threads > UINT32_MAX) return false;
		}
		const auto  binding     = ResolveTexture(resource, resources.images[0]);
		const auto& destination = binding.desc.info.data;
		if (!FillSourcesDisjoint(resources.buffers, destination)) return false;
		std::scoped_lock lock {cache.m_lock};
		const auto&      image = cache.GetImage(binding.image_id);
		const auto&      view  = binding.desc.view_info;
		if (image.backing.format != vk::Format::eD32SfloatS8Uint || image.info.samples != 1 ||
		    image.info.stencil != destination || view.base_level >= image.backing.mip_levels ||
		    view.base_layer >= image.backing.layers || view.layer_count != extents[2] ||
		    view.layer_count > image.backing.layers - view.base_layer ||
		    std::max(1u, image.info.extent.width >> view.base_level) != extents[0] ||
		    std::max(1u, image.info.extent.height >> view.base_level) != extents[1]) return false;
		const vk::ImageSubresourceRange range {vk::ImageAspectFlagBits::eStencil, view.base_level,
		                                       1, view.base_layer, view.layer_count};
		vk::ClearValue clear {};
		clear.depthStencil = vk::ClearDepthStencilValue {0.0f, fill.value};
		cache.ClearImage(command, binding.image_id, image.backing.format, range, clear);
		return true;
	}
	ShaderBufferResource descriptor;
	uint32_t             packed_clear = 0;
	uint64_t             size         = 0;
	if (!ResolveComputeBufferFill(input, group_x, group_y, group_z, mode, descriptor, packed_clear,
	                              size)) {
		return false;
	}
	if (!cache.ClearImageFromBuffer(command, descriptor.Base48(), size, packed_clear)) {
		// A uniform fill of color metadata (a guest fast clear writing DCC/CMask keys). Running
		// it on the GPU marks the keys GPU-written, and binding the surface then reads them back
		// on the CPU (MaterializeColorClear), which drains the whole GPU queue every time.
		// Fill them the way a DMA fill does: on the CPU when the range is not GPU-written.
		if ((size & 3u) != 0 || !cache.IsColorMetadataRange(descriptor.Base48(), size)) {
			return false;
		}
		command.GetContext().GetBufferCache().FillBuffer(descriptor.Base48(), size, packed_clear,
		                                                 false);
		return true;
	}
	static std::atomic<uint32_t> logged_clears {0};
	if (logged_clears.fetch_add(1, std::memory_order_relaxed) < 32) {
		LOGF("GraphicsRenderDispatchDirect: compute image clear shader=0x%016" PRIx64
		     " addr=0x%016" PRIx64 " size=0x%016" PRIx64 " value=0x%08" PRIx32 "\n",
		     input.stage.program->shader_hash, descriptor.Base48(), size, packed_clear);
	}
	return true;
}

static void BindSharedMemory(RenderContext& context, ShaderComputeInputInfo& input,
                             PreparedBindings& bindings, uint64_t indirect_args = 0) {
	if (input.stage.program->bindings.descriptor_counts[
	        static_cast<size_t>(ShaderRecompiler::IR::DescriptorBindingKind::SharedMemory)] == 0) {
		return;
	}
	auto& cache = context.GetBufferCache();
	if (indirect_args != 0) {
		const Common::PerfStats::ScopedWaitSite site(Common::PerfStats::Wait::SemIndirectArgs);
		cache.ReadMemory(indirect_args, sizeof(vk::DispatchIndirectCommand));
		std::memcpy(input.workgroup_counts, reinterpret_cast<const void*>(indirect_args),
		            sizeof(input.workgroup_counts));
	}
	// LDS has no contents to preserve between dispatches. The existing shader hazard
	// barriers also order other users of this GPU-only utility buffer.
	auto& storage = cache.GetUtilityBuffer(MemoryUsage::DeviceLocal);
	const auto limit = std::min<uint64_t>(storage.Size(),
	    context.GetGraphics().GetPhysicalDeviceProperties().limits.maxStorageBufferRange);
	uint64_t size = sizeof(uint32_t);
	if (std::ranges::find(input.workgroup_counts, 0u) == std::end(input.workgroup_counts)) {
		size = uint64_t {input.lds_size_dwords} * sizeof(uint32_t);
		EXIT_IF(size == 0 || size > limit);
		for (const auto count: input.workgroup_counts) {
			EXIT_IF(size > limit / count);
			size *= count;
		}
	}
	bindings.shared_memory = {storage.Handle(), 0, size};
}

static DispatchGroups ComputeGroupLimits(const GraphicContext& graphics) {
	const auto& limits = graphics.GetPhysicalDeviceProperties().limits.maxComputeWorkGroupCount;
	return {limits[0], limits[1], limits[2]};
}

static bool LdsInStorage(const ShaderRecompiler::IR::CompiledShaderInfo& program) {
	return program.bindings.descriptor_counts[static_cast<size_t>(
	           ShaderRecompiler::IR::DescriptorBindingKind::SharedMemory)] != 0;
}

// Records one guest dispatch. Past maxComputeWorkGroupCount it is recorded as pieces within the
// limits (vkCmdDispatchBase cannot cross them: VUID-vkCmdDispatchBase-groupCountX-00424), each
// with its first group in the program's group-base shader data (Bindings::group_base_dword),
// which the translated shader adds to gl_WorkGroupID / gl_GlobalInvocationID. The
// LDS-in-storage-buffer fallback indexes its per-group slot with the piece's gl_NumWorkGroups:
// unique within a piece, not across pieces, so its pieces are serialized.
// groups counts host workgroups; a packed program (KYTY_CS_PACK, IR::ShaderInfo::group_pack) runs
// group_pack guest workgroups along X in each, so the pieces' bases are scaled back to guest groups.
static void RecordGuestDispatch(vk::CommandBuffer command, const DispatchGroups& limits,
                                const DispatchGroups&                           groups,
                                const ShaderRecompiler::IR::CompiledShaderInfo& program,
                                const PipelineCache::Pipeline&                  pipeline) {
	const uint32_t pack = std::max(program.info.group_pack, 1u);
	if (DispatchFits(groups, limits)) {
		command.dispatch(groups[0], groups[1], groups[2]);
		return;
	}
	using ShaderRecompiler::IR::PushData;
	const auto& bindings       = program.bindings;
	const bool  reads_ids      = bindings.group_base_dword != PushData::NoStart;
	const bool  lds_in_storage = LdsInStorage(program);
	if (reads_ids && !bindings.UsesPushData()) {
		// Shader data in a uniform buffer: no per-piece base. Recorded unsplit, as before.
		static std::atomic<uint32_t> unsplit_count {0};
		if (unsplit_count.fetch_add(1, std::memory_order_relaxed) < 16) {
			LOGF("Compute dispatch split: cs=0x%016" PRIx64 " groups=%ux%ux%u exceeds the limits "
			     "but its shader data is not push data; dispatched unsplit\n",
			     program.shader_hash, groups[0], groups[1], groups[2]);
		}
		command.dispatch(groups[0], groups[1], groups[2]);
		return;
	}
	const uint32_t base_offset =
	    reads_ids ? (bindings.push_data_start_dword + bindings.group_base_dword) * 4u : 0u;
	uint32_t   recorded = 0;
	const auto pieces   = ForEachDispatchPiece(groups, limits, [&](const DispatchPiece& piece) {
        if (lds_in_storage && recorded != 0) {
            vk::MemoryBarrier barrier {};
            barrier.srcAccessMask = vk::AccessFlagBits::eShaderWrite;
            barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite;
            command.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader,
                                    vk::PipelineStageFlagBits::eComputeShader, {}, 1, &barrier, 0,
                                    nullptr, 0, nullptr);
        }
        if (reads_ids) {
            DispatchGroups base = piece.base;
            base[0] *= pack;
            command.pushConstants(pipeline.pipeline_layout, pipeline.push_constant_stages,
                                  base_offset, sizeof(base), base.data());
        }
        command.dispatch(piece.count[0], piece.count[1], piece.count[2]);
        recorded++;
    });
	if (reads_ids) {
		// Later dispatches of this pipeline without a re-commit see base 0 again.
		const DispatchGroups zero {};
		command.pushConstants(pipeline.pipeline_layout, pipeline.push_constant_stages, base_offset,
		                      sizeof(zero), zero.data());
	}
	static std::atomic<uint64_t> split_count {0};
	const auto                   count = split_count.fetch_add(1, std::memory_order_relaxed) + 1;
	if (count <= 16 || count % 4096 == 0) {
		LOGF("Compute dispatch split #%" PRIu64 ": cs=0x%016" PRIx64 " groups=%ux%ux%u > limits "
		     "%ux%ux%u -> %u pieces%s%s\n",
		     count, program.shader_hash, groups[0], groups[1], groups[2], limits[0], limits[1],
		     limits[2], pieces, reads_ids ? " (group base in push data)" : " (ids unused)",
		     lds_in_storage ? " (serialized: LDS in storage buffer)" : "");
	}
}

// Two-stage GPU thread sizing (pipelineProbe.h): BDA users and the materialized resource bytes.
static void NoteComputeItem(const ShaderComputeInputInfo& input_info) {
	if (!Common::PerfStats::Enabled() || input_info.stage.program == nullptr) return;
	static const bool logged = [] {
		LOGF("[pipe-probe] register snapshot candidates: HW::Context=%zu HW::UserConfig=%zu "
		     "HW::Shader=%zu bytes\n",
		     sizeof(HW::Context), sizeof(HW::UserConfig), sizeof(HW::Shader));
		return true;
	}();
	(void)logged;
	if (input_info.stage.program->has_address_writes) PipelineProbe::MarkDmaWriter();
	PipelineProbe::AddResourceBytes(PipelineProbe::ResourceBytes(input_info.stage.resources));
}

// KYTY_CS_PACK runs two guest workgroups of at most 32 threads in one 64-lane host workgroup (the
// recompiler decides per program: ShaderRecompiler.cpp ComputeGroupPack). Default on with Mesa
// Turnip (Astro Bot: 74.8 -> 66.7 GPU ms/frame, research/clock_policy.md), off elsewhere;
// KYTY_CS_PACK=0/1 overrides, and with KYTY_LIVE_KNOBS=1 the live key cs_pack=0/1 overrides both
// (in-run A/B; each setting is its own pipeline).
static bool ComputeGroupPackEnabled(bool turnip) {
	static const bool default_on = [turnip] {
		const char* value = std::getenv("KYTY_CS_PACK");
		const bool  on    = value != nullptr && value[0] != '\0' ? std::strcmp(value, "0") != 0 : turnip;
		LOGF("KYTY_CS_PACK: packing small compute workgroups in pairs %s\n", on ? "on" : "off");
		return on;
	}();
	return LiveKnobs::Int("cs_pack", default_on ? 1 : 0) != 0;
}

// KYTY_LIVE_KNOBS bvh_opt=<0..31>: BVH emulation bits for programs compiled from now on
// (ShaderComputeInputInfo::bvh_live); absent keeps KYTY_BVH_OPT / KYTY_BVH_VEC.
static uint8_t LiveBvhOptions() {
	const auto value = LiveKnobs::Int("bvh_opt", -1);
	return value < 0 ? uint8_t {0} : static_cast<uint8_t>(0x80u | (static_cast<uint32_t>(value) & 0x1fu));
}

// KYTY_LIVE_KNOBS lane_branches=<0|1>: lane_exec_branches for compute programs compiled from now
// on (ShaderComputeInputInfo::lane_branch_live; the KYTY_LANE_BRANCHES_ONLY / _SKIP hash filters
// still apply); absent keeps KYTY_LANE_BRANCHES.
static uint8_t LiveLaneBranches() {
	const auto value = LiveKnobs::Int("lane_branches", -1);
	return value < 0 ? uint8_t {0} : value == 0 ? uint8_t {1} : uint8_t {2};
}

// KYTY_LIVE_KNOBS dead_lane=0/1: ShaderDeviceFeatures::dead_lane_fold for compute programs
// compiled from now on (ShaderComputeInputInfo::dead_lane_live); absent keeps KYTY_DEAD_LANE_FOLD.
static uint8_t LiveDeadLane() {
	const auto value = LiveKnobs::Int("dead_lane", -1);
	return value < 0 ? uint8_t {0} : value == 0 ? uint8_t {1} : uint8_t {2};
}

// KYTY_LIVE_KNOBS rt_half=0/1: the half-rate tile patch of shader/halfRateTiles.h for programs
// compiled from now on (ShaderComputeInputInfo::rt_half_live); absent keeps KYTY_RT_HALF.
static uint8_t LiveRtHalf() {
	const auto value = LiveKnobs::Int("rt_half", -1);
	return value < 0 ? uint8_t {0} : value == 0 ? uint8_t {1} : value == 2 ? uint8_t {3} : uint8_t {2};
}

// rt_half=2 needs pass 2 (recorded for indirect dispatches only) and the re-trace buffer; without
// them the adaptive variant would leave its edge pixels unwritten, so it falls back to rt_half=1.
static uint8_t RtHalfFor(uint8_t live, bool two_pass_possible) {
	const bool adaptive = live == 3u || (live == 0u && HalfRateTiles::EnvMode() == HalfRateTiles::kModeAdaptive);
	return adaptive && !two_pass_possible ? uint8_t {2} : live;
}

// KYTY_LIVE_KNOBS rt_fill=4|9|0|99: the half-rate fill mode (shader/halfRateTiles.h).
static uint8_t LiveRtFill() {
	return HalfRateTiles::FillModeFromKnob(LiveKnobs::Int("rt_fill", 4));
}

static bool ComputeGroupPackCandidate(const ShaderComputeInputInfo& input_info, uint32_t threads,
                                      uint32_t groups_x, bool turnip) {
	return ComputeGroupPackEnabled(turnip) && !input_info.dispatch_thread_dimensions && threads <= 32u &&
	       groups_x >= 2u && groups_x % 2u == 0u;
}

// KYTY_INDIRECT_DISPATCH_CLAMP=0 dispatches GPU-written indirect arguments unclamped (A/B).
static bool IndirectDispatchClampEnabled() {
	static const bool enabled = [] {
		const char* value = std::getenv("KYTY_INDIRECT_DISPATCH_CLAMP");
		return value == nullptr || std::strcmp(value, "0") != 0;
	}();
	return enabled;
}


// The input info DispatchDirect compiles its program with (also built by the front for
// KYTY_GPU_PIPELINE, PrefetchDispatchDirect).
ShaderComputeInputInfo RenderExecutor::DirectDispatchInputInfo(const HW::ComputeShaderInfo& cs_regs,
                                                               uint32_t thread_group_x,
                                                               uint32_t thread_group_y,
                                                               uint32_t thread_group_z,
                                                               uint32_t mode, bool async_compute) {
	constexpr uint32_t DISPATCH_INITIATOR_USE_THREAD_DIMENSIONS = 1u << 5u;
	ShaderComputeInputInfo input_info {};
	input_info.async_compute = async_compute;
	input_info.bvh_live      = LiveBvhOptions();
	input_info.lane_branch_live = LiveLaneBranches();
	input_info.dead_lane_live = LiveDeadLane();
	input_info.rt_half_live   = RtHalfFor(LiveRtHalf(), false); // direct dispatches have no pass 2
	input_info.rt_fill_live   = LiveRtFill();
	const bool use_thread_dimensions = (mode & DISPATCH_INITIATOR_USE_THREAD_DIMENSIONS) != 0;
	input_info.dispatch_thread_dimensions = use_thread_dimensions;
	input_info.workgroup_counts[0] = thread_group_x;
	input_info.workgroup_counts[1] = thread_group_y;
	input_info.workgroup_counts[2] = thread_group_z;
	if (use_thread_dimensions) {
		const uint32_t group_sizes[] = {cs_regs.cs_regs.num_thread_x, cs_regs.cs_regs.num_thread_y,
		                                cs_regs.cs_regs.num_thread_z};
		for (uint32_t axis = 0; axis < 3u; ++axis) {
			const auto size = std::max(group_sizes[axis], 1u);
			const auto threads = input_info.workgroup_counts[axis];
			input_info.workgroup_counts[axis] = threads / size + (threads % size != 0u);
		}
	}
	{
		const uint32_t threads = std::max(cs_regs.cs_regs.num_thread_x, 1u) *
		                         std::max(cs_regs.cs_regs.num_thread_y, 1u) *
		                         std::max(cs_regs.cs_regs.num_thread_z, 1u);
		if (ComputeGroupPackCandidate(input_info, threads, thread_group_x,
		                              m_context.GetGraphics().IsMesaTurnip())) {
			input_info.pack_groups = 2;
		}
	}
	return input_info;
}

// KYTY_GPU_PIPELINE front: everything DispatchDirect does before recording that reads guest
// memory through the SRT walker, from the live registers.
GpuPipeline::Prefetch RenderExecutor::PrefetchDispatchDirect(
    CommandBuffer& buffer, uint32_t thread_group_x, uint32_t thread_group_y,
    uint32_t thread_group_z, uint32_t mode, bool async_compute,
    GpuPipeline::PreparedComputeProgram& out) {
	const auto& sh_ctx = buffer.GetShaders();
	if (thread_group_x == 0 || thread_group_y == 0 || thread_group_z == 0 ||
	    sh_ctx.GetCs().cs_regs.data_addr == 0) {
		return GpuPipeline::Prefetch::NoWalk; // DispatchDirect returns before its program lookup
	}
	const auto& cs_regs = sh_ctx.GetCs();
	out.input_info = DirectDispatchInputInfo(cs_regs, thread_group_x, thread_group_y,
	                                         thread_group_z, mode, async_compute);
	PipelineProbe::BeginItem();
	out.program = m_context.GetPipelineCache().GetComputeProgram(
	    cs_regs, buffer.GetRegisters().GetShaderRegisters(), out.input_info);
	NoteComputeItem(out.input_info);
	out.copies.Own(out.input_info.stage);
	return GpuPipeline::Prefetch::Prepared;
}

void RenderExecutor::DispatchDirect(uint64_t submit_id, CommandBuffer& buffer,
                                    uint32_t thread_group_x, uint32_t thread_group_y,
                                    uint32_t thread_group_z, uint32_t mode, bool async_compute) {
	EXIT_IF(buffer.IsInvalid());
	// A pipelined dispatch does not drain the front, which ends the draw window for it unpipelined.
	m_context.GetBufferCache().EndDrawWindow();
	m_context.GetCommandScheduler().PopPendingOperations();
	auto& ctx    = buffer.GetRegisters();
	auto& sh_ctx = buffer.GetShaders();

	buffer.SetDebugInfo(static_cast<uint32_t>(CommandBufferDebugOp::DispatchDirect), submit_id,
	                    thread_group_x, thread_group_y, thread_group_z, mode,
	                    sh_ctx.GetCs().cs_regs.data_addr);

	if (thread_group_x == 0 || thread_group_y == 0 || thread_group_z == 0) {
		static std::atomic<uint32_t> log_count {0};
		if (log_count.fetch_add(1, std::memory_order_relaxed) < 32) {
			LOGF("GraphicsRenderDispatchDirect: skipping zero-sized dispatch groups=%ux%ux%u "
			     "mode=0x%08" PRIx32 " shader=0x%016" PRIx64 "\n",
			     thread_group_x, thread_group_y, thread_group_z, mode,
			     sh_ctx.GetCs().cs_regs.data_addr);
		}
		return;
	}

	Common::LockGuard lock(m_context.GetMutex());
	if (sh_ctx.GetCs().cs_regs.data_addr == 0) {
		LOGF("GraphicsRenderDispatchDirect: temporary: ignoring dispatch with null CS shader, "
		     "groups=%ux%ux%u mode=%u\n",
		     thread_group_x, thread_group_y, thread_group_z, mode);
		return;
	}

	constexpr uint32_t DISPATCH_INITIATOR_USE_THREAD_DIMENSIONS = 1u << 5u;
	constexpr uint32_t DISPATCH_INITIATOR_BASE_BITS             = 0x41u;
	constexpr uint32_t DISPATCH_INITIATOR_MODIFIER_BITS         = 0xa038u;
	constexpr uint32_t DISPATCH_INITIATOR_KNOWN_MASK =
	    DISPATCH_INITIATOR_BASE_BITS | DISPATCH_INITIATOR_MODIFIER_BITS;

	const uint32_t unknown_mode_bits = mode & ~DISPATCH_INITIATOR_KNOWN_MASK;
	if (unknown_mode_bits != 0) {
		static std::atomic<uint32_t> log_count {0};
		if (log_count.fetch_add(1, std::memory_order_relaxed) < 32) {
			LOGF("GraphicsRenderDispatchDirect: unknown dispatch initiator bits "
			     "mode=0x%08" PRIx32 " unknown=0x%08" PRIx32 " shader=0x%016" PRIx64
			     " groups=%ux%ux%u\n",
			     mode, unknown_mode_bits, sh_ctx.GetCs().cs_regs.data_addr, thread_group_x,
			     thread_group_y, thread_group_z);
		}
	}

	const auto& cs_regs = sh_ctx.GetCs();
	const auto& sh_regs = ctx.GetShaderRegisters();
	const bool  use_thread_dimensions = (mode & DISPATCH_INITIATOR_USE_THREAD_DIMENSIONS) != 0;

	ShaderComputeInputInfo input_info {};
	ShaderProgram          compute_program;
	if (auto* prepared = GpuPipeline::t_prepared_compute; prepared != nullptr) {
		// KYTY_GPU_PIPELINE: the front walked this dispatch's SRT (PrefetchDispatchDirect).
		input_info      = prepared->input_info;
		compute_program = prepared->program;
	} else {
		EXIT_IF(GpuPipeline::OnBack() && WalkFan::t_prewalk == nullptr); // walks there only with KYTY_GPU_FAN
		input_info = DirectDispatchInputInfo(cs_regs, thread_group_x, thread_group_y,
		                                     thread_group_z, mode, async_compute);
		PipelineProbe::BeginItem();
		compute_program =
		    m_context.GetPipelineCache().GetComputeProgram(cs_regs, sh_regs, input_info);
		NoteComputeItem(input_info);
	}
	const PipelineProbe::ScopedRecordPhase record_phase;
	if (use_thread_dimensions) {
		input_info.dispatch_threads_num[0]    = thread_group_x;
		input_info.dispatch_threads_num[1]    = thread_group_y;
		input_info.dispatch_threads_num[2]    = thread_group_z;
	}

	const auto& program   = *input_info.stage.program;
	const auto& resources = *input_info.stage.resources;
	if (LiveKnobs::SkipShader(program.shader_hash)) {
		ResetBindings();
		return;
	}
	if (resources.specialization_reads.empty()) {
		// Cached metadata addresses can be reused as ordinary buffers; preserve their guest writes.
		UpdateComputeMetaClears(input_info, buffer);
		if (TryConsumeComputeImageClear(input_info, buffer, thread_group_x, thread_group_y,
		                               thread_group_z, mode)) {
			ResetBindings();
			return;
		}
	}

	if (use_thread_dimensions) {
		const uint32_t old_x = thread_group_x;
		const uint32_t old_y = thread_group_y;
		const uint32_t old_z = thread_group_z;
		thread_group_x       = input_info.workgroup_counts[0];
		thread_group_y       = input_info.workgroup_counts[1];
		thread_group_z       = input_info.workgroup_counts[2];

		static std::atomic<uint32_t> log_count {0};
		if (log_count.fetch_add(1, std::memory_order_relaxed) < 32) {
			LOGF("GraphicsRenderDispatchDirect: use-thread-dimensions %ux%ux%u / %ux%ux%u -> "
			     "groups %ux%ux%u\n",
			     old_x, old_y, old_z, std::max(cs_regs.cs_regs.num_thread_x, 1u),
			     std::max(cs_regs.cs_regs.num_thread_y, 1u),
			     std::max(cs_regs.cs_regs.num_thread_z, 1u), thread_group_x, thread_group_y,
			     thread_group_z);
		}
	}

	if (const char* spec = std::getenv("KYTY_DISPATCH_LOG");
	    spec != nullptr && Libs::Graphics::PipelineStats::Matches(
	                           Libs::Graphics::PipelineStats::ParseSpec(spec), program.shader_hash)) {
		static std::atomic<uint32_t> logged {0};
		if (logged.fetch_add(1, std::memory_order_relaxed) < 24) {
			LOGF("[dispatch] hash=0x%016" PRIx64 " groups=%ux%ux%u local=%ux%ux%u\n",
			     program.shader_hash, thread_group_x, thread_group_y, thread_group_z,
			     input_info.threads_num[0], input_info.threads_num[1], input_info.threads_num[2]);
		}
	}
	buffer.EndRendering(PassEnd::Compute);
	auto& pipeline =
	    m_context.GetPipelineCache().GetComputePipeline(input_info, compute_program);
	auto& bindings = m_compute_bindings;
	PrepareBindings(input_info.stage, bindings);
	if (program.bindings.dispatch_thread_dword != ShaderRecompiler::IR::PushData::NoStart) {
		std::copy(std::begin(input_info.dispatch_threads_num), std::end(input_info.dispatch_threads_num),
		          bindings.shader_data.begin() + program.bindings.dispatch_thread_dword);
	}
	PreparedBindings* descriptor_stage = &bindings;
	FindBuffers(std::span {&descriptor_stage, 1u});
	if (program.info.uses_dma) {
		m_context.PrepareBda();
	}
	RebindImages(bindings);
	BindSharedMemory(m_context, input_info, bindings);
	RebindBuffers(bindings);

	auto              vk_buffer        = buffer.Handle();
	CommitBindings(buffer, vk::PipelineBindPoint::eCompute, pipeline,
	               std::span {&descriptor_stage, 1u});
	bool has_storage_writes = bindings.shared_memory.buffer != nullptr ||
	    HasShaderBufferWrites(input_info.stage);
	has_storage_writes =
	    std::any_of(program.info.images.begin(), program.info.images.end(),
	                [](const auto& image) {
		                return image.written &&
		                       image.resource_class ==
		                           ShaderRecompiler::IR::ImageResourceClass::Storage;
	                }) ||
	    has_storage_writes;
	if (has_storage_writes) {
		// A host fence used to serialize every dispatch. Preserve its read-before-write ordering
		// while allowing the queue to execute asynchronously.
		ShaderWriteHazardBarrier(vk_buffer, vk::PipelineStageFlagBits::eComputeShader);
	}
	if (Config::GraphicsDebugDumpEnabled()) {
		const auto sampled_images = std::count_if(
		    program.info.images.begin(), program.info.images.end(), [](const auto& image) {
			    return image.resource_class == ShaderRecompiler::IR::ImageResourceClass::Sampled;
		    });
		const uint32_t frame_num = static_cast<uint32_t>(m_context.GetGpu().GetFrameNum());
		LOGF("GraphicsRenderDispatchDirect: frame=%u shader=0x%016" PRIx64
		     " hash=0x%016" PRIx64 " tick=%" PRIu64 " completed_tick=%" PRIu64
		     " groups=%ux%ux%u mode=0x%08" PRIx32 " local=%ux%ux%u "
		     "buffers=%zu textures=%zu sampled=%zu storage=%zu samplers=%zu push=%u\n",
		     frame_num, sh_ctx.GetCs().cs_regs.data_addr, program.shader_hash,
		     m_context.GetCommandScheduler().CurrentTick(),
		     m_context.GetCommandScheduler().GetMasterSemaphore().KnownGpuTick(),
		     thread_group_x, thread_group_y, thread_group_z, mode,
		     input_info.threads_num[0], input_info.threads_num[1],
		     input_info.threads_num[2], program.info.buffers.size(), program.info.images.size(),
		     sampled_images, program.info.images.size() - sampled_images,
		     program.info.samplers.size(),
		     program.bindings.UsesPushData()
		         ? static_cast<uint32_t>(sizeof(ShaderRecompiler::IR::PushData))
		         : 0u);
		for (uint32_t i = 0; i < program.info.buffers.size(); i++) {
			const auto& buffer = program.info.buffers[i];
			const auto  r      = DecodeNativeDescriptor<ShaderBufferResource>(resources.buffers[i]);
			LOGF("  CS buffer[%u]: source=%u usage=%s addr=0x%012" PRIx64
			     " stride=%u records=%u format=%u\n",
			     i, buffer.source, buffer.written ? "read-write" : "read-only", r.Base48(),
			     r.Stride(), r.NumRecords(), r.RawFormat());
		}
		for (uint32_t i = 0; i < program.info.images.size(); i++) {
			const auto& image = program.info.images[i];
			const auto  r     = DecodeNativeDescriptor<ShaderTextureResource>(resources.images[i]);
			LOGF("  CS texture[%u]: source=%u usage=%s sampled=%s addr=0x%010" PRIx64
			     " type=%u fmt=%u extent=%ux%u depth=%u levels=%u tile=%u\n",
			     i, image.source, image.written ? "read-write" : "read-only",
			     image.resource_class == ShaderRecompiler::IR::ImageResourceClass::Sampled
			         ? "true"
			         : "false",
			     r.Base40(), static_cast<uint32_t>(r.Type()), static_cast<uint32_t>(r.Format()),
			     static_cast<uint32_t>(r.Width5()) + 1u, static_cast<uint32_t>(r.Height5()) + 1u,
			     static_cast<uint32_t>(r.Depth()) + 1u,
			     r.Type() == Prospero::ImageType::kColor2DMsaa ||
			             r.Type() == Prospero::ImageType::kColor2DMsaaArray
			         ? 1u
			         : static_cast<uint32_t>(image.r128 ? r.LastLevel() : r.MaxMip()) + 1u,
			     static_cast<uint32_t>(r.TileMode()));
		}
		for (uint32_t i = 0; i < program.info.samplers.size(); i++) {
			const auto r = DecodeNativeDescriptor<ShaderSamplerResource>(
			    resources.samplers[program.info.samplers[i].snapshot_index]);
			LOGF("  CS sampler[%u]: source=%u clamp=%u/%u/%u filter=%u/%u/%u mip=%u "
			     "lod=%u-%u bias=%d\n",
			     i, program.info.samplers[i].source, static_cast<uint32_t>(r.ClampX()),
			     static_cast<uint32_t>(r.ClampY()), static_cast<uint32_t>(r.ClampZ()),
			     static_cast<uint32_t>(r.XyMagFilter()), static_cast<uint32_t>(r.XyMinFilter()),
			     static_cast<uint32_t>(r.ZFilter()), static_cast<uint32_t>(r.MipFilter()),
			     static_cast<uint32_t>(r.MinLod()), static_cast<uint32_t>(r.MaxLod()),
			     static_cast<int32_t>(r.LodBias()));
		}
	}

	vk_buffer.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline.pipeline);
	buffer.MarkGpu("misc");
	{
		const ScopedDebugLabel label(vk_buffer, "cs", program.shader_hash);
		// A packed program runs group_pack guest groups along X per host group (x is even).
		const uint32_t host_x = thread_group_x / std::max(program.info.group_pack, 1u);
		RecordGuestDispatch(vk_buffer, ComputeGroupLimits(m_context.GetGraphics()),
		                    {host_x, thread_group_y, thread_group_z}, program, pipeline);
	}
	Common::PerfStats::Count(Common::PerfStats::Counter::Dispatches);
	m_context.GetCommandScheduler().NoteWork();
	buffer.MarkGpu("cs", program.shader_hash);

	// The removed host fence also ordered read-only dispatches before later writers.
	ShaderAccessBarrier(vk_buffer, vk::PipelineStageFlagBits::eComputeShader);
	ResetBindings();
}

void RenderExecutor::DispatchIndirect(uint64_t submit_id, CommandBuffer& buffer,
                                      uint64_t args_addr, uint32_t mode, bool async_compute) {
	EXIT_IF(buffer.IsInvalid() || args_addr == 0 || (args_addr & 3u) != 0 ||
	        (mode & Pm4::COMPUTE_DISPATCH_INITIATOR_USE_THREAD_DIMENSIONS) != 0);
	m_context.GetCommandScheduler().PopPendingOperations();
	buffer.SetDebugInfo(static_cast<uint32_t>(CommandBufferDebugOp::DispatchIndirect), submit_id,
	                    static_cast<uint32_t>(args_addr), static_cast<uint32_t>(args_addr >> 32u),
	                    0, mode, buffer.GetShaders().GetCs().cs_regs.data_addr);
	Common::LockGuard lock(m_context.GetMutex());
	vk::DispatchIndirectCommand args {};
	const bool cpu_args = !m_context.GetBufferCache().HasGpuDirtyBytes(args_addr, sizeof(args)) &&
	                      LibKernel::Memory::TryReadBacking(args_addr, &args, sizeof(args));
	if (cpu_args && (args.x == 0 || args.y == 0 || args.z == 0)) {
		return;
	}
	const auto limits = ComputeGroupLimits(m_context.GetGraphics());
	// Arguments the CPU knows past the host limits: recorded as direct vkCmdDispatchBase pieces.
	// GPU-written ones: clamped to the limits by a fix-up pass (logged when it clamps).
	const bool split_on_cpu = cpu_args && !DispatchFits({args.x, args.y, args.z}, limits);
	const auto& cs_regs = buffer.GetShaders().GetCs();
	if (cs_regs.cs_regs.data_addr == 0) {
		return;
	}
	ShaderComputeInputInfo input_info {};
	input_info.async_compute = async_compute;
	input_info.indirect_args_address = args_addr;
	input_info.bvh_live              = LiveBvhOptions();
	input_info.lane_branch_live      = LiveLaneBranches();
	input_info.dead_lane_live        = LiveDeadLane();
	input_info.rt_half_live          = RtHalfFor(LiveRtHalf(), m_context.GetBufferCache().RetraceBuffer() != nullptr);
	input_info.rt_fill_live          = LiveRtFill();
	if ((input_info.rt_half_live == 3u || (input_info.rt_half_live == 0u && HalfRateTiles::EnvMode() == HalfRateTiles::kModeAdaptive)) &&
	    input_info.rt_fill_live == HalfRateTiles::kFillRetracePass) {
		input_info.rt_fill_live = HalfRateTiles::kFillNearest4; // that code marks pass 2 of rt_half=2
	}
	const auto pass2_input = input_info; // rt_half=2 pass 2 starts from the same inputs
	PipelineProbe::BeginItem();
	const auto compute_program = m_context.GetPipelineCache().GetComputeProgram(
	    cs_regs, buffer.GetRegisters().GetShaderRegisters(), input_info);
	NoteComputeItem(input_info);
	const PipelineProbe::ScopedRecordPhase record_phase;
	if (input_info.stage.program != nullptr &&
	    LiveKnobs::SkipShader(input_info.stage.program->shader_hash)) {
		return;
	}
	buffer.EndRendering(PassEnd::Compute);
	// rt_half=2 (two dispatches, shader/halfRateTiles.h): pass 1 starts an empty compact list.
	auto* const retrace = m_context.GetBufferCache().RetraceBuffer();
	const bool  two_pass = retrace != nullptr && !HalfRateTiles::LoopDiagnostic() &&
	                      input_info.half_rate_tiles == HalfRateTiles::kVariantAdaptive;
	if (two_pass) {
		const std::array<uint32_t, 4> start {0u, 1u, 1u, 0u};
		buffer.Handle().updateBuffer(retrace->Handle(), 0, sizeof(start), start.data());
		vk::MemoryBarrier reset {};
		reset.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
		reset.dstAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite;
		buffer.Handle().pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eComputeShader, {}, 1,
		                                &reset, 0, nullptr, 0, nullptr);
	}
	auto& pipeline = m_context.GetPipelineCache().GetComputePipeline(input_info, compute_program);
	auto& bindings = m_compute_bindings;
	PrepareBindings(input_info.stage, bindings);
	PreparedBindings* descriptor_stage = &bindings;
	FindBuffers(std::span {&descriptor_stage, 1u});
	const auto& program = *input_info.stage.program;
	if (program.info.uses_dma) {
		m_context.PrepareBda();
	}
	BindSharedMemory(m_context, input_info, bindings, args_addr);
	RebindImages(bindings);
	// Acquiring arguments can merge cache buffers; finalize shader bindings afterward.
	const auto [args_buffer, args_offset] = m_context.GetBufferCache().ObtainBuffer(
	    args_addr, sizeof(vk::DispatchIndirectCommand), false);
	EXIT_IF(args_buffer == nullptr || (args_offset & 3u) != 0);
	RebindBuffers(bindings);
	vk::Buffer indirect_buffer = args_buffer->Handle();
	uint64_t   indirect_offset = args_offset;
	if (!cpu_args && IndirectDispatchClampEnabled()) {
		// Recorded before the guest bindings: the fix-up binds its own pipeline and push data.
		const auto clamped = GetIndirectDrawFixup().RecordDispatchClamp(
		    buffer, args_buffer->BufferDeviceAddress() + args_offset, limits, args_addr);
		indirect_buffer = clamped.buffer;
		indirect_offset = clamped.offset;
	}
	CommitBindings(buffer, vk::PipelineBindPoint::eCompute, pipeline,
	               std::span {&descriptor_stage, 1u});
	const auto vk_buffer = buffer.Handle();
	const bool has_storage_writes = bindings.shared_memory.buffer != nullptr ||
	    HasShaderBufferWrites(input_info.stage) ||
	    std::any_of(program.info.images.begin(), program.info.images.end(), [](const auto& image) {
		    return image.written && image.resource_class ==
		                                ShaderRecompiler::IR::ImageResourceClass::Storage;
	    });
	if (has_storage_writes) {
		ShaderWriteHazardBarrier(vk_buffer, vk::PipelineStageFlagBits::eComputeShader);
	}
	vk::MemoryBarrier barrier {};
	barrier.srcAccessMask = vk::AccessFlagBits::eShaderWrite | vk::AccessFlagBits::eTransferWrite;
	barrier.dstAccessMask = vk::AccessFlagBits::eIndirectCommandRead;
	vk_buffer.pipelineBarrier(vk::PipelineStageFlagBits::eAllGraphics |
	                              vk::PipelineStageFlagBits::eComputeShader |
	                              vk::PipelineStageFlagBits::eTransfer,
	                          vk::PipelineStageFlagBits::eDrawIndirect, {},
	                          1, &barrier, 0, nullptr, 0, nullptr);
	vk_buffer.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline.pipeline);
	buffer.MarkGpu("misc");
	{
		const ScopedDebugLabel label(vk_buffer, "cs-indirect", program.shader_hash);
		if (split_on_cpu) {
			RecordGuestDispatch(vk_buffer, limits, {args.x, args.y, args.z}, program, pipeline);
		} else {
			vk_buffer.dispatchIndirect(indirect_buffer, indirect_offset);
		}
	}
	Common::PerfStats::Count(Common::PerfStats::Counter::Dispatches);
	m_context.GetCommandScheduler().NoteWork();
	buffer.MarkGpu("cs-indirect", program.shader_hash);
	ShaderAccessBarrier(vk_buffer, vk::PipelineStageFlagBits::eComputeShader);
	ResetBindings();
	if (two_pass) {
		DispatchRetracePass(buffer, cs_regs, pass2_input, args_addr, *retrace);
	}
}

// rt_half=2 pass 2: the same kernel as the re-trace variant, one 8x8 group per compact-list entry
// that pass 1 wrote (indirect arguments at the start of the re-trace buffer), with the guest's
// bindings of this dispatch.
void RenderExecutor::DispatchRetracePass(CommandBuffer& buffer, const HW::ComputeShaderInfo& cs_regs,
                                         ShaderComputeInputInfo input_info, uint64_t args_addr, Buffer& retrace) {
	const auto vk_buffer = buffer.Handle();
	vk::MemoryBarrier listed {};
	listed.srcAccessMask = vk::AccessFlagBits::eShaderWrite;
	listed.dstAccessMask = vk::AccessFlagBits::eIndirectCommandRead | vk::AccessFlagBits::eShaderRead |
	                       vk::AccessFlagBits::eShaderWrite;
	vk_buffer.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader,
	                          vk::PipelineStageFlagBits::eDrawIndirect | vk::PipelineStageFlagBits::eComputeShader, {}, 1,
	                          &listed, 0, nullptr, 0, nullptr);
	input_info.rt_fill_live    = HalfRateTiles::kFillRetracePass;
	const auto compute_program = m_context.GetPipelineCache().GetComputeProgram(
	    cs_regs, buffer.GetRegisters().GetShaderRegisters(), input_info);
	if (input_info.stage.program == nullptr) {
		return;
	}
	auto& pipeline = m_context.GetPipelineCache().GetComputePipeline(input_info, compute_program);
	auto& bindings = m_compute_bindings;
	PrepareBindings(input_info.stage, bindings);
	PreparedBindings* descriptor_stage = &bindings;
	FindBuffers(std::span {&descriptor_stage, 1u});
	if (input_info.stage.program->info.uses_dma) {
		m_context.PrepareBda();
	}
	BindSharedMemory(m_context, input_info, bindings, args_addr);
	RebindImages(bindings);
	RebindBuffers(bindings);
	CommitBindings(buffer, vk::PipelineBindPoint::eCompute, pipeline, std::span {&descriptor_stage, 1u});
	ShaderWriteHazardBarrier(vk_buffer, vk::PipelineStageFlagBits::eComputeShader);
	vk_buffer.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline.pipeline);
	{
		const ScopedDebugLabel label(vk_buffer, "cs-retrace", input_info.stage.program->shader_hash);
		vk_buffer.dispatchIndirect(retrace.Handle(), 0);
	}
	Common::PerfStats::Count(Common::PerfStats::Counter::Dispatches);
	buffer.MarkGpu("cs-retrace", input_info.stage.program->shader_hash);
	ShaderAccessBarrier(vk_buffer, vk::PipelineStageFlagBits::eComputeShader);
	ResetBindings();
}

} // namespace Libs::Graphics
