#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_MESHMERGE_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_MESHMERGE_H_

#include "graphics/shader/recompiler/ir/MeshEmulationLayout.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace Libs::Graphics::MeshMerge {

// KYTY_MESH_MERGE=1 (default off): consecutive emulated mesh draws of one pipeline share a single
// compute dispatch. Each workgroup finds its draw in a per-dispatch table (see
// ShaderRecompiler::IR::MeshMerge*, renderMeshEmulation.cpp, cache/meshMergeTable.h) instead of
// reading push constants. The dispatch is recorded with the first draw; later draws that follow
// it with nothing else recorded on the primary command buffer in between (CommandBuffer::
// PrimaryEpoch) fill in their records and share it. With immediate passes (the default) that
// is one pass break per dispatch instead of one per draw; with --render-pass-mode 2 the passes
// stay open.
[[nodiscard]] inline bool Enabled() {
	static const bool enabled = [] {
		const char* value = std::getenv("KYTY_MESH_MERGE");
		return value != nullptr && std::strcmp(value, "1") == 0;
	}();
	return enabled;
}

// KYTY_MESH_MERGE_MAX=<n>: most draws one dispatch serves (default and limit MeshMergeMaxDraws).
[[nodiscard]] inline uint32_t MaxDraws() {
	static const uint32_t value = [] {
		constexpr auto limit = ShaderRecompiler::IR::MeshMergeMaxDraws;
		const char*    text  = std::getenv("KYTY_MESH_MERGE_MAX");
		if (text == nullptr || *text == '\0') {
			return limit;
		}
		return std::clamp(static_cast<uint32_t>(std::strtoul(text, nullptr, 10)), 1u, limit);
	}();
	return value;
}

// KYTY_MESH_MERGE_FLOOR=<n>: a dispatch is never recorded with fewer workgroups than this (the
// prediction from the previous batch may not shrink below it). Unused workgroups return at once.
[[nodiscard]] inline uint32_t GroupFloor() {
	static const uint32_t value = [] {
		const char* text = std::getenv("KYTY_MESH_MERGE_FLOOR");
		return text == nullptr || *text == '\0' ? 0u
		                                        : static_cast<uint32_t>(std::strtoul(text, nullptr, 10));
	}();
	return value;
}

} // namespace Libs::Graphics::MeshMerge

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_MESHMERGE_H_
