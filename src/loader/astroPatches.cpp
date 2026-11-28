#include "loader/astroPatches.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

namespace Loader::AstroPatches {

namespace {

using PatternScan::Match;
using PatternScan::Pattern;

constexpr size_t kCloth1CaveSize = 13; // 0xCC bytes before ClothSimulation::get_dt_us
constexpr size_t kCloth2CaveSize = 15;
constexpr size_t kCallSize       = 5;
constexpr size_t kHavokCaveSize  = 15;
constexpr size_t kHavokSearch    = 0x80000;
constexpr size_t kClothCallRange = 0x10000;

Result Skipped(std::string message) {
	Result result;
	result.message = std::move(message);
	return result;
}

std::string Format(const char* format, size_t a = 0, size_t b = 0, size_t c = 0) {
	char buffer[200];
	std::snprintf(buffer, sizeof(buffer), format, a, b, c);
	return buffer;
}

std::string Padding(size_t bytes) {
	std::string text;
	for (size_t index = 0; index < bytes; index++) {
		text += "CC";
	}
	return text;
}

Pattern Compile(const std::string& text) {
	Pattern     pattern;
	std::string error;
	// The texts are literals in this file; a typo shows up in the unit tests.
	if (!PatternScan::ParsePattern(text, true, &pattern, &error)) {
		return {};
	}
	return pattern;
}

// Exactly one match in all regions; [count] reports how many there were.
bool FindUnique(const std::vector<Region>& regions, const Pattern& pattern, Match* match,
                size_t* count) {
	const auto result = PatternScan::Scan(regions, pattern);
	*count            = result.count;
	if (result.count != 1) {
		return false;
	}
	*match = result.first;
	return true;
}

void PutRel32(uint8_t* region, size_t at, size_t target, size_t next) {
	const auto relative = static_cast<int32_t>(static_cast<int64_t>(target) -
	                                           static_cast<int64_t>(next));
	std::memcpy(region + at, &relative, sizeof(relative));
}

// The only `prefix, call rel32 -> target, suffix` in [from, to) of one region. -1 when there is none
// or more than one.
long FindUniqueCallTo(const Region& region, const Pattern& prefix, const Pattern& suffix,
                      size_t target, size_t from, size_t to, size_t* count) {
	*count            = 0;
	long       found  = -1;
	const auto total  = prefix.Size() + kCallSize + suffix.Size();
	const auto limit  = std::min(to, region.size);
	if (limit < total) {
		return -1;
	}
	for (size_t at = from; at + total <= limit; at++) {
		const size_t call = at + prefix.Size();
		if (region.data[call] != 0xE8 || !PatternScan::MatchesAt(region.data + at, prefix)) {
			continue;
		}
		int32_t relative = 0;
		std::memcpy(&relative, region.data + call + 1, sizeof(relative));
		if (static_cast<int64_t>(call + kCallSize) + relative != static_cast<int64_t>(target) ||
		    !PatternScan::MatchesAt(region.data + call + kCallSize, suffix)) {
			continue;
		}
		if (++*count > 1) {
			return -1;
		}
		found = static_cast<long>(call);
	}
	return *count == 1 ? found : -1;
}

bool IsFreePadding(const Region& region, size_t at, size_t size) {
	if (at + size > region.size) {
		return false;
	}
	for (size_t index = 0; index < size; index++) {
		if (region.data[at + index] != 0xCC) {
			return false;
		}
	}
	return true;
}

// Two distinct 0xCC padding runs of [kHavokCaveSize] bytes that follow a `ret` at a 16-byte aligned
// function boundary, within +-512 KiB of [site].
bool FindHavokCaves(const Region& region, size_t site, size_t* cave_a, size_t* cave_b) {
	bool         have_a = false;
	const size_t start  = site > kHavokSearch ? site - kHavokSearch : 0;
	const size_t end    = std::min(region.size > 17 ? region.size - 17 : 0, site + kHavokSearch);
	for (size_t at = start; at <= end; at++) {
		if (((region.va + at) & 15) != 0 || region.data[at] != 0xC3 ||
		    !IsFreePadding(region, at + 1, kHavokCaveSize)) {
			continue;
		}
		if (!have_a) {
			*cave_a = at + 1;
			have_a  = true;
		} else {
			*cave_b = at + 1;
			return true;
		}
	}
	return false;
}

} // namespace

Result ApplyClothClamp(const std::vector<Region>& regions) {
	// Functions are separated by 0xCC padding; two paddings next to known code hold the clamp.
	const Pattern cave1 = Compile("FE08C3" + Padding(kCloth1CaveSize) + "488B05");
	const Pattern cave2 = Compile("FE08C3" + Padding(kCloth2CaveSize) + "C5FA1005");
	const Pattern step  = Compile("488B8380000000488B8B88000000C5F8298540F8FFFF4839C8742C");
	const Pattern dt1   = Compile("C578294580");
	const Pattern dt2   = Compile("C5F82945C0");
	const Pattern after = Compile("C4E1F96EC0");

	Match  match_cave1;
	Match  match_cave2;
	Match  match_step;
	size_t cave1_count = 0;
	size_t cave2_count = 0;
	size_t step_count  = 0;
	if (!FindUnique(regions, cave1, &match_cave1, &cave1_count) ||
	    !FindUnique(regions, cave2, &match_cave2, &cave2_count) ||
	    !FindUnique(regions, step, &match_step, &step_count)) {
		return Skipped(Format("cloth clamp skipped (matches: cave1=%zu, cave2=%zu, apCloth=%zu)",
		                      cave1_count, cave2_count, step_count));
	}
	if (match_cave1.region != match_cave2.region || match_cave1.region != match_step.region) {
		return Skipped("cloth clamp skipped (sites are in different segments)");
	}

	const Region& region      = regions[match_cave1.region];
	const size_t  cave1_at    = match_cave1.offset + 3;
	const size_t  get_dt_us   = match_cave1.offset + 3 + kCloth1CaveSize;
	const size_t  cave2_at    = match_cave2.offset + 3;
	const size_t  step_store  = match_step.offset + 14;
	size_t        count1      = 0;
	size_t        count2      = 0;
	const long    call1       = FindUniqueCallTo(region, dt1, after, get_dt_us, 0, region.size, &count1);
	const long    call2       = call1 < 0 ? -1
	                                      : FindUniqueCallTo(region, dt2, after, get_dt_us,
	                                                         static_cast<size_t>(call1),
	                                                         static_cast<size_t>(call1) + kClothCallRange,
	                                                         &count2);
	if (call1 < 0 || call2 < 0) {
		return Skipped(Format("cloth clamp skipped (get_dt_us calls: first=%zu, second=%zu)", count1,
		                      count2));
	}

	uint8_t* code = region.data;
	// get_dt_us() -> mov eax, 16666 (1/60 s in microseconds).
	const uint8_t fixed_us[] = {0xB8, 0x1A, 0x41, 0x00, 0x00};
	std::memcpy(code + call1, fixed_us, sizeof(fixed_us));
	std::memcpy(code + call2, fixed_us, sizeof(fixed_us));

	// cave1: vminss xmm0, xmm0, xmm1; vmovaps [rbp-0x7c0], xmm0 (the instruction replaced at the
	// ApCloth step); ret.
	const uint8_t clamp[] = {0xC5, 0xFA, 0x5D, 0xC1, 0xC5, 0xF8, 0x29, 0x85, 0x40, 0xF8, 0xFF, 0xFF, 0xC3};
	std::memcpy(code + cave1_at, clamp, sizeof(clamp));

	// cave2: mov edx, 1/60f; vmovq xmm1, rdx; jmp cave1.
	const uint8_t load_limit[] = {0xBA, 0x89, 0x88, 0x88, 0x3C, 0xC4, 0xE1, 0xF9, 0x6E, 0xCA};
	std::memcpy(code + cave2_at, load_limit, sizeof(load_limit));
	code[cave2_at + 10] = 0xE9;
	PutRel32(code, cave2_at + 11, cave1_at, cave2_at + 15);

	// ApCloth step: call cave2; 3-byte nop.
	code[step_store] = 0xE8;
	PutRel32(code, step_store + 1, cave2_at, step_store + 5);
	const uint8_t nop3[] = {0x0F, 0x1F, 0x00};
	std::memcpy(code + step_store + 5, nop3, sizeof(nop3));

	Result done;
	done.applied = true;
	done.written = {{region.va + static_cast<uint64_t>(call1), sizeof(fixed_us)},
	                {region.va + static_cast<uint64_t>(call2), sizeof(fixed_us)},
	                {region.va + cave1_at, sizeof(clamp)},
	                {region.va + cave2_at, sizeof(load_limit) + 5},
	                {region.va + step_store, 5 + sizeof(nop3)}};
	done.message = Format("cloth 60 Hz clamp applied (get_dt_us calls at 0x%zx and 0x%zx, ApCloth at 0x%zx)",
	                     region.va + static_cast<size_t>(call1), region.va + static_cast<size_t>(call2),
	                     region.va + step_store);
	return done;
}

Result ApplyHavokContactGuard(const std::vector<Region>& regions) {
	// vucomiss xmm6, xmm7; jb +0x13a
	const Pattern site_pattern = Compile("C5F82EF70F823A010000");
	Match         site_match;
	size_t        site_count = 0;
	if (!FindUnique(regions, site_pattern, &site_match, &site_count)) {
		return Skipped(Format("havok contact shape guard skipped (site matches=%zu)", site_count));
	}
	const Region& region  = regions[site_match.region];
	const size_t  site    = site_match.offset;
	const size_t  skip    = site + 10;
	const size_t  contact = skip + 0x13A;

	size_t cave_a = 0;
	size_t cave_b = 0;
	if (contact >= region.size || !FindHavokCaves(region, site, &cave_a, &cave_b)) {
		return Skipped(Format("havok contact shape guard skipped (caves not found near 0x%zx)",
		                      region.va + site));
	}

	uint8_t* code = region.data;
	// Cave A: vucomiss xmm6, xmm7; jae skip; jmp caveB (15 bytes).
	const uint8_t cave_a_head[] = {0xC5, 0xF8, 0x2E, 0xF7, 0x0F, 0x83};
	std::memcpy(code + cave_a, cave_a_head, sizeof(cave_a_head));
	PutRel32(code, cave_a + 6, skip, cave_a + 10);
	code[cave_a + 10] = 0xE9;
	PutRel32(code, cave_a + 11, cave_b, cave_a + 15);

	// Cave B: test r15, r15; jz skip; jmp contact (14 bytes).
	const uint8_t cave_b_head[] = {0x4D, 0x85, 0xFF, 0x0F, 0x84};
	std::memcpy(code + cave_b, cave_b_head, sizeof(cave_b_head));
	PutRel32(code, cave_b + 5, skip, cave_b + 9);
	code[cave_b + 9] = 0xE9;
	PutRel32(code, cave_b + 10, contact, cave_b + 14);

	// Site: jmp caveA; 5-byte nop.
	code[site] = 0xE9;
	PutRel32(code, site + 1, cave_a, site + 5);
	const uint8_t nop5[] = {0x0F, 0x1F, 0x44, 0x00, 0x00};
	std::memcpy(code + site + 5, nop5, sizeof(nop5));

	Result done;
	done.applied = true;
	done.written = {{region.va + cave_a, 15}, {region.va + cave_b, 14}, {region.va + site, 10}};
	done.message = Format("havok contact shape NULL guard applied (site=0x%zx, caveA=0x%zx, caveB=0x%zx)",
	                     region.va + site, region.va + cave_a, region.va + cave_b);
	return done;
}

Result ApplyBuiltin(const std::string& name, const std::vector<Region>& regions) {
	if (name == kClothClamp) {
		return ApplyClothClamp(regions);
	}
	if (name == kHavokContactGuard) {
		return ApplyHavokContactGuard(regions);
	}
	return Skipped("unknown builtin \"" + name + "\"");
}

} // namespace Loader::AstroPatches
