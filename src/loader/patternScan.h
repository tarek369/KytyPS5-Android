#ifndef KYTY_LOADER_PATTERN_SCAN_H_
#define KYTY_LOADER_PATTERN_SCAN_H_

// Byte-pattern search over loaded program segments, for game patches that must survive a different
// build of the same game (fixed virtual addresses would not). Dependency-free so it can be unit
// tested on the host (tests/GamePatchTests.cpp).
//
// Pattern text: hex bytes, "??" matches any byte (a RIP-relative displacement that differs between
// builds). In a patch text "??" keeps the byte the game has. ASCII spaces are ignored.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Loader::PatternScan {

struct Pattern {
	std::vector<uint8_t> bytes;
	std::vector<uint8_t> mask; // 1 = byte must match / be written, 0 = wildcard / keep

	size_t Size() const { return bytes.size(); }
};

// One contiguous piece of the loaded image: [data, data + size) holds the bytes of virtual address
// range [va, va + size) (relative to the module base).
struct Region {
	uint8_t* data = nullptr;
	size_t   size = 0;
	uint64_t va   = 0;
};

struct Match {
	size_t region = 0;
	size_t offset = 0; // within the region

	uint64_t Va(const std::vector<Region>& regions) const { return regions[region].va + offset; }
};

struct ScanResult {
	size_t count = 0; // all matches, overlapping ones included
	Match  first;
	Match  second; // valid when count >= 2
};

// Parses hex text with "??" wildcards. A pattern must start with, and contain, at least one real
// byte when [require_anchor]; false (and [error] set) on odd length or non-hex characters.
bool ParsePattern(std::string_view text, bool require_anchor, Pattern* out, std::string* error);

// True when [pattern] matches [data] at exactly [pattern.Size()] bytes.
bool MatchesAt(const uint8_t* data, const Pattern& pattern);

// Counts every (overlapping) match of [pattern] in [regions]. Stops counting at [limit] matches
// (0 = no limit) but still reports the first two.
ScanResult Scan(const std::vector<Region>& regions, const Pattern& pattern, size_t limit = 0);

// Every match, in order (used by occurrences "all"; non-overlapping, like a replace-all).
std::vector<Match> ScanAll(const std::vector<Region>& regions, const Pattern& pattern);

// Writes the real bytes of [patch] to [dst]; wildcard positions are left as they are.
void WritePatch(uint8_t* dst, const Pattern& patch);

// Astro Bot frame-rate block: f64 60.0, f32 1/60, 4 bytes padding, u64 microseconds per frame
// (16666 or 16667). The game advances 1/rate per frame from it. Found by its initial values, so it
// works on any build. [count] is the number of blocks found; the block is usable only when it is 1.
struct FrameRateBlock {
	size_t   count = 0;
	uint64_t va    = 0;
};
FrameRateBlock FindFrameRateBlock(const std::vector<Region>& regions);

} // namespace Loader::PatternScan

#endif // KYTY_LOADER_PATTERN_SCAN_H_
