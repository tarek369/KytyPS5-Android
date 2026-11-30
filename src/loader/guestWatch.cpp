#include "loader/guestWatch.h"

#include "common/hostArch.h"

#if KYTY_HOST_ARM64 && defined(__ANDROID__)

#include "common/singleton.h"
#include "common/stringUtils.h"
#include "cpu/guestCpu.h"
#include "kernel/addressFold.h"
#include "loader/guestPoke.h"
#include "loader/runtimeLinker.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <thread>
#include <ucontext.h>
#include <unistd.h>
#include <vector>

namespace Loader::GuestWatch {

namespace {

constexpr size_t   kMaxPages    = 2048;
constexpr size_t   kMaxRanges   = 256;
constexpr size_t   kRing        = 4096;
constexpr uint32_t kDefaultMax  = 4000000;
constexpr int      kUnprotected = PROT_READ | PROT_WRITE;

struct Event {
	std::atomic<uint64_t> seq {0}; // fault number + 1 once the slot is complete
	uint64_t              addr       = 0;
	uint64_t              rip        = 0; // guest RIP, or the host PC when guest == false
	uint64_t              regs[5]    = {}; // rdi rsi rdx rcx rax
	uint64_t              stack[4]   = {}; // [rsp + 0 .. 24]
	uint64_t              frames[4]  = {}; // return addresses from the rbp chain
	uint32_t              tid        = 0;
	bool                  is_write   = false;
	bool                  guest      = false;
	bool                  in_range   = false;
	uint32_t              offset     = 0; // addr - start of the armed range it fell in
};

struct Range {
	uint64_t lo = 0;
	uint64_t hi = 0;
};

Range                 g_ranges[kMaxRanges];
std::atomic<size_t>   g_range_count {0};
std::atomic<uint64_t> g_pages[kMaxPages];
std::atomic<uint8_t>  g_open[kMaxPages]; // 1 while the page is unprotected, waiting to be re-armed
std::atomic<size_t>   g_page_count {0};
Event                 g_ring[kRing];
std::atomic<uint64_t> g_total {0};
std::atomic<uint64_t> g_cap {kDefaultMax};
std::atomic<bool>     g_active {false};
std::atomic<bool>     g_thread_running {false};
std::atomic<bool>     g_hook_installed {false};
std::atomic<uint64_t> g_scan_generation {0};
uint64_t              g_page_size = 4096;

bool SafeRead(uint64_t address, void* data, size_t size) noexcept {
	iovec local {data, size};
	iovec remote {reinterpret_cast<void*>(address), size};
	return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(size);
}

int FindPage(uint64_t page) noexcept {
	const auto count = g_page_count.load(std::memory_order_acquire);
	for (size_t i = 0; i < count; i++) {
		if (g_pages[i].load(std::memory_order_relaxed) == page) {
			return static_cast<int>(i);
		}
	}
	return -1;
}

bool InRange(uint64_t address, uint32_t* offset) noexcept {
	const auto count = g_range_count.load(std::memory_order_acquire);
	for (size_t i = 0; i < count; i++) {
		if (address >= g_ranges[i].lo && address < g_ranges[i].hi) {
			*offset = static_cast<uint32_t>(address - g_ranges[i].lo);
			return true;
		}
	}
	return false;
}

void FillStack(Event* event, const Cpu::GuestCpu::GuestRegisters& regs) noexcept {
	using Regs = Cpu::GuestCpu::GuestRegisters;
	event->regs[0] = regs.gpr[Regs::kRdi];
	event->regs[1] = regs.gpr[Regs::kRsi];
	event->regs[2] = regs.gpr[Regs::kRdx];
	event->regs[3] = regs.gpr[Regs::kRcx];
	event->regs[4] = regs.gpr[Regs::kRax];
	SafeRead(regs.gpr[Regs::kRsp], event->stack, sizeof(event->stack));
	uint64_t frame = regs.gpr[Regs::kRbp];
	for (size_t i = 0; i < 4 && frame != 0 && (frame & 7u) == 0; i++) {
		uint64_t record[2] = {};
		if (!SafeRead(frame, record, sizeof(record))) {
			break;
		}
		event->frames[i] = record[1];
		if (record[0] <= frame) {
			break;
		}
		frame = record[0];
	}
}

std::string HexString(uint64_t value) {
	char text[24];
	std::snprintf(text, sizeof(text), "0x%" PRIx64, value);
	return text;
}

std::string Describe(uint64_t vaddr) {
	auto* program = Common::Singleton<Loader::RuntimeLinker>::Instance()->FindProgramByAddr(vaddr);
	char  text[160];
	if (program == nullptr) {
		std::snprintf(text, sizeof(text), "0x%" PRIx64, vaddr);
	} else {
		std::snprintf(text, sizeof(text), "0x%" PRIx64 "(%s+0x%" PRIx64 ")", vaddr,
		              Common::FilenameWithoutDirectory(Common::PathToGenericString(program->file_name)).c_str(),
		              vaddr - program->base_vaddr);
	}
	return text;
}

struct Aggregate {
	std::set<uint32_t> offsets;
	uint64_t count     = 0;
	uint64_t in_range  = 0;
	uint64_t writes    = 0;
};

void Report(const Event& e, uint64_t n) {
	std::string line = "[watch] #" + std::to_string(n) + " tid=" + std::to_string(e.tid) +
	                   (e.is_write ? " W " : " R ") + "addr=" + HexString(e.addr) +
	                   (e.in_range ? " off=" + HexString(e.offset) + " " : " (page only) ");
	char buf[256];
	if (e.guest) {
		line += "rip=" + Describe(e.rip);
		std::snprintf(buf, sizeof(buf), " rdi=%" PRIx64 " rsi=%" PRIx64 " rdx=%" PRIx64 " rcx=%" PRIx64 " rax=%" PRIx64,
		              e.regs[0], e.regs[1], e.regs[2], e.regs[3], e.regs[4]);
		line += buf;
		line += " stack=";
		for (const auto v: e.stack) {
			line += Describe(v) + ",";
		}
		line += " bt=";
		for (const auto v: e.frames) {
			line += Describe(v) + ",";
		}
	} else {
		std::snprintf(buf, sizeof(buf), "host pc=0x%" PRIx64, e.rip);
		line += buf;
	}
	GuestPoke::Log("%s", line.c_str());
}

void Disarm() {
	g_active.store(false, std::memory_order_release);
	const auto count = g_page_count.load(std::memory_order_acquire);
	for (size_t i = 0; i < count; i++) {
		mprotect(reinterpret_cast<void*>(g_pages[i].load()), g_page_size, kUnprotected);
		g_open[i].store(0);
	}
}

void PrintSummary(const std::map<std::pair<uint64_t, bool>, Aggregate>& table, uint64_t total) {
	std::vector<std::pair<std::pair<uint64_t, bool>, Aggregate>> rows(table.begin(), table.end());
	std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.second.count > b.second.count; });
	GuestPoke::Log("[watch] summary: %" PRIu64 " faults, %zu distinct sites", total, rows.size());
	for (size_t i = 0; i < rows.size() && i < 40; i++) {
		std::string offsets;
		for (const auto offset: rows[i].second.offsets) {
			offsets += " " + HexString(offset);
		}
		GuestPoke::Log("[watch]   %s %s count=%" PRIu64 " in-range=%" PRIu64 " writes=%" PRIu64 " offs:%s",
		               rows[i].first.second ? "guest" : "host ", Describe(rows[i].first.first).c_str(),
		               rows[i].second.count, rows[i].second.in_range, rows[i].second.writes, offsets.c_str());
	}
}

// Re-arms opened pages after a jittered delay (a fixed period would always catch the same first
// toucher) and reports what the handler recorded.
void WorkerLoop() {
	std::map<std::pair<uint64_t, bool>, Aggregate> table;
	uint64_t                                       reported = 0;
	uint64_t                                       last_summary = 0;
	unsigned                                       jitter = 12345;
	auto                                           next_summary = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (g_thread_running.load()) {
		jitter = jitter * 1103515245u + 12345u;
		std::this_thread::sleep_for(std::chrono::microseconds(300 + (jitter >> 8) % 2700));
		const auto total = g_total.load(std::memory_order_acquire);
		if (g_active.load()) {
			const auto count = g_page_count.load(std::memory_order_acquire);
			for (size_t i = 0; i < count; i++) {
				if (g_open[i].exchange(0) != 0) {
					mprotect(reinterpret_cast<void*>(g_pages[i].load()), g_page_size, PROT_NONE);
				}
			}
		}
		const auto first = total > kRing ? total - kRing : 0;
		for (uint64_t n = std::max(reported, first); n < total; n++) {
			const auto& slot = g_ring[n % kRing];
			if (slot.seq.load(std::memory_order_acquire) != n + 1) {
				continue;
			}
			Event copy;
			copy.addr = slot.addr; copy.rip = slot.rip; copy.tid = slot.tid;
			copy.is_write = slot.is_write; copy.guest = slot.guest; copy.in_range = slot.in_range; copy.offset = slot.offset;
			std::memcpy(copy.regs, slot.regs, sizeof(copy.regs));
			std::memcpy(copy.stack, slot.stack, sizeof(copy.stack));
			std::memcpy(copy.frames, slot.frames, sizeof(copy.frames));
			auto& aggregate = table[{copy.rip, copy.guest}];
			const bool new_offset = copy.in_range && aggregate.offsets.insert(copy.offset).second;
			if (aggregate.count == 0 || (new_offset && aggregate.offsets.size() <= 24)) {
				Report(copy, n);
			}
			aggregate.count++;
			aggregate.in_range += copy.in_range ? 1 : 0;
			aggregate.writes += copy.is_write ? 1 : 0;
		}
		reported = total;
		if (total >= g_cap.load() && g_active.load()) {
			Disarm();
			GuestPoke::Log("[watch] hit cap reached, disarmed");
			PrintSummary(table, total);
		}
		if (std::chrono::steady_clock::now() >= next_summary) {
			next_summary += std::chrono::seconds(10);
			if (total != last_summary) {
				PrintSummary(table, total);
				last_summary = total;
			}
		}
	}
}

void StartWorker() {
	if (g_thread_running.exchange(true)) {
		return;
	}
	std::thread(WorkerLoop).detach();
}

bool PageIsPlainReadWrite(uint64_t page) {
	std::FILE* maps = std::fopen("/proc/self/maps", "r");
	if (maps == nullptr) {
		return false;
	}
	char line[512];
	bool ok = false;
	while (std::fgets(line, sizeof(line), maps) != nullptr) {
		unsigned long long lo = 0, hi = 0;
		char               perms[8] = {};
		if (std::sscanf(line, "%llx-%llx %7s", &lo, &hi, perms) == 3 && page >= lo && page < hi) {
			ok = std::strncmp(perms, "rw", 2) == 0;
			break;
		}
	}
	std::fclose(maps);
	return ok;
}

bool Arm(uint64_t address, uint64_t length, std::string* error) {
	if (length == 0 || address < GuestPoke::kMinAddress) {
		*error = "bad range";
		return false;
	}
	g_page_size = static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
	if (!g_active.load()) { // a fresh session: forget the pages and ranges of the previous one
		g_page_count.store(0);
		g_range_count.store(0);
		g_total.store(0);
	}
	const uint64_t host = Kernel::AddressFold::Fold(address);
	const auto     rc   = g_range_count.load();
	if (rc >= kMaxRanges) {
		*error = "too many ranges";
		return false;
	}
	g_ranges[rc] = {host, host + length};
	g_range_count.store(rc + 1, std::memory_order_release);
	for (uint64_t page = host & ~(g_page_size - 1); page < host + length; page += g_page_size) {
		if (FindPage(page) >= 0) {
			continue;
		}
		const auto count = g_page_count.load();
		if (count >= kMaxPages || !PageIsPlainReadWrite(page)) {
			*error = "page " + std::to_string(page) + " not armable (full or not rw)";
			return false;
		}
		g_pages[count].store(page);
		g_open[count].store(0);
		g_page_count.store(count + 1, std::memory_order_release);
		g_active.store(true, std::memory_order_release);
		if (mprotect(reinterpret_cast<void*>(page), g_page_size, PROT_NONE) != 0) {
			*error = "mprotect failed";
			return false;
		}
	}
	return true;
}

std::vector<std::string> Words(std::string_view text) {
	std::vector<std::string> words;
	size_t                   at = 0;
	while (at < text.size()) {
		while (at < text.size() && (text[at] == ' ' || text[at] == '\t')) {
			at++;
		}
		const auto begin = at;
		while (at < text.size() && text[at] != ' ' && text[at] != '\t') {
			at++;
		}
		if (at > begin) {
			words.emplace_back(text.substr(begin, at - begin));
		}
	}
	return words;
}

bool Hex(const std::string& text, uint64_t* value) {
	char* end = nullptr;
	*value    = std::strtoull(text.c_str(), &end, 16);
	return !text.empty() && *end == '\0';
}

void InstallHook() {
	if (!g_hook_installed.exchange(true)) {
		Cpu::GuestCpu::RegisterWatchFaultHook(HandleFault);
	}
}

void CommandWatch(const std::vector<std::string>& words) {
	uint64_t address = 0, length = 0;
	if (words.size() < 2 || !Hex(words[0], &address) || !Hex(words[1], &length)) {
		GuestPoke::Log("watch: usage watch=<hexaddr> <hexlen> [max=hex]");
		return;
	}
	for (size_t i = 2; i < words.size(); i++) {
		uint64_t cap = 0;
		if (words[i].rfind("max=", 0) == 0 && Hex(words[i].substr(4), &cap)) {
			g_cap.store(cap);
		}
	}
	InstallHook();
	std::string error;
	if (!Arm(address, length, &error)) {
		GuestPoke::Log("watch: %s", error.c_str());
		return;
	}
	StartWorker();
	GuestPoke::Log("watch: armed 0x%" PRIx64 "+0x%" PRIx64 " (%zu page(s) total)", address, length, g_page_count.load());
}

void ScanAndArm(const PatternScan::Pattern& pattern, int64_t offset, uint64_t length, uint64_t lo, uint64_t hi,
                uint64_t max_hits, uint64_t generation, uint64_t* armed_total) {
	const auto hits = GuestPoke::Scan(pattern, lo, hi, 1, static_cast<size_t>(max_hits));
	for (const auto hit: hits) {
		const auto target = static_cast<uint64_t>(static_cast<int64_t>(hit) + offset);
		bool       known  = false;
		for (size_t i = 0; i < g_range_count.load(); i++) {
			known = known || g_ranges[i].lo == Kernel::AddressFold::Fold(target);
		}
		if (known || generation != g_scan_generation.load()) {
			continue;
		}
		std::string error;
		if (Arm(target, length, &error)) {
			(*armed_total)++;
			GuestPoke::Log("watchsig: armed 0x%" PRIx64, target);
		} else {
			GuestPoke::Log("watchsig: 0x%" PRIx64 ": %s", target, error.c_str());
		}
	}
}

void CommandWatchSig(const std::vector<std::string>& words) {
	PatternScan::Pattern pattern;
	std::string          reason;
	int64_t              offset = 0;
	uint64_t             length = 0x40, lo = GuestPoke::kDefaultScanLo, hi = GuestPoke::kDefaultScanHi;
	uint64_t             hits = 8, every = 0;
	bool                 ok = !words.empty() && PatternScan::ParsePattern(words[0], true, &pattern, &reason);
	for (size_t i = 1; ok && i < words.size(); i++) {
		const auto  eq    = words[i].find('=');
		const auto  key   = words[i].substr(0, eq);
		const auto  value = eq == std::string::npos ? std::string() : words[i].substr(eq + 1);
		uint64_t    number = 0;
		const bool  neg    = !value.empty() && value[0] == '-';
		if (key == "off" && Hex(neg ? value.substr(1) : value, &number)) {
			offset = neg ? -static_cast<int64_t>(number) : static_cast<int64_t>(number);
		} else if (key == "len" && Hex(value, &length)) {
		} else if (key == "lo" && Hex(value, &lo)) {
		} else if (key == "hi" && Hex(value, &hi)) {
		} else if (key == "hits" && Hex(value, &hits)) {
		} else if (key == "every" && Hex(value, &every)) {
		} else if (key == "max" && Hex(value, &number)) {
			g_cap.store(number);
		} else {
			ok = false;
		}
	}
	if (!ok) {
		GuestPoke::Log("watchsig: usage watchsig=<hexpattern> off=<hex> len=<hex> [lo= hi= hits= max= every=<sec>]");
		return;
	}
	InstallHook();
	StartWorker();
	const auto generation = ++g_scan_generation;
	uint64_t   armed      = 0;
	do {
		ScanAndArm(pattern, offset, length, lo, hi, hits, generation, &armed);
		if (every != 0) {
			std::this_thread::sleep_for(std::chrono::seconds(every));
		}
	} while (every != 0 && generation == g_scan_generation.load());
	GuestPoke::Log("watchsig: done, %" PRIu64 " range(s) armed (%zu page(s) total)", armed, g_page_count.load());
}

} // namespace

bool HandleFault(uint64_t fault_address, bool is_write, void* host_signal_context) noexcept {
	if (!g_active.load(std::memory_order_acquire)) {
		return false;
	}
	const uint64_t page  = fault_address & ~(g_page_size - 1);
	const int      index = FindPage(page);
	if (index < 0) {
		return false;
	}
	const auto  n     = g_total.fetch_add(1, std::memory_order_acq_rel);
	auto&       slot  = g_ring[n % kRing];
	Cpu::GuestCpu::GuestRegisters regs {};
	slot.seq.store(0, std::memory_order_release);
	slot.addr     = fault_address;
	slot.is_write = is_write;
	slot.offset   = 0;
	slot.in_range = InRange(fault_address, &slot.offset);
	slot.tid      = static_cast<uint32_t>(syscall(SYS_gettid));
	std::memset(slot.regs, 0, sizeof(slot.regs));
	std::memset(slot.stack, 0, sizeof(slot.stack));
	std::memset(slot.frames, 0, sizeof(slot.frames));
	slot.guest = Cpu::GuestCpu::CaptureFaultingGuestRegisters(host_signal_context, &regs);
	if (slot.guest) {
		slot.rip = regs.rip;
		FillStack(&slot, regs);
	} else {
		slot.rip = static_cast<const ucontext_t*>(host_signal_context)->uc_mcontext.pc;
	}
	slot.seq.store(n + 1, std::memory_order_release);
	mprotect(reinterpret_cast<void*>(page), g_page_size, kUnprotected);
	g_open[index].store(1, std::memory_order_release);
	return true;
}

bool IsWatchCommand(std::string_view key) {
	return key == "watch" || key == "watchsig" || key == "watchoff" || key == "watchstat";
}

bool RunCommandAsync(std::string_view key, std::string_view value) {
	if (!IsWatchCommand(key)) {
		return false;
	}
	std::thread([key = std::string(key), value = std::string(value)] {
		const auto words = Words(value);
		if (key == "watch") {
			CommandWatch(words);
		} else if (key == "watchsig") {
			CommandWatchSig(words);
		} else if (key == "watchoff") {
			g_scan_generation++;
			Disarm();
			GuestPoke::Log("watch: off (%" PRIu64 " faults)", g_total.load());
		} else {
			GuestPoke::Log("watch: %" PRIu64 " faults, %zu page(s), %zu range(s), active=%d", g_total.load(),
			               g_page_count.load(), g_range_count.load(), g_active.load() ? 1 : 0);
		}
	}).detach();
	return true;
}

} // namespace Loader::GuestWatch

#else // not an ARM64 Android build: no FEX fault hook to attach to

#include <thread>

namespace Loader::GuestWatch {

bool HandleFault(uint64_t, bool, void*) noexcept {
	return false;
}
bool IsWatchCommand(std::string_view key) {
	return key == "watch" || key == "watchsig" || key == "watchoff" || key == "watchstat";
}
bool RunCommandAsync(std::string_view key, std::string_view) {
	return IsWatchCommand(key);
}

} // namespace Loader::GuestWatch

#endif
