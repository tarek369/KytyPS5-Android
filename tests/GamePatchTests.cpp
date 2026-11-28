// game_patch_tests: the byte-pattern matcher (patternScan.h), the mods JSON schema
// (gamePatchPlan.h), the Astro Bot code-cave patches (astroPatches.h) on synthetic images, the
// shipped Astro presets, and the real-time game speed controller (gameStep.h).
#include "graphics/presentation/gameStep.h"
#include "loader/astroPatches.h"
#include "loader/gamePatchPlan.h"
#include "loader/patternScan.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace {

namespace PS = Loader::PatternScan;
namespace GP = Loader::GamePatch;
namespace AP = Loader::AstroPatches;
namespace GS = Libs::VideoOut::GameStep;

int g_failures = 0;

void Check(bool value, const char* message) {
	if (!value) {
		std::fprintf(stderr, "GamePatchTests: failed: %s\n", message);
		g_failures++;
	}
}

PS::Pattern Parse(const char* text, bool anchor = true) {
	PS::Pattern pattern;
	std::string error;
	Check(PS::ParsePattern(text, anchor, &pattern, &error), text);
	return pattern;
}

bool Rejects(const char* text) {
	PS::Pattern pattern;
	std::string error;
	return !PS::ParsePattern(text, true, &pattern, &error) && !error.empty();
}

PS::Region MakeRegion(std::vector<uint8_t>& storage, uint64_t va) {
	return PS::Region {storage.data(), storage.size(), va};
}

void TestParse() {
	const auto pattern = Parse("4584 F6??0f");
	Check(pattern.Size() == 5, "spaces are ignored, 5 bytes");
	Check(pattern.mask[0] == 1 && pattern.mask[3] == 0 && pattern.bytes[0] == 0x45 &&
	          pattern.bytes[4] == 0x0F,
	      "wildcard mask, lower case hex");
	Check(Rejects(""), "empty");
	Check(Rejects("4"), "odd length");
	Check(Rejects("4G"), "not hex");
	Check(Rejects("????"), "only wildcards need an anchor");
	Check(Rejects("?4"), "half wildcard");
	PS::Pattern lenient;
	std::string error;
	Check(PS::ParsePattern("????", false, &lenient, &error), "wildcards allowed in a patch");
}

void TestScan() {
	std::vector<uint8_t> a = {0, 1, 2, 3, 2, 3, 2, 9, 9};
	std::vector<uint8_t> b = {7, 2, 3, 7};
	const std::vector<PS::Region> regions = {MakeRegion(a, 0x1000), MakeRegion(b, 0x9000)};

	const auto unique = PS::Scan(regions, Parse("0102"));
	Check(unique.count == 1 && unique.first.region == 0 && unique.first.offset == 1, "unique match");
	Check(unique.first.Va(regions) == 0x1001, "match VA");

	const auto many = PS::Scan(regions, Parse("0203"));
	Check(many.count == 3, "matches in every region, overlapping counted");
	Check(many.first.offset == 2 && many.second.offset == 4, "first two reported");
	Check(PS::Scan(regions, Parse("0203"), 2).count == 2, "limit stops counting");

	Check(PS::Scan(regions, Parse("0203??09")).count == 1, "wildcard in the middle");
	Check(PS::Scan(regions, Parse("??0203")).count == 3, "wildcard first");
	Check(PS::Scan(regions, Parse("0304")).count == 0, "no match");
	// Never reads past the end of a region, nor spans two regions.
	Check(PS::Scan(regions, Parse("0907")).count == 0, "no match across regions");
	Check(PS::Scan(regions, Parse("0909")).count == 1, "match touching the end");
	Check(PS::Scan(regions, Parse("090909")).count == 0, "pattern longer than the tail");

	const auto all = PS::ScanAll(regions, Parse("0203"));
	Check(all.size() == 3, "ScanAll");
	std::vector<uint8_t> overlapping(8, 5);
	Check(PS::ScanAll({MakeRegion(overlapping, 0)}, Parse("05050505")).size() == 2,
	      "ScanAll is non-overlapping");
}

void TestWritePatch() {
	std::vector<uint8_t> data = {0xAA, 0xBB, 0xCC, 0xDD};
	PS::Pattern          patch;
	std::string          error;
	Check(PS::ParsePattern("11??33", true, &patch, &error), "patch parse");
	PS::WritePatch(data.data() + 1, patch);
	Check(data[0] == 0xAA && data[1] == 0x11 && data[2] == 0xCC && data[3] == 0x33,
	      "?? keeps the game's byte");
}

void TestFrameRateBlock() {
	std::vector<uint8_t> image(0x200, 0);
	const double         rate = 60.0;
	const float          step = 1.0f / 60.0f;
	const uint64_t       us   = 16666;
	const auto           put  = [&](size_t at, uint64_t micros) {
        std::memcpy(&image[at], &rate, 8);
        std::memcpy(&image[at + 8], &step, 4);
        std::memcpy(&image[at + 16], &micros, 8);
	};
	put(0x40, us);
	PS::FrameRateBlock block = PS::FindFrameRateBlock({MakeRegion(image, 0x8000)});
	Check(block.count == 1 && block.va == 0x8040, "one block");

	put(0x100, 12345); // right values, wrong microseconds: not a block
	block = PS::FindFrameRateBlock({MakeRegion(image, 0x8000)});
	Check(block.count == 1, "decoy with other microseconds ignored");

	put(0x140, 16667);
	block = PS::FindFrameRateBlock({MakeRegion(image, 0x8000)});
	Check(block.count == 2, "two blocks are ambiguous");

	std::vector<uint8_t> empty(0x40, 0);
	Check(PS::FindFrameRateBlock({MakeRegion(empty, 0)}).count == 0, "none");
}

// ---- mods JSON ----------------------------------------------------------------------------

bool Load(const char* json, GP::Plan* plan, std::string* error) {
	return GP::ParsePlan(json, plan, error);
}

void TestPlan() {
	GP::Plan    plan;
	std::string error;
	const char* legacy = R"({"id":"PPSA1","version":"01.019.000","process":"eboot.bin","mods":[
	  {"name":"old","enabled":true,"memory":[{"offset":"0x10","off":"0102","on":"0304"}]},
	  {"name":"skipped","enabled":false,"memory":[{"offset":"0x20","off":"01","on":"02"}]}]})";
	Check(Load(legacy, &plan, &error), "legacy file parses");
	Check(plan.writes.size() == 1 && plan.writes[0].source_address == 0x10 &&
	          plan.writes[0].on.size() == 2,
	      "legacy write");
	Check(plan.mod_names.size() == 1 && plan.pattern_mods.empty(), "disabled mod skipped");
	Check(plan.version == "01.019.000", "version kept");

	GP::Plan mixed;
	const char* json = R"({"id":"PPSA1","process":"eboot.bin","mods":[
	  {"name":"p","memory":[
	    {"pattern":"4584F60F84??000000","patch":"E9??","offset":"3","occurrences":"all"},
	    {"pattern":"AABB","patch":"CC","offset":1},
	    {"builtin":"astro_cloth_clamp"}]},
	  {"name":"legacy too","memory":[{"offset":"0x5","off":"00","on":"01"}]}]})";
	Check(Load(json, &mixed, &error), "pattern file parses");
	Check(mixed.version.empty(), "version is optional");
	Check(mixed.pattern_mods.size() == 1 && mixed.pattern_mods[0].entries.size() == 2 &&
	          mixed.pattern_mods[0].builtins.size() == 1,
	      "pattern mod");
	Check(mixed.pattern_mods[0].entries[0].all && mixed.pattern_mods[0].entries[0].offset == 3,
	      "occurrences all, string offset");
	Check(!mixed.pattern_mods[0].entries[1].all && mixed.pattern_mods[0].entries[1].offset == 1,
	      "unique by default, numeric offset");
	Check(mixed.writes.size() == 1, "legacy and pattern entries coexist");

	const char* bad[] = {
	    "",
	    "[]",
	    R"({"id":"a","process":"p"})",
	    R"({"id":"a","process":"p","mods":[{"memory":[]}]})",
	    R"({"id":"a","process":"p","mods":[{"name":"n","memory":[{"pattern":"AA"}]}]})",
	    R"({"id":"a","process":"p","mods":[{"name":"n","memory":[{"pattern":"AA","patch":"BBCC"}]}]})",
	    R"({"id":"a","process":"p","mods":[{"name":"n","memory":[{"pattern":"AABB","patch":"CC","offset":2}]}]})",
	    R"({"id":"a","process":"p","mods":[{"name":"n","memory":[{"pattern":"AA","patch":"CC","occurrences":"first"}]}]})",
	    R"({"id":"a","process":"p","mods":[{"name":"n","memory":[{"pattern":"??","patch":"CC"}]}]})",
	    R"({"id":"a","process":"p","mods":[{"name":"n","memory":[{"pattern":"AA","patch":"??"}]}]})",
	    R"({"id":"a","process":"p","mods":[{"name":"n","memory":[{"offset":"0x1","off":"zz","on":"01"}]}]})",
	    R"({"id":"a","process":"p","mods":[{"name":"n","memory":[{"offset":"0x1","off":"0102","on":"01"}]}]})",
	    R"({"id":"a","process":"p","mods":[{"name":"n","memory":"x"}]})",
	};
	for (const char* text: bad) {
		GP::Plan rejected;
		std::string reason;
		Check(!Load(text, &rejected, &reason) && !reason.empty(), text);
	}
}

// ---- Astro code-cave patches on synthetic images ------------------------------------------

void PutBytes(std::vector<uint8_t>& image, size_t at, const char* hex) {
	PS::Pattern pattern;
	std::string error;
	Check(PS::ParsePattern(hex, false, &pattern, &error), hex);
	std::memcpy(&image[at], pattern.bytes.data(), pattern.Size());
}

void PutCall(std::vector<uint8_t>& image, size_t call_at, size_t target) {
	image[call_at]  = 0xE8;
	const auto rel = static_cast<int32_t>(static_cast<int64_t>(target) - static_cast<int64_t>(call_at + 5));
	std::memcpy(&image[call_at + 1], &rel, 4);
}

int32_t Rel32At(const std::vector<uint8_t>& image, size_t at) {
	int32_t value = 0;
	std::memcpy(&value, &image[at], 4);
	return value;
}

std::vector<uint8_t> MakeClothImage() {
	std::vector<uint8_t> image(0x1000, 0x90);
	std::string          cc13(26, 'C');
	std::string          cc15(30, 'C');
	PutBytes(image, 0x100, ("FE08C3" + cc13 + "488B05000000" + "00C3").c_str());
	PutBytes(image, 0x200, ("FE08C3" + cc15 + "C5FA1005000000" + "00C3").c_str());
	PutBytes(image, 0x300, "488B8380000000488B8B88000000C5F8298540F8FFFF4839C8742C");
	PutBytes(image, 0x400, "C578294580");
	PutCall(image, 0x405, 0x110);
	PutBytes(image, 0x40A, "C4E1F96EC0");
	PutBytes(image, 0x500, "C5F82945C0");
	PutCall(image, 0x505, 0x110);
	PutBytes(image, 0x50A, "C4E1F96EC0");
	return image;
}

void TestClothClamp() {
	auto image  = MakeClothImage();
	auto result = AP::ApplyClothClamp({MakeRegion(image, 0)});
	Check(result.applied, result.message.c_str());
	Check(image[0x405] == 0xB8 && image[0x406] == 0x1A && image[0x407] == 0x41 &&
	          image[0x408] == 0 && image[0x409] == 0,
	      "get_dt_us call 1 pinned to 16666");
	Check(image[0x505] == 0xB8 && image[0x506] == 0x1A && image[0x507] == 0x41, "call 2 pinned");
	// ApCloth store -> call cave2 (0x203) -> jmp cave1 (0x103) -> vminss; vmovaps; ret
	Check(image[0x30E] == 0xE8 && 0x30E + 5 + Rel32At(image, 0x30F) == 0x203, "step calls cave2");
	Check(image[0x313] == 0x0F && image[0x314] == 0x1F && image[0x315] == 0x00, "step nop padding");
	Check(image[0x20D] == 0xE9 && 0x20D + 5 + Rel32At(image, 0x20E) == 0x103, "cave2 jumps to cave1");
	Check(image[0x103] == 0xC5 && image[0x104] == 0xFA && image[0x105] == 0x5D && image[0x110 - 1] == 0xC3,
	      "cave1 clamps and returns");
	Check(result.written.size() == 5, "written ranges reported");

	// A second run finds no caves any more and leaves the image alone.
	const auto before = image;
	Check(!AP::ApplyClothClamp({MakeRegion(image, 0)}).applied && image == before, "not applied twice");

	// A missing call site skips everything, changing nothing.
	auto broken = MakeClothImage();
	broken[0x40A] = 0x00;
	const auto original = broken;
	result              = AP::ApplyClothClamp({MakeRegion(broken, 0)});
	Check(!result.applied && broken == original && !result.message.empty(), "partial match skipped");

	// An ambiguous anchor (the cave pattern twice) is skipped too.
	auto twice = MakeClothImage();
	PutBytes(twice, 0x700, ("FE08C3" + std::string(26, 'C') + "488B05000000").c_str());
	const auto twice_before = twice;
	Check(!AP::ApplyClothClamp({MakeRegion(twice, 0)}).applied && twice == twice_before,
	      "ambiguous anchor skipped");

	// Sites in different segments are not patched.
	auto first  = MakeClothImage();
	auto second = first;
	Check(!AP::ApplyClothClamp({MakeRegion(first, 0), MakeRegion(second, 0x10000)}).applied,
	      "duplicated image is ambiguous");
}

std::vector<uint8_t> MakeHavokImage() {
	std::vector<uint8_t> image(0x2000, 0x90);
	PutBytes(image, 0x1000, "C5F82EF70F823A010000");
	for (const size_t cave: {size_t {0x800}, size_t {0x900}}) {
		image[cave] = 0xC3;
		for (size_t index = 1; index <= 15; index++) {
			image[cave + index] = 0xCC;
		}
	}
	return image;
}

void TestHavokGuard() {
	auto image  = MakeHavokImage();
	auto result = AP::ApplyHavokContactGuard({MakeRegion(image, 0)});
	Check(result.applied, result.message.c_str());
	const size_t skip = 0x100A;
	const size_t contact = skip + 0x13A;
	Check(image[0x1000] == 0xE9 && 0x1000 + 5 + Rel32At(image, 0x1001) == 0x801, "site jumps to cave A");
	Check(image[0x1005] == 0x0F && image[0x1006] == 0x1F, "site nop");
	Check(image[0x801] == 0xC5 && image[0x805] == 0x0F && image[0x806] == 0x83 &&
	          0x801 + 10 + Rel32At(image, 0x807) == static_cast<int64_t>(skip),
	      "cave A: vucomiss, jae skip");
	Check(image[0x80B] == 0xE9 && 0x80B + 5 + Rel32At(image, 0x80C) == 0x901, "cave A jumps to cave B");
	Check(image[0x901] == 0x4D && image[0x902] == 0x85 && image[0x903] == 0xFF && image[0x904] == 0x0F &&
	          image[0x905] == 0x84 && 0x901 + 9 + Rel32At(image, 0x906) == static_cast<int64_t>(skip),
	      "cave B: test r15,r15; jz skip");
	Check(image[0x90A] == 0xE9 && 0x90A + 5 + Rel32At(image, 0x90B) == static_cast<int64_t>(contact),
	      "cave B jumps to the contact code");

	// Only one cave: skipped, nothing written.
	auto one = MakeHavokImage();
	one[0x900] = 0x90;
	const auto before = one;
	Check(!AP::ApplyHavokContactGuard({MakeRegion(one, 0)}).applied && one == before, "needs two caves");
	// Caves must sit on 16-byte function boundaries (by virtual address).
	auto shifted = MakeHavokImage();
	Check(!AP::ApplyHavokContactGuard({MakeRegion(shifted, 8)}).applied, "alignment follows the VA");
}

void TestBuiltinDispatch() {
	std::vector<uint8_t> image(0x100, 0);
	const auto           result = AP::ApplyBuiltin("nope", {MakeRegion(image, 0)});
	Check(!result.applied && result.message.find("nope") != std::string::npos, "unknown builtin");
}

// ---- shipped presets ------------------------------------------------------------------------

void TestShippedPresets() {
#ifdef KYTY_ASTRO_PRESETS_DIR
	size_t pattern_plans = 0;
	for (const auto& dir: std::filesystem::directory_iterator(KYTY_ASTRO_PRESETS_DIR)) {
		const auto launch = dir.path() / "launch";
		if (!std::filesystem::is_directory(launch)) {
			continue;
		}
		for (const auto& file: std::filesystem::directory_iterator(launch)) {
			GP::Plan    plan;
			std::string error;
			const bool  ok = GP::LoadPlan(file.path(), &plan, &error);
			Check(ok, (file.path().string() + ": " + error).c_str());
			Check(plan.title_id == "PPSA21567" && plan.process == "eboot.bin", "preset ids");
			if (!plan.pattern_mods.empty()) {
				pattern_plans++;
				Check(plan.version == "*", "pattern presets accept any build");
			} else {
				Check(!plan.writes.empty(), "legacy preset has writes");
			}
		}
	}
	Check(pattern_plans >= 4, "stability, fastlight, fixed1080p and astrohybrid presets present");
#endif
}

// ---- shipped GTA VI presets -----------------------------------------------------------------

// Every GTA VI preset (one folder per title ID) must parse, name its own title ID and carry only
// pattern entries with a full 64-byte game context and an in-bounds, same-or-smaller patch.
void TestShippedGta6Presets() {
#ifdef KYTY_PRESETS_ROOT
	const char* const ids[] = {"PPSA01547", "PPSA29660", "PPSA38500"};
	size_t            plans = 0;
	for (const char* id: ids) {
		const auto root = std::filesystem::path(KYTY_PRESETS_ROOT) / id;
		Check(std::filesystem::is_directory(root), "GTA VI preset folder exists");
		if (!std::filesystem::is_directory(root)) {
			continue;
		}
		for (const auto& dir: std::filesystem::directory_iterator(root)) {
			const auto launch = dir.path() / "launch";
			if (!std::filesystem::is_directory(launch)) {
				continue;
			}
			for (const auto& file: std::filesystem::directory_iterator(launch)) {
				GP::Plan    plan;
				std::string error;
				const bool  ok = GP::LoadPlan(file.path(), &plan, &error);
				Check(ok, (file.path().string() + ": " + error).c_str());
				Check(plan.title_id == id && plan.process == "eboot.bin", "GTA VI preset ids");
				Check(plan.writes.empty() && !plan.pattern_mods.empty(), "GTA VI uses patterns only");
				for (const auto& mod: plan.pattern_mods) {
					for (const auto& entry: mod.entries) {
						Check(entry.pattern.Size() == 64 && !entry.all, "unique 64-byte game context");
						Check(entry.offset == 32 && entry.patch.Size() >= 3, "patch sits at the context centre");
					}
				}
				plans++;
			}
		}
	}
	Check(plans == 15, "five GTA VI presets for each of three title IDs");
#endif
}

// ---- real-time game speed -------------------------------------------------------------------

struct Block {
	double   fps    = 60.0;
	float    step   = 1.0f / 60.0f;
	uint32_t pad    = 0;
	uint64_t micros = 16666;
};

void TestGameStepMath() {
	Check(GS::LooksLikeFrameRateBlock(60.0, 1.0f / 60.0f), "60 fps block");
	Check(GS::LooksLikeFrameRateBlock(30.0, 1.0f / 30.0f), "30 fps block");
	Check(!GS::LooksLikeFrameRateBlock(60.0, 1.0f / 30.0f), "reciprocal mismatch");
	Check(!GS::LooksLikeFrameRateBlock(0.0, 0.0f), "zero");
	Check(!GS::LooksLikeFrameRateBlock(500.0, 1.0f / 500.0f), "out of range");
	Check(GS::SmoothRate(0.0, 30.0) == 30.0, "first sample");
	Check(std::abs(GS::SmoothRate(60.0, 30.0) - 54.0) < 1e-9, "20% weight");
	Check(GS::ChooseRate(29.4, 60) == 30.0, "snaps to refresh/2");
	Check(GS::ChooseRate(59.0, 60) == 60.0, "snaps to refresh");
	Check(GS::ChooseRate(20.3, 60) == 20.0, "snaps to refresh/3");
	Check(GS::ChooseRate(44.0, 60) == 44.0, "off-grid rate kept");
	Check(GS::ChooseRate(5.0, 60) == GS::kMinRate, "clamped to 20");
	Check(GS::ChooseRate(500.0, 0) == GS::kMaxRate, "clamped to 120");
	Check(GS::ChooseRate(37.0, 0) == 37.0, "no refresh: no snapping");
}

void TestGameStepController() {
	GS::Controller controller;
	alignas(8) Block block;
	std::string message;
	Check(controller.Attach(reinterpret_cast<uint64_t>(&block), &message), "attach");
	Check(message.find("real-time step on @0x") == 0, "log line");

	const uint64_t frequency = 1000000000;
	uint64_t       now       = 5000000000ull;
	for (int frame = 0; frame < 40; frame++) {
		controller.OnFrame(now, frequency, 60);
		now += 33333333; // 30 fps
	}
	Check(block.fps == 30.0 && std::abs(block.step - 1.0f / 30.0f) < 1e-6f && block.micros == 33333,
	      "block follows a 30 fps cadence");

	// A pause longer than 250 ms is not a frame rate.
	now += 3000000000ull;
	controller.OnFrame(now, frequency, 60);
	Check(block.fps == 30.0, "pause ignored");

	Block bad {};
	bad.fps = 0.0;
	GS::Controller dead;
	Check(!dead.Attach(reinterpret_cast<uint64_t>(&bad), &message) && dead.Dead() && !dead.Attached(),
	      "refuses a block that is not one");
	dead.OnFrame(1, frequency, 60);
	Check(bad.fps == 0.0, "nothing written to a refused block");
}

} // namespace

int main() {
	TestParse();
	TestScan();
	TestWritePatch();
	TestFrameRateBlock();
	TestPlan();
	TestClothClamp();
	TestHavokGuard();
	TestBuiltinDispatch();
	TestShippedPresets();
	TestShippedGta6Presets();
	TestGameStepMath();
	TestGameStepController();
	if (g_failures != 0) {
		return 1;
	}
	std::printf("GamePatchTests: ok\n");
	return 0;
}
