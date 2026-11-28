#include "graphics/presentation/presentFxConfig.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>

namespace {

using namespace Libs::Graphics;

int g_failures = 0;

void Check(bool condition, const char* what) {
	if (!condition) {
		std::fprintf(stderr, "FAILED: %s\n", what);
		g_failures++;
	}
}

PresentFxParse Parse(const std::map<std::string, std::string>& vars) {
	return ParsePresentFxEnv([&](const char* name) -> const char* {
		const auto it = vars.find(name);
		return it == vars.end() ? nullptr : it->second.c_str();
	});
}

void TestDefaultsAreInactive() {
	const auto parsed = Parse({});
	Check(parsed.warnings.empty(), "no warnings without env");
	Check(!parsed.settings.Active(), "nothing active by default");
	Check(!parsed.settings.NeedsPostProcessor(), "no post-processor by default");
	Check(parsed.settings.upscaler == Upscaler::Default, "default upscaler");
}

void TestUpscalers() {
	Check(Parse({{"KYTY_UPSCALER", "fsr1"}}).settings.upscaler == Upscaler::Fsr1, "fsr1");
	Check(Parse({{"KYTY_UPSCALER", "GSR"}}).settings.upscaler == Upscaler::Sgsr1, "gsr, any case");
	Check(Parse({{"KYTY_UPSCALER", "nearest"}}).settings.upscaler == Upscaler::Nearest, "nearest");
	const auto bilinear = Parse({{"KYTY_UPSCALER", "bilinear"}});
	Check(bilinear.settings.upscaler == Upscaler::Default && !bilinear.settings.NeedsPostProcessor(),
	      "bilinear is the plain blit");
	const auto nearest = Parse({{"KYTY_UPSCALER", "nearest"}});
	Check(nearest.settings.QualityActive() && !nearest.settings.NeedsPostProcessor(),
	      "nearest alone is only a blit filter");
	const auto bad = Parse({{"KYTY_UPSCALER", "lanczos"}});
	Check(bad.settings.upscaler == Upscaler::Default && bad.warnings.size() == 1,
	      "unknown upscaler warns and keeps the default");
}

void TestSharpen() {
	Check(Parse({{"KYTY_SHARPEN", "0.5"}}).settings.sharpen == 0.5f, "sharpen value");
	Check(Parse({{"KYTY_SHARPEN", "7"}}).settings.sharpen == 1.0f, "sharpen clamped high");
	Check(Parse({{"KYTY_SHARPEN", "-1"}}).settings.sharpen == 0.0f, "sharpen clamped low");
	const auto bad = Parse({{"KYTY_SHARPEN", "strong"}});
	Check(bad.settings.sharpen == 0.0f && bad.warnings.size() == 1, "sharpen garbage warns");
	Check(Parse({{"KYTY_SHARPEN", "0.3"}}).settings.NeedsPostProcessor(), "sharpen needs RCAS");
	Check(!Parse({{"KYTY_SHARPEN", "nan"}}).settings.NeedsPostProcessor(), "sharpen nan ignored");
}

void TestAa() {
	Check(Parse({{"KYTY_AA", "smaa"}}).settings.aa == AntiAliasing::Smaa, "smaa");
	Check(Parse({{"KYTY_AA", "off"}}).settings.aa == AntiAliasing::Off, "aa off");
	Check(Parse({{"KYTY_AA", "fxaa"}}).warnings.size() == 1, "unknown aa warns");
}

void TestPostFx() {
	Check(Parse({{"KYTY_POSTFX", "bloom"}}).settings.effects == "bloom", "single effect");
	Check(Parse({{"KYTY_POSTFX", "Vignette:0.4,0.9"}}).settings.effects == "vignette:0.4,0.9",
	      "effect parameters are kept, id lowered");
	Check(Parse({{"KYTY_POSTFX", "off"}}).settings.effects.empty(), "postfx off");
	const auto mixed = Parse({{"KYTY_POSTFX", "crt;nope;grain"}});
	Check(mixed.settings.effects == "crt;grain" && mixed.warnings.size() == 1,
	      "unknown effect dropped with a warning");
	for (const auto id: POSTFX_IDS) {
		Check(Parse({{"KYTY_POSTFX", std::string(id)}}).settings.effects == id, "every id parses");
	}
	Check(POSTFX_IDS.size() == 19, "19 effects");
}

void TestExtraKnobs() {
	const auto list = Parse({{"KYTY_POSTFX", "bloom,vignette"}});
	Check(list.settings.effects == "bloom;vignette" && list.warnings.empty(), "comma list");
	Check(Parse({{"KYTY_POSTFX", "bloom,nope"}}).warnings.size() == 1, "comma list unknown id");
	Check(Parse({{"KYTY_POSTFX", "vignette:0.4,0.9;bloom"}}).settings.effects ==
	          "vignette:0.4,0.9;bloom",
	      "parameters keep their commas");
	Check(Parse({{"KYTY_SHADOW_SCALE", "0.5"}}).settings.shadow_scale == 0.5f, "shadow scale");
	Check(Parse({{"KYTY_SHADOW_SCALE", "0"}}).warnings.size() == 1, "shadow scale zero warns");
	Check(Parse({{"KYTY_EARLY_DEPTH", "1"}}).settings.early_depth == 1, "early depth 1");
	Check(Parse({{"KYTY_EARLY_DEPTH", "0"}}).settings.early_depth == 0, "early depth 0");
	Check(Parse({}).settings.early_depth == -1, "early depth unset");
}

void TestFrameGen() {
	Check(Parse({{"KYTY_FRAMEGEN", "1"}}).settings.frame_gen, "framegen on");
	Check(!Parse({{"KYTY_FRAMEGEN", "0"}}).settings.frame_gen, "framegen off");
	Check(Parse({{"KYTY_FRAMEGEN", "2"}}).warnings.size() == 1, "framegen garbage warns");
	Check(!Parse({{"KYTY_FRAMEGEN", "1"}}).settings.Active(), "framegen alone is not a pass");
	Check(DescribePresentFx(Parse({{"KYTY_FRAMEGEN", "1"}}).settings).find("not available") ==
	          std::string::npos,
	      "framegen is described as available");
}

void TestDescribe() {
	const auto line = DescribePresentFx(
	    Parse({{"KYTY_UPSCALER", "fsr1"}, {"KYTY_SHARPEN", "0.25"}, {"KYTY_AA", "smaa"}}).settings);
	Check(line.find("upscaler=fsr1") != std::string::npos, "describe upscaler");
	Check(line.find("sharpen=0.25") != std::string::npos, "describe sharpen");
	Check(line.find("aa=smaa") != std::string::npos, "describe aa");
}

} // namespace

int main() {
	TestDefaultsAreInactive();
	TestUpscalers();
	TestSharpen();
	TestAa();
	TestPostFx();
	TestExtraKnobs();
	TestFrameGen();
	TestDescribe();
	if (g_failures == 0) {
		std::printf("present_fx_config_tests: all passed\n");
	}
	return g_failures == 0 ? 0 : 1;
}
