// SPDX-FileCopyrightText: Copyright 2026 CapyPS5 Project
// SPDX-License-Identifier: GPL-2.0-only
//
// Ported from CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0): the presentation image options,
// read here from KYTY_* environment variables instead of Android system properties.

#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_PRESENTFXCONFIG_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_PRESENTFXCONFIG_H_

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Libs::Graphics {

// KYTY_UPSCALER. Default is the plain linear blit of the presentation (also "bilinear").
enum class Upscaler : uint32_t { Default = 0, Nearest = 1, Fsr1 = 2, Sgsr1 = 3 };
// KYTY_AA.
enum class AntiAliasing : uint32_t { Off = 0, Smaa = 1 };

// Post-fx effect ids, in the order of the effect table of PostProcessor.
inline constexpr std::array<std::string_view, 19> POSTFX_IDS {
    "sharpen", "bloom",  "blur",   "crt",   "scanlines", "vignette", "chroma",
    "grain",   "grade",  "filmic", "levels", "split",   "deband",   "denoise",
    "cartoon", "cel",    "lens",   "pixelate", "mono"};

struct PresentFxSettings {
	Upscaler     upscaler  = Upscaler::Default;
	float        sharpen   = 0.0f; // RCAS strength, 0 (off) to 1
	AntiAliasing aa        = AntiAliasing::Off;
	std::string  effects;           // PostProcessor chain text; empty: none
	bool         frame_gen = false; // CapyPS5 Framegen; the live `framegen` knob overrides it
	// Not implemented in this build (shadow scale, early depth): logged once, then ignored.
	float        shadow_scale = 0.0f; // KYTY_SHADOW_SCALE, 0 = unset
	int          early_depth  = -1;   // KYTY_EARLY_DEPTH 0|1, -1 = unset

	// Passes over the guest frame at render resolution and up to the screen.
	[[nodiscard]] bool QualityActive() const noexcept {
		return upscaler != Upscaler::Default || sharpen > 0.0f || aa != AntiAliasing::Off;
	}
	[[nodiscard]] bool EffectsActive() const noexcept { return !effects.empty(); }
	// Whether anything beyond the presentation blit is needed. Bilinear and nearest alone are
	// only the blit filter.
	[[nodiscard]] bool NeedsPostProcessor() const noexcept {
		return upscaler == Upscaler::Fsr1 || upscaler == Upscaler::Sgsr1 || sharpen > 0.0f ||
		       aa != AntiAliasing::Off || EffectsActive();
	}
	[[nodiscard]] bool Active() const noexcept { return QualityActive() || EffectsActive(); }
	bool operator==(const PresentFxSettings&) const = default;
};

struct PresentFxParse {
	PresentFxSettings        settings;
	std::vector<std::string> warnings; // one line per rejected value
};

using EnvLookup = std::function<const char*(const char*)>;

// Pure: reads KYTY_UPSCALER, KYTY_SHARPEN, KYTY_AA, KYTY_POSTFX and KYTY_FRAMEGEN through `env`.
// A missing or "off"/"0" value keeps the default; an invalid one is reported in `warnings` and
// keeps the default too.
[[nodiscard]] PresentFxParse ParsePresentFxEnv(const EnvLookup& env);

// One line naming the active choices, for the startup log.
[[nodiscard]] std::string DescribePresentFx(const PresentFxSettings& settings);

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_PRESENTFXCONFIG_H_
