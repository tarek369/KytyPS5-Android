#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_RECORDSHADOWMODEL_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_RECORDSHADOWMODEL_H_

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

// The decisions behind RecordShadow (recordShadow.h), on plain integers so that they can be unit
// tested without Vulkan. Each Redundant* call answers "is the device already in this state?" and,
// when it is not, records the state the caller is about to issue. All handles are opaque ids
// (0 = none).
//
// Ported in idea from Jetsku/KytyPS5 int22 (GPL-2.0): its draw encoder keeps pipeline, push
// constant and vertex/index buffer shadows.
namespace Libs::Graphics {

class RecordShadowModel {
public:
	static constexpr uint32_t kMaxPushBytes   = 128; // sizeof(ShaderRecompiler::IR::PushData)
	static constexpr uint32_t kMaxPushRanges  = 4;
	static constexpr uint32_t kMaxVertexSlots = 16;

	enum Bit : uint32_t {
		Pipeline      = 1u << 0u,
		PushConstants = 1u << 1u,
		VertexIndex   = 1u << 2u,
	};

	// Called once per draw, after its pass is open and before its first recorded call. Everything
	// is forgotten when the command buffer or the pass serial differ from the previous draw's
	// (nothing else may have recorded into the same pass), and the push constants when the pipeline
	// layout changes (an incompatible layout disturbs them). Returns true if everything was
	// forgotten.
	bool BeginDraw(uint64_t command, uint64_t pass_serial, uint64_t layout, uint32_t mask) {
		m_mask = mask;
		if (mask == 0) {
			// Draws recorded without the shadow change state it cannot see.
			m_command = 0;
			return false;
		}
		if (command != m_command || pass_serial != m_serial) {
			m_command = command;
			m_serial  = pass_serial;
			m_layout  = layout;
			m_pipeline = 0;
			ForgetPush();
			m_vertex_count = 0;
			m_index_valid  = false;
			return true;
		}
		if (layout != m_layout) {
			m_layout = layout;
			ForgetPush();
		}
		return false;
	}

	[[nodiscard]] bool RedundantPipeline(uint64_t pipeline) {
		if ((m_mask & Pipeline) == 0) {
			return false;
		}
		if (m_pipeline == pipeline) {
			return true;
		}
		m_pipeline = pipeline;
		return false;
	}

	// vkCmdPushConstants(layout, stages, offset 0, size, data).
	[[nodiscard]] bool RedundantPush(uint64_t layout, uint32_t stages, uint32_t size,
	                                 const void* data) {
		if ((m_mask & PushConstants) == 0) {
			return false;
		}
		if (layout != m_layout || size > kMaxPushBytes) {
			// Not trackable: whatever this push overwrites is no longer known.
			ForgetPush();
			m_layout = layout;
			return false;
		}
		PushRange* same      = nullptr;
		PushRange* free_slot = nullptr;
		for (auto& range: m_push) {
			if (!range.valid) {
				free_slot = free_slot != nullptr ? free_slot : &range;
			} else if (range.stages == stages) {
				same = &range;
			}
		}
		// A later, shorter push leaves the bytes past it as they were, so an entry holds the
		// device's actual bytes [0, entry size): a push is redundant when it lies inside them.
		if (same != nullptr && size <= same->size && std::memcmp(same->bytes.data(), data, size) == 0) {
			return true;
		}
		// This push overwrites bytes [0, size) of every stage in `stages`: entries that share a
		// stage with it no longer hold what they recorded (all ranges here start at offset 0).
		for (auto& range: m_push) {
			if (range.valid && &range != same && (range.stages & stages) != 0) {
				range.valid = false;
				free_slot   = free_slot != nullptr ? free_slot : &range;
			}
		}
		PushRange* target = same != nullptr ? same : free_slot;
		if (target != nullptr) {
			if (target != same) {
				target->size = 0;
			}
			target->valid  = true;
			target->stages = stages;
			target->size   = std::max(target->size, size);
			std::memcpy(target->bytes.data(), data, size);
		}
		return false;
	}

	// vkCmdBindVertexBuffers2(0, count, ...); slots past `count` keep what an earlier bind left.
	[[nodiscard]] bool RedundantVertex(uint32_t count, const uint64_t* buffers,
	                                   const uint64_t* offsets, const uint64_t* sizes) {
		if ((m_mask & VertexIndex) == 0) {
			return false;
		}
		if (count > kMaxVertexSlots) {
			m_vertex_count = 0; // not trackable
			return false;
		}
		bool same = count <= m_vertex_count;
		for (uint32_t i = 0; same && i < count; i++) {
			same = m_vertex_buffers[i] == buffers[i] && m_vertex_offsets[i] == offsets[i] &&
			       m_vertex_sizes[i] == sizes[i];
		}
		if (same) {
			return true;
		}
		for (uint32_t i = 0; i < count; i++) {
			m_vertex_buffers[i] = buffers[i];
			m_vertex_offsets[i] = offsets[i];
			m_vertex_sizes[i]   = sizes[i];
		}
		m_vertex_count = std::max(m_vertex_count, count);
		return false;
	}

	[[nodiscard]] bool RedundantIndex(uint64_t buffer, uint64_t offset, uint32_t type) {
		if ((m_mask & VertexIndex) == 0) {
			return false;
		}
		if (m_index_valid && m_index_buffer == buffer && m_index_offset == offset &&
		    m_index_type == type) {
			return true;
		}
		m_index_valid  = true;
		m_index_buffer = buffer;
		m_index_offset = offset;
		m_index_type   = type;
		return false;
	}

private:
	struct PushRange {
		bool                               valid  = false;
		uint32_t                           stages = 0;
		uint32_t                           size   = 0; // bytes [0, size) are known
		std::array<uint8_t, kMaxPushBytes> bytes {};
	};

	void ForgetPush() {
		for (auto& range: m_push) {
			range.valid = false;
		}
	}

	uint32_t                              m_mask     = 0;
	uint64_t                              m_command  = 0;
	uint64_t                              m_serial   = UINT64_MAX;
	uint64_t                              m_layout   = 0;
	uint64_t                              m_pipeline = 0;
	std::array<PushRange, kMaxPushRanges> m_push {};
	uint32_t                              m_vertex_count = 0;
	std::array<uint64_t, kMaxVertexSlots> m_vertex_buffers {};
	std::array<uint64_t, kMaxVertexSlots> m_vertex_offsets {};
	std::array<uint64_t, kMaxVertexSlots> m_vertex_sizes {};
	bool                                  m_index_valid  = false;
	uint64_t                              m_index_buffer = 0;
	uint64_t                              m_index_offset = 0;
	uint32_t                              m_index_type   = 0;
};

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_RECORDSHADOWMODEL_H_
