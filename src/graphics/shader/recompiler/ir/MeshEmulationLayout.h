#ifndef EMULATOR_SRC_GRAPHICS_SHADER_RECOMPILER_IR_MESHEMULATIONLAYOUT_H_
#define EMULATOR_SRC_GRAPHICS_SHADER_RECOMPILER_IR_MESHEMULATIONLAYOUT_H_

#include "common/assert.h"
#include "graphics/shader/recompiler/ir/ShaderIR.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

namespace Libs::Graphics::ShaderRecompiler::IR {

// Mesh emulation (no VK_EXT_mesh_shader). The mesh stage runs as a compute shader with the same
// workgroup layout. Workgroup (x, y) owns record slot y * groups_x + x: max_vertices vertex
// records of MeshEmulationLayout::stride_dwords dwords, and max_primitives triangles of three
// uint32 indices into the whole vertex buffer. Unused and culled triangle slots repeat one
// index, so the rasterizer drops them; a generated vertex shader reads the records back by
// gl_VertexIndex for one indexed triangle-list draw. Primitive order follows workgroup order,
// as with native mesh shading.
inline constexpr uint32_t MeshEmulationIndexDwords = 3u;

// KYTY_MESH_MERGE (ShaderMeshInputInfo::merge): one dispatch serves several draws. Push dwords
// 0..1 hold the device address of a table (one slot per dispatch):
//   header dword 0: draws in the slot (filled in as draws join), 1: workgroups of those draws
//           in all, MeshMergeEndsDword + i: the workgroup index where draw i ends (running sum);
//   at MeshMergeHeaderBytes: one MeshMergeRecordDwords record per draw, the push data (PushData)
//           the draw would have had if it were dispatched alone.
// Workgroup g of the dispatch belongs to the first draw that ends after g (found by a binary
// search over the ends); its ids within the draw are the ones the draw's own dispatch would give.
// Workgroups past the last draw return at once (the dispatch is recorded before the last draw is
// known, with room for more draws).
inline constexpr uint32_t MeshMergeRecordDwords      = PushData::DwordCount;
inline constexpr uint32_t MeshMergeRecordBytes       = MeshMergeRecordDwords * sizeof(uint32_t);
inline constexpr uint32_t MeshMergeHeaderBytes       = 256;
inline constexpr uint32_t MeshMergeCountDword        = 0;
inline constexpr uint32_t MeshMergeTotalDword        = 1;
inline constexpr uint32_t MeshMergeEndsDword         = 4;
inline constexpr uint32_t MeshMergeMaxDraws          = 60;
// The merge variant reads its constant buffers as storage buffers, bound whole with the draw's
// offset in the record (default), instead of through 64 KiB uniform windows that draws of
// different offsets often miss (KYTY_MESH_MERGE_UBO=uniform opts out).
[[nodiscard]] inline bool MeshMergeUniformAsStorage() {
	static const bool value = [] {
		const char* text = std::getenv("KYTY_MESH_MERGE_UBO");
		return text == nullptr || std::strcmp(text, "uniform") != 0;
	}();
	return value;
}
static_assert((MeshMergeEndsDword + MeshMergeMaxDraws) * sizeof(uint32_t) <= MeshMergeHeaderBytes);

// Draws of one merged dispatch share their descriptors, but a draw's storage buffers sit at
// different offsets of the same host buffer, and its flattened SRT (the draw's constants, which the
// renderer uploads per draw) at another offset of the upload buffer. The dispatch binds each such
// buffer whole and the record carries the offsets, in the push range after the shader data:
// dword MeshMergeOffsetDword(bindings) + slot is added to the slot's memory-offset byte, dword
// MeshMergeSrtDword(bindings) to every flattened SRT dword index. NoStart: no room, the draws'
// offsets must match to share a dispatch.
[[nodiscard]] inline uint32_t MeshMergeOffsetDword(const Bindings& bindings) {
	if (!bindings.UsesPushData()) {
		return PushData::NoStart;
	}
	return PushData::StartFor(bindings.push_data_start_dword + bindings.ShaderDataDwords(),
	                          bindings.BufferSlotCount() + 1u);
}

[[nodiscard]] inline uint32_t MeshMergeSrtDword(const Bindings& bindings) {
	const auto start = MeshMergeOffsetDword(bindings);
	return start == PushData::NoStart ? start : start + bindings.BufferSlotCount();
}

struct MeshEmulationField {
	StageOutputKind kind       = StageOutputKind::Position;
	uint32_t        index      = 0; // Export index (clip/cull plane, parameter index).
	uint32_t        location   = 0; // Parameter location.
	uint32_t        offset     = 0; // Dword offset in the vertex record.
	uint32_t        components = 0;

	bool operator==(const MeshEmulationField& other) const = default;
};

struct MeshEmulationLayout {
	std::vector<MeshEmulationField> fields;
	uint32_t                        stride_dwords       = 0;
	uint32_t                        clip_distance_count = 0;
	uint32_t                        cull_distance_count = 0;

	[[nodiscard]] const MeshEmulationField* Find(StageOutputKind kind, uint32_t index) const {
		for (const auto& field: fields) {
			if (field.kind == kind && field.index == index) {
				return &field;
			}
		}
		return nullptr;
	}
	[[nodiscard]] bool Has(StageOutputKind kind) const {
		for (const auto& field: fields) {
			if (field.kind == kind) {
				return true;
			}
		}
		return false;
	}

	bool operator==(const MeshEmulationLayout& other) const = default;
};

// Mesh outputs are what the native mesh path supports: Position, Parameter, Clip/CullDistance
// and Layer. Layer is a per-vertex record field; the rasterizer takes it from the provoking
// vertex, which is where the native mesh path reads its per-primitive value from.
[[nodiscard]] inline uint32_t MeshEmulationComponents(StageOutputKind kind) {
	switch (kind) {
		case StageOutputKind::Position:
		case StageOutputKind::Parameter: return 4u;
		case StageOutputKind::ClipDistance:
		case StageOutputKind::CullDistance:
		case StageOutputKind::Layer: return 1u;
		default:
			EXIT("mesh emulation: unsupported mesh output kind=%u\n", static_cast<uint32_t>(kind));
	}
	return 0u;
}

[[nodiscard]] inline MeshEmulationLayout BuildMeshEmulationLayout(
    std::span<const StageOutput> outputs) {
	MeshEmulationLayout layout;
	layout.fields.reserve(outputs.size());
	for (const auto& output: outputs) {
		if (layout.Find(output.kind, output.index) != nullptr) {
			continue;
		}
		const auto components = MeshEmulationComponents(output.kind);
		layout.fields.push_back({output.kind, output.index, output.location, layout.stride_dwords,
		                         components});
		layout.stride_dwords += components;
		if (output.kind == StageOutputKind::ClipDistance) {
			layout.clip_distance_count = std::max(layout.clip_distance_count, output.index + 1u);
		} else if (output.kind == StageOutputKind::CullDistance) {
			layout.cull_distance_count = std::max(layout.cull_distance_count, output.index + 1u);
		}
	}
	// A record is never empty, so slot addressing stays meaningful for position-less shaders.
	layout.stride_dwords = std::max(layout.stride_dwords, 1u);
	return layout;
}

} // namespace Libs::Graphics::ShaderRecompiler::IR

#endif // EMULATOR_SRC_GRAPHICS_SHADER_RECOMPILER_IR_MESHEMULATIONLAYOUT_H_
