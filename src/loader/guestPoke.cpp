#include "loader/guestPoke.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace Loader::GuestPoke {

namespace {

constexpr uint64_t kPage      = 0x4000; // the guest page size (the backing table's granule)
constexpr uint64_t kScanChunk = 0x100000;

MemoryAccess g_access;
std::vector<std::pair<uint64_t, uint64_t>> g_direct; // module segments, readable in place

// A read that may be served from the module image or from the backing store.
bool RawRead(uint64_t vaddr, void* data, uint64_t size) {
	for (const auto& [begin, length]: g_direct) {
		if (vaddr >= begin && vaddr - begin < length && size <= length - (vaddr - begin)) {
			std::memcpy(data, reinterpret_cast<const void*>(vaddr), size);
			return true;
		}
	}
	return g_access.read != nullptr && g_access.read(vaddr, data, size);
}
void (*g_sink)(const char*) = nullptr;

// Calls [visit](address, bytes, count) for the readable parts of [lo, hi): megabyte chunks, or
// page by page where a chunk is not entirely mapped. Each piece carries [extra] bytes beyond its
// last start position when they are readable, so a match that starts in the piece but ends in the
// next one is still seen: [count] is the number of start positions, [bytes] has count + extra
// bytes where the read allowed it (`available` tells how many).
template <typename Visit>
uint64_t ForEachPiece(uint64_t lo, uint64_t hi, size_t extra, Visit&& visit) {
	std::vector<uint8_t> buffer(kScanChunk + extra);
	uint64_t             readable = 0;
	auto try_piece = [&](uint64_t at, uint64_t count) {
		const auto with_extra = count + extra;
		if (at + with_extra <= kMaxAddress && RawRead(at, buffer.data(), with_extra)) {
			visit(at, buffer.data(), count, with_extra);
			readable += count;
			return true;
		}
		if (RawRead(at, buffer.data(), count)) {
			visit(at, buffer.data(), count, count);
			readable += count;
			return true;
		}
		return false;
	};
	for (uint64_t at = lo; at < hi; at += kScanChunk) {
		const auto count = std::min<uint64_t>(kScanChunk, hi - at);
		if (try_piece(at, count)) {
			continue;
		}
		for (uint64_t page = at; page < at + count; page += kPage) {
			try_piece(page, std::min<uint64_t>(kPage, at + count - page));
		}
	}
	return readable;
}

} // namespace

void SetMemoryAccess(const MemoryAccess& access) {
	g_access = access;
}

void SetDirectReadRanges(std::vector<std::pair<uint64_t, uint64_t>> ranges) {
	g_direct = std::move(ranges);
}

void SetLogSink(void (*sink)(const char* line)) {
	g_sink = sink;
}

void Log(const char* format, ...) {
	char    line[512];
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	std::fprintf(stderr, "[poke] %s\n", line);
	if (g_sink != nullptr) {
		g_sink(line);
	}
}

bool ValidRange(uint64_t vaddr, uint64_t size) {
	return size != 0 && vaddr >= kMinAddress && vaddr < kMaxAddress && size <= kMaxAddress - vaddr;
}

bool Read(uint64_t vaddr, void* data, uint64_t size) {
	return data != nullptr && ValidRange(vaddr, size) && RawRead(vaddr, data, size);
}

bool Write(uint64_t vaddr, const void* data, uint64_t size) {
	return g_access.write != nullptr && data != nullptr && ValidRange(vaddr, size) &&
	       g_access.write(vaddr, data, size);
}

const char* PokeResultName(PokeResult result) {
	switch (result) {
		case PokeResult::Written: return "written";
		case PokeResult::AlreadySet: return "already set";
		case PokeResult::Unmapped: return "unmapped";
		case PokeResult::BadRange: return "bad range";
		case PokeResult::Mismatch: return "expect mismatch";
	}
	return "?";
}

PokeResult Poke(uint64_t vaddr, const PatternScan::Pattern& patch,
                const PatternScan::Pattern* expect) {
	const auto size = patch.Size();
	if (size == 0 || size > kMaxPatchBytes || !ValidRange(vaddr, size)) {
		return PokeResult::BadRange;
	}
	uint8_t current[kMaxPatchBytes];
	if (!Read(vaddr, current, size)) {
		return PokeResult::Unmapped;
	}
	if (expect != nullptr && expect->Size() != 0) {
		if (expect->Size() > size) {
			return PokeResult::BadRange;
		}
		for (size_t index = 0; index < expect->Size(); index++) {
			if (expect->mask[index] != 0 && expect->bytes[index] != current[index]) {
				return PokeResult::Mismatch;
			}
		}
	}
	uint8_t next[kMaxPatchBytes];
	std::memcpy(next, current, size);
	for (size_t index = 0; index < size; index++) {
		if (patch.mask[index] != 0) {
			next[index] = patch.bytes[index];
		}
	}
	if (std::memcmp(next, current, size) == 0) {
		return PokeResult::AlreadySet;
	}
	return Write(vaddr, next, size) ? PokeResult::Written : PokeResult::Unmapped;
}

std::vector<uint64_t> Scan(const PatternScan::Pattern& pattern, uint64_t lo, uint64_t hi,
                           size_t align, size_t max_hits, uint64_t* bytes_scanned) {
	std::vector<uint64_t> hits;
	if (bytes_scanned != nullptr) {
		*bytes_scanned = 0;
	}
	if (pattern.Size() == 0 || lo < kMinAddress || hi > kMaxAddress ||
	    lo >= hi || max_hits == 0) {
		return hits;
	}
	align = std::max<size_t>(align, 1);
	const auto scanned = ForEachPiece(
	    lo, hi, pattern.Size() - 1,
	    [&](uint64_t at, const uint8_t* bytes, uint64_t count, uint64_t available) {
		    const uint8_t first = pattern.bytes[0]; // patterns always start with a real byte
		    const uint64_t begin = (align - at % align) % align;
		    for (uint64_t index = begin; index < count && hits.size() < max_hits; index += align) {
			    if (bytes[index] == first && index + pattern.Size() <= available &&
			        PatternScan::MatchesAt(bytes + index, pattern)) {
				    hits.push_back(at + index);
			    }
		    }
	    });
	if (bytes_scanned != nullptr) {
		*bytes_scanned = scanned;
	}
	return hits;
}

std::vector<uint64_t> PointerScan(uint64_t value_lo, uint64_t value_hi, uint64_t lo, uint64_t hi,
                                  size_t max_hits) {
	std::vector<uint64_t> hits;
	if (lo < kMinAddress || hi > kMaxAddress || lo >= hi || max_hits == 0) {
		return hits;
	}
	lo = (lo + 7) & ~uint64_t {7};
	ForEachPiece(lo, hi, 0, [&](uint64_t at, const uint8_t* bytes, uint64_t count, uint64_t) {
		for (uint64_t index = 0; index + 8 <= count && hits.size() < max_hits; index += 8) {
			if (((at + index) & 7) != 0) {
				continue;
			}
			uint64_t value = 0;
			std::memcpy(&value, bytes + index, sizeof(value));
			if (value >= value_lo && value <= value_hi) {
				hits.push_back(at + index);
			}
		}
	});
	return hits;
}

} // namespace Loader::GuestPoke
