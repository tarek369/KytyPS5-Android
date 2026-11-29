// Guest memory poke / scan / pointer chain / runtime patcher / mods JSON "runtime" entries,
// against a fake guest address space (a buffer with an unmapped hole).

#include "loader/gamePatchPlan.h"
#include "loader/guestPoke.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

namespace GP  = Loader::GuestPoke;
namespace GPP = Loader::GamePatch;
namespace PS  = Loader::PatternScan;

constexpr uint64_t kBase = 0x300000000ull;
constexpr uint64_t kSize = 0x400000;       // 4 MiB window
constexpr uint64_t kHoleLo = kBase + 0x100000; // unmapped [1 MiB, 1 MiB + 64 KiB)
constexpr uint64_t kHoleHi = kHoleLo + 0x10000;

std::vector<uint8_t> g_memory(kSize);
int                  g_failures = 0;

void Check(bool value, const char* message) {
	if (!value) {
		std::fprintf(stderr, "GuestPokeTests: failed: %s\n", message);
		g_failures++;
	}
}

bool Mapped(uint64_t vaddr, uint64_t size) {
	return vaddr >= kBase && vaddr + size <= kBase + kSize &&
	       (vaddr + size <= kHoleLo || vaddr >= kHoleHi);
}

bool FakeRead(uint64_t vaddr, void* data, uint64_t size) {
	if (!Mapped(vaddr, size)) {
		return false;
	}
	std::memcpy(data, g_memory.data() + (vaddr - kBase), size);
	return true;
}

bool FakeWrite(uint64_t vaddr, const void* data, uint64_t size) {
	if (!Mapped(vaddr, size)) {
		return false;
	}
	std::memcpy(g_memory.data() + (vaddr - kBase), data, size);
	return true;
}

PS::Pattern Parse(const char* text) {
	PS::Pattern pattern;
	std::string error;
	Check(PS::ParsePattern(text, true, &pattern, &error), text);
	return pattern;
}

void Put32(uint64_t vaddr, uint32_t value) {
	std::memcpy(g_memory.data() + (vaddr - kBase), &value, sizeof(value));
}

void Put64(uint64_t vaddr, uint64_t value) {
	std::memcpy(g_memory.data() + (vaddr - kBase), &value, sizeof(value));
}

uint8_t Get8(uint64_t vaddr) {
	return g_memory[vaddr - kBase];
}

void Reset() {
	std::fill(g_memory.begin(), g_memory.end(), uint8_t {0});
}

void TestPokeAndRanges() {
	Reset();
	Check(!GP::ValidRange(0, 4) && !GP::ValidRange(GP::kMaxAddress, 1) &&
	          !GP::ValidRange(UINT64_MAX - 2, 8) && GP::ValidRange(kBase, 8),
	      "address validation");
	uint8_t byte = 0;
	Check(!GP::Read(kHoleLo, &byte, 1), "unmapped read fails, no crash");
	Check(GP::Poke(kHoleLo, Parse("01")) == GP::PokeResult::Unmapped, "poke on a hole");
	Check(GP::Poke(0x10, Parse("01")) == GP::PokeResult::BadRange, "poke on a bad address");

	GP::Poke(kBase + 0x100, Parse("11223344"));
	Check(Get8(kBase + 0x100) == 0x11 && Get8(kBase + 0x103) == 0x44, "poke writes");
	Check(GP::Poke(kBase + 0x100, Parse("11223344")) == GP::PokeResult::AlreadySet, "already set");
	Check(GP::Poke(kBase + 0x100, Parse("99??")) == GP::PokeResult::Written &&
	          Get8(kBase + 0x100) == 0x99 && Get8(kBase + 0x101) == 0x22,
	      "?? keeps the byte");
	const auto expect = Parse("AA");
	Check(GP::Poke(kBase + 0x100, Parse("55"), &expect) == GP::PokeResult::Mismatch &&
	          Get8(kBase + 0x100) == 0x99,
	      "expect mismatch leaves memory alone");
}

void TestScan() {
	Reset();
	const auto pattern = Parse("0000f041cdcccc3d");
	// Hits: one aligned, one across a 1 MiB chunk boundary, one next to the hole, one inside it.
	Put32(kBase + 0x2000, 0x41f00000);
	Put32(kBase + 0x2004, 0x3dcccccd);
	Put32(kBase + 0xFFFFC, 0x41f00000);
	Put32(kBase + 0x100000 - 0, 0); // chunk 2 starts at the hole: unreadable page
	Put32(kBase + 0x200000 - 4, 0x41f00000);
	Put32(kBase + 0x200000, 0x3dcccccd);
	Put32(kHoleLo + 0x20, 0x41f00000); // in the hole: never found
	Put32(kHoleLo + 0x24, 0x3dcccccd);
	const auto before = GP::Scan(pattern, kBase, kBase + kSize, 1, 100);
	Check(before.size() == 2 && before[0] == kBase + 0x2000 && before[1] == kBase + 0x200000 - 4,
	      "scan finds hits across chunk boundaries and skips the hole");
	uint64_t bytes = 0;
	GP::Scan(pattern, kBase, kBase + kSize, 1, 100, &bytes);
	Check(bytes == kSize - 0x10000, "scanned bytes exclude the hole");
	Check(GP::Scan(pattern, kBase, kBase + kSize, 8, 100).size() == 1, "alignment filter");
	Check(GP::Scan(pattern, kBase, kBase + kSize, 1, 1).size() == 1, "max hits");
	Check(GP::Scan(pattern, 0, 0x1000, 1, 10).empty(), "range below the guest space is refused");
	Check(GP::Scan(pattern, kBase, GP::kMaxAddress + 1, 1, 10).empty(), "range above is refused");

	Put64(kBase + 0x3000, kBase + 0x2000);
	const auto pointers = GP::PointerScan(kBase + 0x1f00, kBase + 0x2100, kBase, kBase + kSize, 10);
	Check(pointers.size() == 1 && pointers[0] == kBase + 0x3000, "pointer scan");
}

void TestChain() {
	Reset();
	Put64(kBase + 0x1000, kBase + 0x2000);
	Put64(kBase + 0x2040, kBase + 0x3000);
	GP::Chain chain;
	std::string error;
	Check(GP::ParseChain("module+0x1000", {"*", "+0x40", "*", "+0x8"}, &chain, &error), "parse chain");
	uint64_t address = 0;
	Check(GP::ResolveChain(chain, kBase, &address) && address == kBase + 0x3008, "chain resolves");
	Check(!GP::ResolveChain(chain, 0, &address), "module base unknown");
	Put64(kBase + 0x2040, 0);
	Check(!GP::ResolveChain(chain, kBase, &address), "null pointer on the way");
	Put64(kBase + 0x2040, kHoleLo);
	GP::Chain deeper;
	Check(GP::ParseChain("module+0x1000", {"*", "+0x40", "*", "*"}, &deeper, &error), "parse deeper");
	Check(!GP::ResolveChain(deeper, kBase, &address), "deref of a pointer into a hole fails, no crash");
	Check(GP::ResolveChain(chain, kBase, &address) && GP::Poke(address, Parse("01")) == GP::PokeResult::Unmapped,
	      "a chain ending in a hole resolves but the poke is refused");
	Check(!GP::ParseChain("zz", {}, &chain, &error) && !error.empty(), "bad base");
	Check(!GP::ParseChain("0x10", {"x"}, &chain, &error), "bad step");
	GP::Chain negative;
	Check(GP::ParseChain("0x300000010", {"-0x8"}, &negative, &error) &&
	          GP::ResolveChain(negative, 0, &address) && address == 0x300000008ull,
	      "negative step, absolute base");
}

GP::RuntimePatch ScanPatch() {
	GP::RuntimePatch patch;
	patch.name      = "cap";
	patch.pattern   = Parse("0000f041cdcccc3d");
	patch.lo        = kBase;
	patch.hi        = kBase + kSize;
	patch.align     = 4;
	patch.offset    = -16; // the setting sits 16 bytes before the signature
	patch.patch     = Parse("01");
	patch.verify_ms = 100;
	patch.rescan_ms = 1000;
	return patch;
}

void TestRuntimePatcher() {
	Reset();
	GP::RuntimePatcher patcher;
	patcher.Start({ScanPatch()}, 0, false);
	patcher.Step(0);
	Check(patcher.TotalWrites() == 0, "no signature yet, nothing written");

	// The game builds two copies: the setting is 16 bytes before the signature.
	for (const uint64_t at: {kBase + 0x2000, kBase + 0x3000}) {
		Put32(at, 0x41f00000);
		Put32(at + 4, 0x3dcccccd);
		g_memory[at - 16 - kBase] = 0x03;
	}
	patcher.Step(500);
	Check(patcher.TotalWrites() == 2 && Get8(kBase + 0x1ff0) == 1 && Get8(kBase + 0x2ff0) == 1,
	      "both copies written once the game has built them");
	patcher.Step(700);
	Check(patcher.TotalWrites() == 2, "nothing to do while the values hold");

	g_memory[kBase + 0x1ff0 - kBase] = 0x03; // the game overwrites it
	patcher.Step(900);
	Check(patcher.TotalWrites() == 3 && Get8(kBase + 0x1ff0) == 1, "re-applied after an overwrite");

	Put32(kBase + 0x3000, 0); // the second copy is freed and reused
	g_memory[kBase + 0x2ff0 - kBase] = 0x03;
	patcher.Step(1100);
	Check(patcher.TotalWrites() == 3 && Get8(kBase + 0x2ff0) == 0x03,
	      "a copy whose signature is gone is dropped, not written");
	patcher.Stop();

	// Chain mode waits for the pointer, then writes, with an expect guard.
	Reset();
	GP::RuntimePatch chain;
	chain.name = "chain";
	chain.mode = GP::RuntimePatch::Mode::Chain;
	std::string error;
	Check(GP::ParseChain("0x300001000", {"*", "+0x10"}, &chain.chain, &error), "chain parse");
	chain.patch  = Parse("07");
	chain.expect = Parse("03");
	GP::RuntimePatcher chained;
	chained.Start({chain}, 0, false);
	chained.Step(0);
	Check(chained.TotalWrites() == 0, "chain not resolvable yet");
	Put64(kBase + 0x1000, kBase + 0x2000);
	g_memory[kBase + 0x2010 - kBase] = 0x09; // not what the patch expects
	chained.Step(600);
	Check(chained.TotalWrites() == 0 && Get8(kBase + 0x2010) == 0x09, "expect guard blocks the write");
	g_memory[kBase + 0x2010 - kBase] = 0x03;
	chained.Step(1200);
	Check(chained.TotalWrites() == 1 && Get8(kBase + 0x2010) == 0x07, "chain write once it resolves");
}

void TestPlanParse() {
	GPP::Plan   plan;
	std::string error;
	const char* json = R"({"id":"PPSA00000","process":"eboot.bin","mods":[{"name":"m","memory":[
	  {"runtime":"scan","pattern":"0000f041cdcccc3d","patch":"01","offset":"-0x10","align":4,
	   "range":["0x300000000","0x340000000"],"max_hits":100,"rescan_ms":0},
	  {"runtime":"chain","base":"module+0x1000","steps":["*","+0x40"],"patch":"0300","expect":"0200"}]}]})";
	Check(GPP::ParsePlan(json, &plan, &error), "runtime entries parse");
	Check(plan.runtime_patches.size() == 2 && plan.pattern_mods.empty() && plan.writes.empty(),
	      "runtime entries are separate from pattern entries");
	if (plan.runtime_patches.size() == 2) {
		const auto& scan = plan.runtime_patches[0];
		Check(scan.offset == -16 && scan.align == 4 && scan.lo == 0x300000000ull &&
		          scan.hi == 0x340000000ull && scan.max_hits == 100 && scan.rescan_ms == 0,
		      "scan fields");
		const auto& chain = plan.runtime_patches[1];
		Check(chain.mode == GP::RuntimePatch::Mode::Chain && chain.chain.module_relative &&
		          chain.chain.steps.size() == 2 && chain.expect.Size() == 2,
		      "chain fields");
	}
	GPP::Plan bad;
	Check(!GPP::ParsePlan(R"({"id":"a","process":"b","mods":[{"name":"m","memory":[
	  {"runtime":"scan","pattern":"01","patch":"02","range":["0x10","0x20"]}]}]})", &bad, &error),
	      "range below the guest space is refused");
	Check(!GPP::ParsePlan(R"({"id":"a","process":"b","mods":[{"name":"m","memory":[
	  {"runtime":"warp","patch":"02"}]}]})", &bad, &error),
	      "unknown runtime type is refused");
	Check(!GPP::ParsePlan(R"({"id":"a","process":"b","mods":[{"name":"m","memory":[
	  {"runtime":"chain","base":"module+0x1","steps":["?"],"patch":"02"}]}]})", &bad, &error),
	      "bad chain step is refused");
}

void TestCommands() {
	Reset();
	Put32(kBase + 0x2000, 0x41f00000);
	Put32(kBase + 0x2004, 0x3dcccccd);
	std::vector<std::string> out;
	Check(GP::RunCommand("peek", "300002000 8", &out) && out.size() == 1, "peek");
	out.clear();
	Check(GP::RunCommand("scan", "0000f041cdcccc3d lo=300000000 hi=300400000 w=-8:07 w=10:0102", &out) &&
	          out.size() == 2 && Get8(kBase + 0x2000 - 8) == 0x07 && Get8(kBase + 0x2010) == 0x01,
	      "scan with writes at +-offsets");
	out.clear();
	Check(GP::RunCommand("poke", "300002000 55", &out) && Get8(kBase + 0x2000) == 0x55, "poke command");
	Check(GP::RunCommand("poke", "30010ffff 55", &out), "poke into the hole reports, no crash");
	Check(!GP::RunCommand("bogus", "", &out), "unknown command");
	out.clear();
	GP::RunCommand("scan", "zz", &out);
	Check(out.size() == 1 && out[0].find("usage") != std::string::npos, "bad scan arguments");
}

} // namespace

int main() {
	GP::SetMemoryAccess({FakeRead, FakeWrite});
	TestPokeAndRanges();
	TestScan();
	TestChain();
	TestRuntimePatcher();
	TestPlanParse();
	TestCommands();
	if (g_failures != 0) {
		std::fprintf(stderr, "GuestPokeTests: %d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("GuestPokeTests: ok\n");
	return 0;
}
