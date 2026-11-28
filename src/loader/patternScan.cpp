#include "loader/patternScan.h"

#include <algorithm>
#include <cstring>

namespace Loader::PatternScan {

namespace {

int HexValue(char c) {
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

// Index of the first real (non-wildcard) byte, or Size() when there is none.
size_t AnchorIndex(const Pattern& pattern) {
	for (size_t index = 0; index < pattern.Size(); index++) {
		if (pattern.mask[index] != 0) {
			return index;
		}
	}
	return pattern.Size();
}

// Calls [visit](offset) for every match start in [region]; [visit] returns false to stop.
template <class Visit>
void ScanRegion(const Region& region, const Pattern& pattern, size_t anchor, Visit visit) {
	const size_t length = pattern.Size();
	if (length == 0 || anchor >= length || region.data == nullptr || region.size < length) {
		return;
	}
	const uint8_t  anchor_byte = pattern.bytes[anchor];
	const uint8_t* begin       = region.data;
	const size_t   last_start  = region.size - length;
	size_t         position    = 0;
	while (position <= last_start) {
		const auto* hit = static_cast<const uint8_t*>(
		    std::memchr(begin + position + anchor, anchor_byte, last_start - position + 1));
		if (hit == nullptr) {
			return;
		}
		const size_t start = static_cast<size_t>(hit - begin) - anchor;
		if (MatchesAt(begin + start, pattern) && !visit(start)) {
			return;
		}
		position = start + 1;
	}
}

} // namespace

bool ParsePattern(std::string_view text, bool require_anchor, Pattern* out, std::string* error) {
	Pattern parsed;
	size_t  digits = 0;
	for (size_t index = 0; index < text.size(); index++) {
		const char c = text[index];
		if (c == ' ') {
			continue;
		}
		if (index + 1 >= text.size()) {
			*error = "odd number of hex digits";
			return false;
		}
		const char next = text[++index];
		if (c == '?' && next == '?') {
			parsed.bytes.push_back(0);
			parsed.mask.push_back(0);
			digits++;
			continue;
		}
		const int high = HexValue(c);
		const int low  = HexValue(next);
		if (high < 0 || low < 0) {
			*error = "not a hex byte or ??";
			return false;
		}
		parsed.bytes.push_back(static_cast<uint8_t>(high * 16 + low));
		parsed.mask.push_back(1);
		digits++;
	}
	if (digits == 0) {
		*error = "empty";
		return false;
	}
	if (require_anchor && AnchorIndex(parsed) == parsed.Size()) {
		*error = "only wildcards";
		return false;
	}
	*out = std::move(parsed);
	return true;
}

bool MatchesAt(const uint8_t* data, const Pattern& pattern) {
	for (size_t index = 0; index < pattern.Size(); index++) {
		if (pattern.mask[index] != 0 && data[index] != pattern.bytes[index]) {
			return false;
		}
	}
	return true;
}

ScanResult Scan(const std::vector<Region>& regions, const Pattern& pattern, size_t limit) {
	ScanResult   result;
	const size_t anchor = AnchorIndex(pattern);
	for (size_t index = 0; index < regions.size(); index++) {
		ScanRegion(regions[index], pattern, anchor, [&](size_t offset) {
			if (result.count == 0) {
				result.first = Match {index, offset};
			} else if (result.count == 1) {
				result.second = Match {index, offset};
			}
			result.count++;
			return limit == 0 || result.count < limit;
		});
		if (limit != 0 && result.count >= limit) {
			break;
		}
	}
	return result;
}

std::vector<Match> ScanAll(const std::vector<Region>& regions, const Pattern& pattern) {
	std::vector<Match> matches;
	const size_t       anchor = AnchorIndex(pattern);
	for (size_t index = 0; index < regions.size(); index++) {
		size_t next_free = 0;
		ScanRegion(regions[index], pattern, anchor, [&](size_t offset) {
			if (offset >= next_free) {
				matches.push_back(Match {index, offset});
				next_free = offset + pattern.Size();
			}
			return true;
		});
	}
	return matches;
}

void WritePatch(uint8_t* dst, const Pattern& patch) {
	for (size_t index = 0; index < patch.Size(); index++) {
		if (patch.mask[index] != 0) {
			dst[index] = patch.bytes[index];
		}
	}
}

FrameRateBlock FindFrameRateBlock(const std::vector<Region>& regions) {
	constexpr size_t kBlockSize = 24;
	Pattern          prefix;
	prefix.bytes.assign(kBlockSize, 0);
	prefix.mask.assign(kBlockSize, 0);
	const double rate = 60.0;
	const float  step = 1.0f / 60.0f;
	std::memcpy(prefix.bytes.data(), &rate, sizeof(rate));
	std::memcpy(prefix.bytes.data() + 8, &step, sizeof(step));
	std::fill(prefix.mask.begin(), prefix.mask.begin() + 12, uint8_t {1});

	FrameRateBlock found;
	for (const auto& match: ScanAll(regions, prefix)) {
		uint64_t micros = 0;
		std::memcpy(&micros, regions[match.region].data + match.offset + 16, sizeof(micros));
		if (micros == 16666 || micros == 16667) {
			found.count++;
			found.va = match.Va(regions);
		}
	}
	return found;
}

} // namespace Loader::PatternScan
