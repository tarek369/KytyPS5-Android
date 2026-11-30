#include "common/frameTimeline.h"

#include "common/logging/log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <unistd.h>
#include <vector>
#if defined(__ANDROID__)
#include <sys/syscall.h>
#endif

namespace Common::FrameTimeline {

namespace {

struct Entry {
	int64_t  ts_ns;
	uint64_t b;
	uint64_t dur_ns;
	uint32_t tid;
	uint32_t a;
	Ev       kind;
};

constexpr size_t kCapacity = 1u << 20;

struct Window {
	int64_t start_ns = 0;
	int64_t end_ns   = 0;
};

std::unique_ptr<Entry[]>                      g_ring;
std::atomic<size_t>                           g_next {0};
std::atomic<bool>                             g_dumped {false};
Window                                        g_window;
std::once_flag                                g_init;
std::mutex                                    g_names_mutex;
std::vector<std::pair<uint32_t, std::string>> g_names;

int64_t NowNs() {
	return std::chrono::duration_cast<std::chrono::nanoseconds>(
	           std::chrono::steady_clock::now().time_since_epoch())
	    .count();
}

uint32_t CurrentTid() {
	thread_local const uint32_t tid = [] {
#if defined(__ANDROID__)
		const auto id = static_cast<uint32_t>(::syscall(SYS_gettid));
#else
		const auto id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(pthread_self()) & 0xffffffu);
#endif
		char name[32] = {};
		pthread_getname_np(pthread_self(), name, sizeof(name));
		std::lock_guard lock(g_names_mutex);
		g_names.emplace_back(id, name);
		return id;
	}();
	return tid;
}

void Dump() {
	const size_t count = std::min(g_next.load(std::memory_order_acquire), kCapacity);
	LOGF("[tl] begin events=%zu\n", count);
	{
		std::lock_guard lock(g_names_mutex);
		for (const auto& [tid, name]: g_names) {
			LOGF("[tl] thread %u %s\n", tid, name.c_str());
		}
	}
	for (size_t i = 0; i < count; i++) {
		const auto& e = g_ring[i];
		LOGF("[tl] %lld %u %u %u %llu %llu\n", static_cast<long long>(e.ts_ns / 1000),
		     static_cast<unsigned>(e.kind), e.tid, e.a, static_cast<unsigned long long>(e.b),
		     static_cast<unsigned long long>(e.dur_ns / 1000));
	}
	LOGF("[tl] end\n");
}

} // namespace

namespace Detail {

std::atomic<bool> g_on {[] {
	const char* value = std::getenv("KYTY_TIMELINE");
	return value != nullptr && value[0] != '\0' && value[0] != '0';
}()};

void RecordSlow(Ev kind, uint32_t a, uint64_t b, uint64_t dur_ns) {
	std::call_once(g_init, [] {
		double start_s = 100.0, len_s = 8.0;
		if (const char* value = std::getenv("KYTY_TIMELINE")) {
			std::sscanf(value, "%lf,%lf", &start_s, &len_s);
		}
		g_ring.reset(new Entry[kCapacity]);
		const int64_t now = NowNs();
		g_window.start_ns = now + static_cast<int64_t>(start_s * 1e9);
		g_window.end_ns   = g_window.start_ns + static_cast<int64_t>(len_s * 1e9);
		LOGF("KYTY_TIMELINE: recording %.0f s after +%.0f s\n", len_s, start_s);
	});
	const int64_t now = NowNs();
	if (now < g_window.start_ns) {
		return;
	}
	if (now >= g_window.end_ns) {
		bool expected = false;
		if (g_dumped.compare_exchange_strong(expected, true)) {
			g_on.store(false, std::memory_order_relaxed);
			Dump();
		}
		return;
	}
	const size_t index = g_next.fetch_add(1, std::memory_order_relaxed);
	if (index >= kCapacity) {
		return;
	}
	g_ring[index] = {now, b, dur_ns, CurrentTid(), a, kind};
}

} // namespace Detail

} // namespace Common::FrameTimeline
