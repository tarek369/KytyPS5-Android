#ifndef KYTY_LOADER_ASTRO_PATCHES_H_
#define KYTY_LOADER_ASTRO_PATCHES_H_

// Astro Bot code patches that need code caves (free 0xCC function padding) and computed relative
// jumps, so the mods JSON cannot express them as fixed bytes. Each one finds its sites by byte
// pattern and either applies completely or not at all. Ported from AstroHybrid
// (github.com/imnotsharingmyname/pcportastrobot, AstroHybrid.App/Services/GameSetup.cs).
// Dependency-free: tests/GamePatchTests.cpp runs them on synthetic images.

#include "loader/patternScan.h"

#include <string>
#include <vector>

namespace Loader::AstroPatches {

using PatternScan::Region;

struct Range {
	uint64_t va   = 0; // module-relative, like Region::va
	size_t   size = 0;
};

struct Result {
	bool               applied = false;
	std::string        message; // what was done, or why it was skipped (one line)
	std::vector<Range> written; // every range changed, for the instruction cache flush
};

// ClothSimulation::get_dt_us is pinned to 16666 us and the ApCloth step dt is clamped to <= 1/60 s,
// so capes and blankets stay stable while the game itself runs at a lower, real-time frame rate
// (AstroHybrid F02; paired with KYTY_GAME_SPEED).
Result ApplyClothClamp(const std::vector<Region>& regions);

// Skips Physics contact resolution when the contact shape pointer (r15) is NULL (AstroHybrid F08,
// "Havok contact shape NULL guard"; seen at the end of Trunk of Funk).
Result ApplyHavokContactGuard(const std::vector<Region>& regions);

// Names usable as {"builtin": "<name>"} in a mods JSON entry.
constexpr const char* kClothClamp        = "astro_cloth_clamp";
constexpr const char* kHavokContactGuard = "astro_havok_contact_guard";

// Dispatches by name; applied = false and a message for an unknown name.
Result ApplyBuiltin(const std::string& name, const std::vector<Region>& regions);

} // namespace Loader::AstroPatches

#endif // KYTY_LOADER_ASTRO_PATCHES_H_
