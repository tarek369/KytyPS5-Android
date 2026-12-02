#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_IMAGE_MIPSKIP_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_IMAGE_MIPSKIP_H_

// Skip the top mip (KYTY_TEX_SKIP_MIP=1, default off): large mipped textures that are only ever
// sampled get a host image without guest level 0, so host level i holds guest level i + 1 at half
// the size. In Astro Bot's Sky Garden level 0 of such textures is 1.9 of 6.6 GB of device memory,
// which is the difference between fitting in a 16 GB tablet and the low-memory killer.
//
// ImageInfo keeps the guest geometry (memory layout, uploads, tracking); only the backing loses a
// level. Uploads drop level 0, views and barriers shift guest levels down by one. The texture
// cache frees the image (guest memory is authoritative: it was never written on the GPU) and
// re-creates it in full as soon as it is bound as anything but a sampled texture, or overlaps an
// image of a different geometry. Known limitation: size queries and texel fetches of a skipped
// texture see the host (half) size; sampled reads, the common case, are unaffected.
//
// The helpers here are pure so tests cover the level rules.

#include <algorithm>
#include <cstdint>

namespace Libs::Graphics::MipSkip {

// Textures with a longer edge below this keep every level: they are small and often UI.
inline constexpr uint32_t MIN_EDGE = 1024;

struct Geometry {
	uint32_t width     = 0;
	uint32_t height    = 0;
	uint32_t depth     = 1;
	uint32_t levels    = 1;
	uint32_t samples   = 1;
	bool     is_2d     = false; // 2D or 2D array, not 1D, 3D or cube-volume
	bool     depth_fmt = false;
	bool     metadata  = false; // DCC/HTILE/CMASK compressed surfaces are render outputs
	// Block-compressed (BC) formats are authored art. Uncompressed ones include lookup and noise
	// tables read with texel fetches, which see the host size: Sky Garden's water turned to
	// white-and-teal patches when they were skipped (2026-12-02).
	bool     block     = false;
};

// Levels to skip for a texture first seen as a sampled texture (0 or 1).
[[nodiscard]] constexpr uint32_t SkipFor(bool enabled, const Geometry& g) {
	if (!enabled || !g.is_2d || !g.block || g.depth_fmt || g.metadata || g.samples != 1 ||
	    g.levels < 2) {
		return 0;
	}
	return std::max(g.width, g.height) >= MIN_EDGE ? 1u : 0u;
}

struct LevelRange {
	uint32_t base  = 0;
	uint32_t count = 1;
	constexpr bool operator==(const LevelRange&) const = default;
};

// Maps a guest level range onto the host image of `host_levels` levels that skipped `skip`
// guest levels. Guest levels below `skip` map onto host level 0 (the next finer level present).
[[nodiscard]] constexpr LevelRange HostRange(LevelRange guest, uint32_t skip, uint32_t host_levels) {
	if (skip == 0 || host_levels == 0) {
		return guest;
	}
	const uint32_t guest_end = guest.base + std::max(guest.count, 1u);
	const uint32_t base      = std::min(guest.base > skip ? guest.base - skip : 0u, host_levels - 1);
	const uint32_t end       = std::clamp(guest_end > skip ? guest_end - skip : 1u, base + 1, host_levels);
	return {base, end - base};
}

// The view's minimum LOD (1/256 units, relative to the view base) once the base moved up by the
// skipped levels below it: those levels are already gone, so the clamp loses them too.
[[nodiscard]] constexpr uint32_t HostMinLod(uint32_t guest_min_lod, uint32_t guest_base, uint32_t skip) {
	const uint32_t dropped = guest_base < skip ? (skip - guest_base) * 256u : 0u;
	return guest_min_lod > dropped ? guest_min_lod - dropped : 0u;
}

// Bytes the cache accounts for a skipped texture: the guest size times the share of texels left
// (levels from `skip` on), so the budget sees the real saving.
[[nodiscard]] constexpr uint64_t AccountedBytes(uint64_t guest_bytes, uint32_t width, uint32_t height,
                                                uint32_t levels, uint32_t skip) {
	if (skip == 0 || levels <= skip) {
		return guest_bytes;
	}
	uint64_t total = 0;
	uint64_t kept  = 0;
	for (uint32_t level = 0; level < levels && level < 16; level++) {
		const uint64_t texels = static_cast<uint64_t>(std::max(width >> level, 1u)) *
		                        std::max(height >> level, 1u);
		total += texels;
		if (level >= skip) kept += texels;
	}
	return total == 0 ? guest_bytes : static_cast<uint64_t>(guest_bytes * (static_cast<double>(kept) / total));
}

// KYTY_TEX_SKIP_MIP=1 enables it (read once).
[[nodiscard]] bool Enabled();

} // namespace Libs::Graphics::MipSkip

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_IMAGE_MIPSKIP_H_
