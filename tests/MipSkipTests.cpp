// Compile-time checks for the skip-top-mip level rules (graphics/host_gpu/renderer/image/mipSkip.h).
#include "graphics/host_gpu/renderer/image/mipSkip.h"

#include <cstdio>

namespace MS = Libs::Graphics::MipSkip;

namespace {
constexpr MS::Geometry Tex(uint32_t w, uint32_t h, uint32_t levels) {
	return {.width = w, .height = h, .levels = levels, .is_2d = true, .block = true};
}
} // namespace

// Off unless enabled; only large mipped plain 2D color textures.
static_assert(MS::SkipFor(false, Tex(2048, 2048, 12)) == 0);
static_assert(MS::SkipFor(true, Tex(2048, 2048, 12)) == 1);
static_assert(MS::SkipFor(true, Tex(1024, 256, 11)) == 1);
static_assert(MS::SkipFor(true, Tex(512, 512, 10)) == 0);
static_assert(MS::SkipFor(true, Tex(2048, 2048, 1)) == 0);
static_assert(MS::SkipFor(true, {.width = 2048, .height = 2048, .levels = 12, .is_2d = false, .block = true}) == 0);
// Uncompressed textures (lookup and noise tables) keep every level.
static_assert(MS::SkipFor(true, {.width = 2048, .height = 2048, .levels = 12, .is_2d = true}) == 0);
static_assert(MS::SkipFor(true, {.width = 2048, .height = 2048, .levels = 12, .is_2d = true,
                                 .depth_fmt = true, .block = true}) == 0);
static_assert(MS::SkipFor(true, {.width = 2048, .height = 2048, .levels = 12, .samples = 4,
                                 .is_2d = true, .block = true}) == 0);
static_assert(MS::SkipFor(true, {.width = 2048, .height = 2048, .levels = 12, .is_2d = true,
                                 .metadata = true, .block = true}) == 0);

// Guest levels map one down; guest level 0 lands on host level 0 (guest level 1).
static_assert(MS::HostRange({0, 12}, 1, 11) == MS::LevelRange {0, 11});
static_assert(MS::HostRange({0, 1}, 1, 11) == MS::LevelRange {0, 1});
static_assert(MS::HostRange({1, 1}, 1, 11) == MS::LevelRange {0, 1});
static_assert(MS::HostRange({3, 2}, 1, 11) == MS::LevelRange {2, 2});
static_assert(MS::HostRange({11, 1}, 1, 11) == MS::LevelRange {10, 1});
static_assert(MS::HostRange({0, 0}, 1, 11) == MS::LevelRange {0, 1});
// No skip: unchanged.
static_assert(MS::HostRange({3, 2}, 0, 12) == MS::LevelRange {3, 2});

// The min LOD clamp loses the levels that are gone below the view base.
static_assert(MS::HostMinLod(0, 0, 1) == 0);
static_assert(MS::HostMinLod(512, 0, 1) == 256);
static_assert(MS::HostMinLod(128, 0, 1) == 0);
static_assert(MS::HostMinLod(512, 2, 1) == 512);

// Accounting keeps about a quarter of a square mipped texture.
static_assert(MS::AccountedBytes(1000, 2048, 2048, 12, 0) == 1000);
static_assert(MS::AccountedBytes(1u << 24, 2048, 2048, 12, 1) > (1u << 24) / 4 - (1u << 16));
static_assert(MS::AccountedBytes(1u << 24, 2048, 2048, 12, 1) < (1u << 24) / 4 + (1u << 16));

int main() {
	std::printf("MipSkipTests: ok\n");
	return 0;
}
