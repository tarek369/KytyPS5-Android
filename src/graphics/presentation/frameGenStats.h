// SPDX-FileCopyrightText: Copyright 2026 CapyPS5 Project
// SPDX-License-Identifier: GPL-2.0-only
//
// Counters behind the one-line-per-10s "CapyPS5 Framegen" diagnostic.

#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_FRAMEGENSTATS_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_FRAMEGENSTATS_H_

#include <cstdint>
#include <cstdio>
#include <string>

namespace Libs::Graphics {

struct FrameGenStats {
	static constexpr uint64_t REPORT_INTERVAL_MS = 10'000;

	uint64_t guest_frames      = 0; // guest flips seen while the knob was on
	uint64_t generated         = 0; // generated frames presented
	uint64_t idle_presented    = 0; // ticks without a flip that presented (generated or C)
	uint64_t wait_ticks        = 0; // scheduled idle ticks that presented nothing
	uint64_t skip_ineligible   = 0; // blank / HDR / unusual-format frame, or generator missing
	uint64_t skip_no_interval  = 0; // first frame or after a pause: no interval to schedule
	uint64_t skip_full_rate    = 0; // guest at (or above) the vblank rate
	uint64_t skip_max_zero     = 0; // framegen_max 0
	uint64_t skip_no_prev      = 0; // no previous frame to generate from yet
	uint64_t dropped           = 0; // present dropped (no surface / swapchain failure)
	uint64_t resets            = 0; // pacer resets
	double   interval_ticks    = 0.0; // last smoothed guest interval in vblank ticks
	uint64_t last_report_ms    = 0;

	/// The line once the interval has passed (counters restart), else empty. Empty too while
	/// nothing happened in the period.
	[[nodiscard]] std::string TakeReport(uint64_t now_ms) {
		if (last_report_ms == 0) {
			last_report_ms = now_ms;
			return {};
		}
		if (now_ms - last_report_ms < REPORT_INTERVAL_MS) {
			return {};
		}
		const double seconds = static_cast<double>(now_ms - last_report_ms) / 1000.0;
		const auto   active  = guest_frames != 0 || idle_presented != 0;
		char         line[384];
		std::snprintf(
		    line, sizeof(line),
		    "CapyPS5 Framegen (%.0fs): guest=%llu generated=%llu presented_idle=%llu wait=%llu "
		    "interval=%.2f ticks | skipped: ineligible=%llu no_interval=%llu full_rate=%llu "
		    "max0=%llu no_prev=%llu dropped=%llu resets=%llu",
		    seconds, static_cast<unsigned long long>(guest_frames),
		    static_cast<unsigned long long>(generated),
		    static_cast<unsigned long long>(idle_presented),
		    static_cast<unsigned long long>(wait_ticks), interval_ticks,
		    static_cast<unsigned long long>(skip_ineligible),
		    static_cast<unsigned long long>(skip_no_interval),
		    static_cast<unsigned long long>(skip_full_rate),
		    static_cast<unsigned long long>(skip_max_zero),
		    static_cast<unsigned long long>(skip_no_prev),
		    static_cast<unsigned long long>(dropped), static_cast<unsigned long long>(resets));
		*this = FrameGenStats {};
		last_report_ms = now_ms;
		return active ? std::string(line) : std::string();
	}
};

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_FRAMEGENSTATS_H_
