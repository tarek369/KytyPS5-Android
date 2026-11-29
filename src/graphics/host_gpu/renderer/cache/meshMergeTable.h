#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_CACHE_MESHMERGETABLE_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_CACHE_MESHMERGETABLE_H_

#include "common/common.h"
#include "graphics/host_gpu/renderer/cache/streamBuffer.h"
#include "graphics/host_gpu/vulkanCommon.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace Libs::Graphics {

struct GraphicContext;
class CommandScheduler;

// Host-written tables for KYTY_MESH_MERGE (renderer/meshMerge.h): one slot per merged emulated
// mesh dispatch, holding the per-draw records its workgroups read. The dispatch is recorded when
// its first draw is, the later draws fill their records in before the command buffer is submitted.
// A slot is free again once the command buffer (tick) that used it has completed.
class MeshMergeTable {
public:
	static constexpr uint32_t SlotBytes     = 8192;
	static constexpr uint32_t SlotsPerChunk = 512;

	struct Slot {
		uint8_t*          data    = nullptr;
		vk::DeviceAddress address = 0;
		Buffer*           buffer  = nullptr;
		uint64_t          offset  = 0; // in `buffer`
	};

	MeshMergeTable(GraphicContext& graphics, CommandScheduler& scheduler);
	~MeshMergeTable();
	KYTY_CLASS_NO_COPY(MeshMergeTable);

	// A zeroed slot owned by the current command buffer.
	[[nodiscard]] Slot Acquire();
	// Makes host writes to [byte_offset, byte_offset + size) of the slot visible to the device.
	void Flush(const Slot& slot, uint64_t byte_offset, uint64_t size);

private:
	struct Chunk {
		std::unique_ptr<Buffer> buffer;
		uint32_t                used = 0;
		uint64_t                tick = 0; // of the latest slot handed out
	};

	GraphicContext&    m_graphics;
	CommandScheduler&  m_scheduler;
	std::vector<Chunk> m_chunks;
	size_t             m_current = 0;
};

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_CACHE_MESHMERGETABLE_H_
