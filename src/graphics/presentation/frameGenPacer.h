// SPDX-FileCopyrightText: Copyright 2026 CapyPS5 Project
// SPDX-License-Identifier: GPL-2.0-only
//
// Ported from CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0): the scheduling of generated frames
// (Presenter::PresentGuestFrame / PresentGenerated there), split out as a pure unit.

#ifndef EMULATOR_SRC_GRAPHICS_PRESENTATION_FRAMEGENPACER_H_
#define EMULATOR_SRC_GRAPHICS_PRESENTATION_FRAMEGENPACER_H_

#include <cstdint>

namespace Libs::Graphics {

/// Decides what each present tick shows when frame generation is on. The present thread ticks
/// once per virtual vblank (Config::GetVblankFrequency, FIFO paced by the panel). A guest frame
/// that stays on screen for several ticks leaves the ticks after its flip empty; those are filled
/// with frames generated between the previous guest frame (A) and the newest one (C):
///
///   tick 0  flip of C        shows G(1/(n+1))   instead of C
///   tick 1  no flip          shows G(2/(n+1))
///   ...
///   tick n  no flip          shows C itself
///
/// n is the number of vblank ticks the guest interval spans minus one, from a smoothed interval,
/// capped at `max_generated`. A real flip arriving on any tick supersedes what is still pending
/// (the generated frames up to then were shown; C itself may never be, on an irregular game).
/// Latency added: n ticks for C. The display never exceeds the vblank rate.
class FrameGenPacer final {
public:
	static constexpr uint32_t MAX_GENERATED = 3;

	struct Step {
		bool  generate = false; // show the generated frame at `t` (0: A, 1: C) instead of C
		bool  ingest   = false; // C is a new guest frame: copy it into the generator
		float t        = 0.0f;
	};

	/// A guest frame (C) was flipped at `now` (ticks of `frequency`) on a `vblank_hz` tick.
	[[nodiscard]] Step OnGuestFrame(uint64_t now, uint64_t frequency, uint32_t vblank_hz,
	                                uint32_t max_generated);

	/// A tick without a flip. `generate` is set while generated frames are pending; once they
	/// are shown, the step shows C (generate false) exactly once, then `Pending()` is false.
	[[nodiscard]] Step OnIdleTick();

	/// Whether OnIdleTick() has something to present.
	[[nodiscard]] bool Pending() const noexcept { return m_count != 0; }

	/// Forgets the interval history and pending frames: after a pause, a dropped present, an
	/// ineligible frame, or a toggle.
	void Reset() noexcept;

	/// Drops the pending frames only (the generator had nothing to generate from).
	void CancelPending() noexcept { m_count = 0; }

	[[nodiscard]] double SmoothedInterval() const noexcept { return m_interval; }

private:
	// A gap beyond this many ticks is a pause or a hitch, not a frame rate.
	static constexpr double MAX_INTERVAL_TICKS = 4.0;

	uint64_t m_last_guest = 0;
	double   m_interval   = 0.0;
	uint32_t m_count      = 0; // generated frames pending for the newest guest frame
	uint32_t m_next       = 0; // the next one to show, 1-based
};

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_PRESENTATION_FRAMEGENPACER_H_
