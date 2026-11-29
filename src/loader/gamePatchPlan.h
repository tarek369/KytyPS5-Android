#ifndef KYTY_LOADER_GAME_PATCH_PLAN_H_
#define KYTY_LOADER_GAME_PATCH_PLAN_H_

// The mods JSON (GoldHEN-style) that --game-patch reads, parsed into a plan. Kept apart from the
// loader code so the schema can be unit tested on the host (tests/GamePatchTests.cpp).
//
// "mods": [{"name", "enabled", "memory": [entry...]}], where an entry is one of
//  - fixed address (GoldHEN): {"offset": "0x1234", "off": "<original hex>", "on": "<patched hex>"},
//    verified against the original bytes, for one exact game build;
//  - byte pattern: {"pattern": "<hex, ?? = any byte>", "patch": "<hex, ?? = keep>",
//    "offset": <bytes into the match, default 0>, "occurrences": "unique" (default) | "all"},
//    found by its bytes, so it works across builds; a mod applies as a whole or is skipped;
//  - runtime patch: {"runtime": "scan" | "chain", "patch": "<hex, ?? = keep>", ...}, applied while the
//    game runs to memory it builds on the heap (guestPoke.h): "scan" finds copies by a heap
//    signature ("pattern", "range": ["lo","hi"], "align", "max_hits"), "chain" follows a pointer
//    chain ("base": "module+0x.." | "0x..", "steps": ["*", "+0x40", ...]); both take "offset"
//    (signed, from the match / chain result to the patched bytes), "expect", "verify_ms",
//    "rescan_ms", "max_writes". Re-applied when the game overwrites the value.
//  - builtin: {"builtin": "astro_cloth_clamp" | "astro_havok_contact_guard"}, code-cave patches
//    implemented in C++ (astroPatches.h).
// "version" is optional (missing or "*" = any build).

#include "loader/guestPoke.h"
#include "loader/patternScan.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Loader::GamePatch {

struct Write {
	uint64_t             source_address = 0;
	uint64_t             target_address = 0;
	std::vector<uint8_t> off;
	std::vector<uint8_t> on;
};

// A byte-pattern entry: found by `pattern` (the game's bytes, "??" = any), changed by `patch`
// at `offset` within the match ("??" keeps the game's byte). Works on any build of the game.
struct PatternEntry {
	PatternScan::Pattern pattern;
	PatternScan::Pattern patch;
	size_t               offset = 0;
	bool                 all    = false; // occurrences "all"; default "unique" (exactly one match)
};

// The pattern entries and builtin routines of one mod. A mod applies as a whole or is skipped.
struct PatternMod {
	std::string              name;
	std::vector<PatternEntry> entries;
	std::vector<std::string>  builtins;
};

struct Plan {
	std::vector<PatternMod>  pattern_mods;
	std::vector<GuestPoke::RuntimePatch> runtime_patches;
	std::string              title_id;
	std::string              version;
	std::string              process;
	std::vector<Write>       writes;
	std::vector<std::string> mod_names;
	std::vector<uint64_t>    cave_pages;
};


// Parses JSON text / a file into [plan]; false with [error] set on a malformed file.
bool ParsePlan(std::string_view text, Plan* plan, std::string* error);
bool LoadPlan(const std::filesystem::path& path, Plan* plan, std::string* error);

} // namespace Loader::GamePatch

#endif // KYTY_LOADER_GAME_PATCH_PLAN_H_
