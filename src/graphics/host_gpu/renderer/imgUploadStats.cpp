#include "graphics/host_gpu/renderer/imgUploadStats.h"

#include "common/logging/log.h"
#include "graphics/host_gpu/renderer/cache/refreshCause.h"
#include "graphics/host_gpu/renderer/image/image.h"
#include "kernel/memory.h"

#include <xxhash.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <map>
#include <unordered_map>
#include <vector>

namespace Libs::Graphics::ImgUploadStats {

namespace {

using Source = RefreshCause::Source;
constexpr size_t   kSources     = static_cast<size_t>(Source::Count);
constexpr size_t   kTop         = 14;
constexpr uint64_t kMaxHashSize = 64ull << 20u;

struct Entry {
	std::string                    desc;
	uint64_t                       size  = 0;
	uint64_t                       count = 0;
	std::array<uint64_t, kSources> cpu_cause {};
	std::array<uint64_t, kSources> buf_cause {};
	uint64_t                       hashed     = 0;
	uint64_t                       same       = 0;
	uint64_t                       uniform_n  = 0;
	int                            last_uniform = -2;
	uint32_t                       zero_pct   = 0;
	uint64_t                       last_hash  = 0; // persists across windows
	bool                           has_hash   = false;
	uint32_t                       fill_value = 0;
	bool                           filled     = false;
	bool                           fill_gpu   = false;
	uint64_t                       fill_addr  = 0;
	uint64_t                       fill_size  = 0;
};

struct FillNote {
	uint64_t size;
	uint32_t value;
	bool     gpu;
};

std::mutex                             g_mutex;
std::unordered_map<uint64_t, Entry>    g_entries; // key: address ^ size << 44
std::map<uint64_t, FillNote>           g_fills;
std::chrono::steady_clock::time_point  g_window_start   = std::chrono::steady_clock::now();
uint64_t                               g_window_uploads = 0;
uint64_t                               g_window_bytes   = 0;

uint64_t Key(uint64_t address, uint64_t size) {
	return address ^ (size << 44u);
}

void Flush(double seconds) {
	std::vector<Entry*> sorted;
	for (auto& [key, entry]: g_entries) {
		if (entry.count != 0) {
			sorted.push_back(&entry);
		}
	}
	std::sort(sorted.begin(), sorted.end(),
	          [](const Entry* a, const Entry* b) { return a->count * a->size > b->count * b->size; });
	LOGF("[img-up] window=%.2fs uploads=%" PRIu64 " MiB=%" PRIu64 " distinct=%zu\n", seconds,
	     g_window_uploads, g_window_bytes >> 20u, sorted.size());
	for (size_t i = 0; i < std::min(kTop, sorted.size()); i++) {
		const Entry* entry = sorted[i];
		std::string  cause;
		for (size_t s = 0; s < kSources; s++) {
			if (entry->cpu_cause[s] != 0) {
				cause += " cpu:" + std::string(RefreshCause::Name(static_cast<Source>(s))) + "=" +
				         std::to_string(entry->cpu_cause[s]);
			}
			if (entry->buf_cause[s] != 0) {
				cause += " buf:" + std::string(RefreshCause::Name(static_cast<Source>(s))) + "=" +
				         std::to_string(entry->buf_cause[s]);
			}
		}
		char fill[128] = "";
		if (entry->filled) {
			std::snprintf(fill, sizeof(fill), " lastfill=0x%08x(%s) @0x%" PRIx64 "+0x%" PRIx64, entry->fill_value,
			              entry->fill_gpu ? "gpu" : "cpu", entry->fill_addr, entry->fill_size);
		}
		LOGF("[img-up]   %s n=%" PRIu64 " MiB=%.1f%s hashed=%" PRIu64 " same=%" PRIu64 " uniform=%" PRIu64 "(last %d) zero%%=%u%s\n",
		     entry->desc.c_str(), entry->count,
		     static_cast<double>(entry->count * entry->size) / (1024.0 * 1024.0), cause.c_str(),
		     entry->hashed, entry->same, entry->uniform_n, entry->last_uniform, entry->zero_pct, fill);
	}
	for (auto& [key, entry]: g_entries) {
		entry.count = entry.hashed = entry.same = entry.uniform_n = 0;
		entry.cpu_cause.fill(0);
		entry.buf_cause.fill(0);
	}
	g_window_uploads = g_window_bytes = 0;
}

} // namespace

bool Enabled() {
	static const bool enabled = [] {
		const char* value = std::getenv("KYTY_IMG_UP_LOG");
		return value != nullptr && std::strcmp(value, "1") == 0;
	}();
	return enabled;
}

void NoteFill(uint64_t address, uint64_t size, uint32_t value, bool gpu_path) {
	if (!Enabled()) {
		return;
	}
	std::lock_guard lock(g_mutex);
	g_fills[address] = {size, value, gpu_path};
	static uint64_t n = 0;
	if (++n > 6000 && n <= 6120) {
		LOGF("[fill] addr=0x%010" PRIx64 " size=0x%" PRIx64 " value=0x%08x %s\n", address, size,
		     value, gpu_path ? "gpu" : "cpu");
	}
}

void NoteUpload(const Image& image, bool cpu_dirty, bool buffer_modified) {
	if (!Enabled()) {
		return;
	}
	const auto& info   = image.info;
	uint64_t    hash   = 0;
	bool        hashed = false;
	int         uniform = -2;
	uint64_t    zero_bytes = 0;
	if (cpu_dirty && !buffer_modified && info.data.size != 0 && info.data.size <= kMaxHashSize) {
		static thread_local std::vector<uint8_t> scratch;
		scratch.resize(info.data.size);
		if (LibKernel::Memory::TryReadBacking(info.data.address, scratch.data(), info.data.size)) {
			hash   = XXH3_64bits(scratch.data(), scratch.size());
			hashed = true;
			uniform = std::all_of(scratch.begin(), scratch.end(),
			                      [first = scratch[0]](uint8_t b) { return b == first; })
			              ? static_cast<int>(scratch[0])
			              : -1;
			zero_bytes = static_cast<uint64_t>(std::count(scratch.begin(), scratch.end(), uint8_t {0}));
		}
	}
	std::lock_guard lock(g_mutex);
	auto [it, inserted] = g_entries.try_emplace(Key(info.data.address, info.data.size));
	auto& entry         = it->second;
	if (inserted) {
		char desc[160];
		std::snprintf(desc, sizeof(desc),
		              "addr=0x%010" PRIx64 " size=0x%" PRIx64 " %ux%ux%u fmt=%s tile=%u%s%s",
		              info.data.address, info.data.size, info.extent.width, info.extent.height,
		              info.extent.depth, vk::to_string(info.pixel_format).c_str(),
		              static_cast<uint32_t>(info.tile_mode), image.usage.render_target ? " rt" : "",
		              image.usage.storage ? " uav" : "");
		entry.desc = desc;
		entry.size = info.data.size;
	}
	entry.count++;
	if (cpu_dirty) {
		entry.cpu_cause[static_cast<size_t>(image.dirty_source)]++;
	}
	if (buffer_modified) {
		entry.buf_cause[static_cast<size_t>(image.buffer_source)]++;
	}
	if (hashed) {
		entry.hashed++;
		entry.uniform_n += uniform >= 0 ? 1 : 0;
		entry.last_uniform = uniform;
		entry.zero_pct = static_cast<uint32_t>(zero_bytes * 100 / info.data.size);
		if (entry.has_hash && entry.last_hash == hash) {
			entry.same++;
		}
		entry.last_hash = hash;
		entry.has_hash  = true;
	}
	auto fill = g_fills.upper_bound(info.data.address);
	if (fill != g_fills.begin() && (--fill, fill->first + fill->second.size > info.data.address)) {
		entry.fill_addr  = fill->first;
		entry.fill_size  = fill->second.size;
		entry.filled     = true;
		entry.fill_value = fill->second.value;
		entry.fill_gpu   = fill->second.gpu;
	}
	g_window_uploads++;
	g_window_bytes += info.data.size;
	const auto   now     = std::chrono::steady_clock::now();
	const double seconds = std::chrono::duration<double>(now - g_window_start).count();
	if (seconds >= 1.0) {
		Flush(seconds);
		g_window_start = now;
	}
}

} // namespace Libs::Graphics::ImgUploadStats
