#include "graphics/host_gpu/renderer/cache/meshMergeTable.h"

#include "common/assert.h"
#include "common/logging/log.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/renderer/commandScheduler.h"
#include "graphics/host_gpu/renderer/meshMerge.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>

namespace Libs::Graphics {

static_assert(MeshMergeTable::SlotBytes >=
              ShaderRecompiler::IR::MeshMergeHeaderBytes +
                  ShaderRecompiler::IR::MeshMergeMaxDraws * ShaderRecompiler::IR::MeshMergeRecordBytes);

MeshMergeTable::MeshMergeTable(GraphicContext& graphics, CommandScheduler& scheduler)
    : m_graphics(graphics), m_scheduler(scheduler) {}

MeshMergeTable::~MeshMergeTable() = default;

MeshMergeTable::Slot MeshMergeTable::Acquire() {
	const auto tick = m_scheduler.CurrentTick();
	if (m_chunks.empty() || m_chunks[m_current].used == SlotsPerChunk) {
		// Another chunk whose slots the GPU is done with, else a new one.
		const auto reusable = std::find_if(m_chunks.begin(), m_chunks.end(), [&](const Chunk& chunk) {
			return chunk.used == SlotsPerChunk && chunk.tick != tick &&
			       m_scheduler.GetMasterSemaphore().IsFree(chunk.tick);
		});
		if (reusable != m_chunks.end()) {
			reusable->used = 0;
			m_current      = static_cast<size_t>(reusable - m_chunks.begin());
		} else {
			auto& chunk  = m_chunks.emplace_back();
			chunk.buffer = std::make_unique<Buffer>(
			    m_graphics, m_scheduler, MemoryUsage::Upload, 0,
			    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
			    uint64_t {SlotBytes} * SlotsPerChunk);
			EXIT_IF(chunk.buffer->Mapped().size() < uint64_t {SlotBytes} * SlotsPerChunk);
			m_current = m_chunks.size() - 1u;
			LOGF("Kyty.MeshMergeTable: chunk %zu, %u slots at 0x%016" PRIx64 "\n", m_current,
			     SlotsPerChunk, chunk.buffer->BufferDeviceAddress());
		}
	}
	auto&      chunk  = m_chunks[m_current];
	const auto offset = uint64_t {chunk.used++} * SlotBytes;
	chunk.tick        = tick;
	Slot slot {.data    = chunk.buffer->Mapped().data() + offset,
	           .address = chunk.buffer->BufferDeviceAddress() + offset,
	           .buffer  = chunk.buffer.get(),
	           .offset  = offset};
	// Only the header needs defined contents for workgroups past the last record.
	std::memset(slot.data, 0, ShaderRecompiler::IR::MeshMergeHeaderBytes);
	return slot;
}

void MeshMergeTable::Flush(const Slot& slot, uint64_t byte_offset, uint64_t size) {
	slot.buffer->Flush(slot.offset + byte_offset, size);
}

} // namespace Libs::Graphics
