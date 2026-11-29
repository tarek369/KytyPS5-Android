#ifndef KYTY_LOADER_GUEST_POKE_H_
#define KYTY_LOADER_GUEST_POKE_H_

// Runtime access to guest memory for game patches and experiments: validated, never faulting
// reads and writes (through the guest backing page table, so an unmapped or bad pointer is a
// failed call, not a crash), a heap byte-pattern scan, a pointer-chain resolver, and the text
// commands of the live knobs (peek / poke / scan / ptrscan, liveKnobs.h).
//
// Load-time patches (patternScan.h) can only reach the game's code and static data. Settings the
// game builds on the heap are reached here: a runtime patch finds its target once the game has
// built it (by a heap signature or a pointer chain), writes, and re-applies when the game
// overwrites the value. Dependency-free (memory access is injected) so it is unit tested on the
// host (tests/GamePatchTests.cpp).

#include "loader/patternScan.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Loader::GuestPoke {

struct MemoryAccess {
	bool (*read)(uint64_t vaddr, void* data, uint64_t size)        = nullptr;
	bool (*write)(uint64_t vaddr, const void* data, uint64_t size) = nullptr;
};

// The emulator installs the kernel's backing-store access (guestPokeKernel.cpp); tests install a
// buffer. Nothing works before one is set.
void SetMemoryAccess(const MemoryAccess& access);
void InstallKernelAccess();
// Lines go to stderr as "[poke] ..."; the emulator also routes them to its log.
void SetLogSink(void (*sink)(const char* line));
void Log(const char* format, ...) __attribute__((format(printf, 1, 2)));

// Memory the loader owns outside the guest backing store (the game module's readable segments):
// readable directly, never writable here (load-time patches own the code and static data).
void SetDirectReadRanges(std::vector<std::pair<uint64_t, uint64_t>> ranges); // (address, size)

constexpr uint64_t kMinAddress     = 0x10000;
constexpr uint64_t kMaxAddress     = 0xFC00000000ull; // end of the PS5 user address space
constexpr uint64_t kDefaultScanLo  = 0x200000000ull;
constexpr uint64_t kDefaultScanHi  = 0x400000000ull;
constexpr size_t   kMaxPeekBytes   = 4096;
constexpr size_t   kMaxPatchBytes  = 256;

[[nodiscard]] bool ValidRange(uint64_t vaddr, uint64_t size);
bool               Read(uint64_t vaddr, void* data, uint64_t size);
bool               Write(uint64_t vaddr, const void* data, uint64_t size);

enum class PokeResult { Written, AlreadySet, Unmapped, BadRange, Mismatch };
const char* PokeResultName(PokeResult result);

// Writes the real bytes of [patch] at [vaddr]; "??" positions keep the guest's byte. When [expect]
// is non-empty its real bytes must match the guest's at [vaddr] first (else Mismatch, nothing is
// written). AlreadySet when the bytes are already there.
PokeResult Poke(uint64_t vaddr, const PatternScan::Pattern& patch,
                const PatternScan::Pattern* expect = nullptr);

// Every address in [lo, hi) (aligned to [align]) where [pattern] matches, at most [max_hits].
// [bytes_scanned] gets the number of readable bytes looked at.
std::vector<uint64_t> Scan(const PatternScan::Pattern& pattern, uint64_t lo, uint64_t hi,
                           size_t align, size_t max_hits, uint64_t* bytes_scanned = nullptr);

// Every 8-byte aligned address in [lo, hi) that holds a value in [value_lo, value_hi].
std::vector<uint64_t> PointerScan(uint64_t value_lo, uint64_t value_hi, uint64_t lo, uint64_t hi,
                                  size_t max_hits);

// A pointer chain: start at `base` (an absolute address, or the module base plus a displacement),
// then apply `steps` in order: Deref loads the 8-byte pointer at the current address and makes it
// the current address; Add adds a signed displacement.
struct ChainStep {
	bool    deref = false;
	int64_t add   = 0;
};
struct Chain {
	bool                   module_relative = false;
	uint64_t               base            = 0;
	std::vector<ChainStep> steps;
};
// Base text: "0x1234" (absolute) or "module+0x1234". Step text: "*" (deref), "+0x40", "-8".
bool ParseChain(std::string_view base, const std::vector<std::string>& steps, Chain* chain,
                std::string* error);
// False when any pointer on the way is unreadable or lies outside the guest address space.
bool ResolveChain(const Chain& chain, uint64_t module_base, uint64_t* address);

// One runtime patch (the "runtime" entry of a mod, gamePatchPlan.h).
struct RuntimePatch {
	enum class Mode { Scan, Chain };

	std::string          name;
	Mode                 mode = Mode::Scan;
	PatternScan::Pattern pattern; // scan: the heap signature
	uint64_t             lo = kDefaultScanLo;
	uint64_t             hi = kDefaultScanHi;
	size_t               align = 1;
	size_t               max_hits = 4096;
	Chain                chain;   // chain: where the target is
	int64_t              offset = 0; // from the scan match or the chain result to the patched bytes
	PatternScan::Pattern patch;
	PatternScan::Pattern expect;  // optional: required bytes at the patched location before a write
	uint32_t             verify_ms = 500;   // re-check cached targets / retry the chain
	uint32_t             rescan_ms = 15000; // scan again for new copies; 0 = stop after the first hit set
	uint32_t             max_writes = 100000; // total writes (re-applications included)
};

class RuntimePatcher {
public:
	RuntimePatcher() = default;
	~RuntimePatcher() { Stop(); }
	RuntimePatcher(const RuntimePatcher&)            = delete;
	RuntimePatcher& operator=(const RuntimePatcher&) = delete;

	// Starts the poller thread (tests pass false and call Step()). [module_base] resolves
	// "module+" chain bases.
	void Start(std::vector<RuntimePatch> patches, uint64_t module_base, bool spawn_thread = true);
	void Stop();
	[[nodiscard]] bool Running() const { return m_running.load(); }

	// One pass over all patches at time [now_ms] (what the thread runs every tick); public for tests.
	void Step(uint64_t now_ms);
	[[nodiscard]] uint64_t TotalWrites() const { return m_total_writes; }

private:
	struct State;
	void Run();
	void StepPatch(const RuntimePatch& patch, State& state, uint64_t now_ms);

	std::vector<RuntimePatch>  m_patches;
	std::vector<State*>        m_states;
	uint64_t                   m_module_base = 0;
	std::atomic<bool>          m_running {false};
	std::atomic<bool>          m_stop {false};
	void*                      m_thread = nullptr; // std::thread, kept out of the header
	uint64_t                   m_total_writes = 0;
};

// Runs one live-knob command (key "peek" | "poke" | "scan" | "ptrscan", value = its arguments) on
// a worker thread and logs the result. Returns false for an unknown key. See liveKnobs.h.
bool RunCommandAsync(std::string_view key, std::string_view value);
// The same, on the calling thread; the result lines go to [out] (and the log).
bool RunCommand(std::string_view key, std::string_view value, std::vector<std::string>* out);

} // namespace Loader::GuestPoke

#endif // KYTY_LOADER_GUEST_POKE_H_
