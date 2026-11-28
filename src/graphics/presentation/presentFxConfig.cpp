// SPDX-FileCopyrightText: Copyright 2026 CapyPS5 Project
// SPDX-License-Identifier: GPL-2.0-only

#include "graphics/presentation/presentFxConfig.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace Libs::Graphics {

namespace {

[[nodiscard]] std::string Lower(std::string_view text) {
	std::string out(text);
	std::ranges::transform(out, out.begin(),
	                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return out;
}

[[nodiscard]] std::string_view Trim(std::string_view text) {
	while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
		text.remove_prefix(1);
	}
	while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
		text.remove_suffix(1);
	}
	return text;
}

[[nodiscard]] bool IsOff(const std::string& value) {
	return value.empty() || value == "off" || value == "0" || value == "none" || value == "false";
}

[[nodiscard]] std::string Warning(const char* name, const std::string& value, const char* expected) {
	return std::string(name) + "=" + value + " ignored (expected " + expected + ")";
}

void ParseUpscaler(const char* raw, PresentFxParse& out) {
	const auto value = Lower(Trim(raw));
	if (value == "fsr1" || value == "fsr") {
		out.settings.upscaler = Upscaler::Fsr1;
	} else if (value == "gsr" || value == "sgsr" || value == "sgsr1") {
		out.settings.upscaler = Upscaler::Sgsr1;
	} else if (value == "nearest") {
		out.settings.upscaler = Upscaler::Nearest;
	} else if (value == "bilinear" || IsOff(value)) {
		out.settings.upscaler = Upscaler::Default;
	} else {
		out.warnings.push_back(Warning("KYTY_UPSCALER", raw, "fsr1|gsr|bilinear|nearest"));
	}
}

void ParseSharpen(const char* raw, PresentFxParse& out) {
	const std::string text(Trim(raw));
	char*             end   = nullptr;
	const float       value = std::strtof(text.c_str(), &end);
	if (text.empty() || end == text.c_str() || *end != '\0' || !std::isfinite(value)) {
		out.warnings.push_back(Warning("KYTY_SHARPEN", raw, "a number 0..1"));
		return;
	}
	out.settings.sharpen = std::clamp(value, 0.0f, 1.0f);
}

void ParseAa(const char* raw, PresentFxParse& out) {
	const auto value = Lower(Trim(raw));
	if (value == "smaa") {
		out.settings.aa = AntiAliasing::Smaa;
	} else if (IsOff(value)) {
		out.settings.aa = AntiAliasing::Off;
	} else {
		out.warnings.push_back(Warning("KYTY_AA", raw, "smaa|off"));
	}
}

[[nodiscard]] bool KnownEffect(std::string_view id) {
	return std::ranges::find(POSTFX_IDS, id) != POSTFX_IDS.end();
}

// Entries are "id" or "id:p0,p1" separated by ';'. An entry without ':' may also hold several
// plain ids separated by ',' ("bloom,vignette"). Unknown ids are dropped with a warning.
std::vector<std::string_view> SplitPostFx(std::string_view rest) {
	std::vector<std::string_view> entries;
	while (!rest.empty()) {
		const auto end   = rest.find(';');
		const auto piece = Trim(rest.substr(0, end));
		rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
		if (piece.find(':') != std::string_view::npos) {
			entries.push_back(piece);
			continue;
		}
		auto names = piece;
		while (!names.empty()) {
			const auto comma = names.find(',');
			entries.push_back(Trim(names.substr(0, comma)));
			names.remove_prefix(comma == std::string_view::npos ? names.size() : comma + 1);
		}
	}
	return entries;
}

void ParsePostFx(const char* raw, PresentFxParse& out) {
	std::string kept;
	for (const auto entry: SplitPostFx(Trim(raw))) {
		if (entry.empty()) {
			continue;
		}
		const auto id = Lower(entry.substr(0, entry.find(':')));
		if (IsOff(id)) {
			continue;
		}
		if (!KnownEffect(id)) {
			out.warnings.push_back(Warning("KYTY_POSTFX", std::string(entry), "an effect name or off"));
			continue;
		}
		if (!kept.empty()) {
			kept += ';';
		}
		kept += id + std::string(entry.substr(id.size()));
	}
	out.settings.effects = std::move(kept);
}

void ParseShadowScale(const char* raw, PresentFxParse& out) {
	const std::string text(Trim(raw));
	char*             end   = nullptr;
	const float       value = std::strtof(text.c_str(), &end);
	if (text.empty() || end == text.c_str() || *end != '\0' || !std::isfinite(value) ||
	    value <= 0.0f) {
		out.warnings.push_back(Warning("KYTY_SHADOW_SCALE", raw, "a number above 0"));
		return;
	}
	out.settings.shadow_scale = std::clamp(value, 0.1f, 4.0f);
}

void ParseEarlyDepth(const char* raw, PresentFxParse& out) {
	const auto value = Lower(Trim(raw));
	if (value == "1" || value == "on" || value == "true") {
		out.settings.early_depth = 1;
	} else if (value == "0" || value == "off" || value == "false") {
		out.settings.early_depth = 0;
	} else {
		out.warnings.push_back(Warning("KYTY_EARLY_DEPTH", raw, "0|1"));
	}
}

void ParseFrameGen(const char* raw, PresentFxParse& out) {
	const auto value = Lower(Trim(raw));
	if (value == "1" || value == "on" || value == "true") {
		out.settings.frame_gen = true;
	} else if (IsOff(value)) {
		out.settings.frame_gen = false;
	} else {
		out.warnings.push_back(Warning("KYTY_FRAMEGEN", raw, "0|1"));
	}
}

} // namespace

PresentFxParse ParsePresentFxEnv(const EnvLookup& env) {
	PresentFxParse out;
	if (const char* raw = env("KYTY_UPSCALER"); raw != nullptr) {
		ParseUpscaler(raw, out);
	}
	if (const char* raw = env("KYTY_SHARPEN"); raw != nullptr) {
		ParseSharpen(raw, out);
	}
	if (const char* raw = env("KYTY_AA"); raw != nullptr) {
		ParseAa(raw, out);
	}
	if (const char* raw = env("KYTY_POSTFX"); raw != nullptr) {
		ParsePostFx(raw, out);
	}
	if (const char* raw = env("KYTY_FRAMEGEN"); raw != nullptr) {
		ParseFrameGen(raw, out);
	}
	if (const char* raw = env("KYTY_SHADOW_SCALE"); raw != nullptr) {
		ParseShadowScale(raw, out);
	}
	if (const char* raw = env("KYTY_EARLY_DEPTH"); raw != nullptr) {
		ParseEarlyDepth(raw, out);
	}
	return out;
}

std::string DescribePresentFx(const PresentFxSettings& settings) {
	static constexpr const char* UPSCALERS[] = {"bilinear (default)", "nearest", "fsr1", "gsr"};
	char                         sharpen[16] = "off";
	if (settings.sharpen > 0.0f) {
		std::snprintf(sharpen, sizeof(sharpen), "%.2f", static_cast<double>(settings.sharpen));
	}
	return std::string("upscaler=") + UPSCALERS[static_cast<uint32_t>(settings.upscaler)] +
	       " sharpen=" + sharpen + " aa=" + (settings.aa == AntiAliasing::Smaa ? "smaa" : "off") +
	       " postfx=" + (settings.effects.empty() ? "off" : settings.effects) +
	       " framegen=" + (settings.frame_gen ? "requested (not available)" : "off");
}

} // namespace Libs::Graphics
