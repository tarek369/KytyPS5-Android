// SPDX-FileCopyrightText: Copyright 2026 CapyPS5 Project
// SPDX-License-Identifier: GPL-2.0-only
//
// Ported from CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0).

#include "graphics/presentation/frameGenPacer.h"

#include <algorithm>

namespace Libs::Graphics {

FrameGenPacer::Step FrameGenPacer::OnGuestFrame(uint64_t now, uint64_t frequency,
                                                uint32_t vblank_hz, uint32_t max_generated) {
	m_count = 0;
	const double period =
	    static_cast<double>(frequency) / static_cast<double>(std::max(vblank_hz, 1u));
	if (m_last_guest != 0 && now > m_last_guest && period > 0.0) {
		const auto interval = static_cast<double>(now - m_last_guest);
		if (interval > period * MAX_INTERVAL_TICKS) {
			// A pause: do not carry it into the average.
			m_interval = 0.0;
		} else {
			m_interval = m_interval == 0.0 ? interval : m_interval * 0.75 + interval * 0.25;
		}
	}
	m_last_guest = now;

	Step step {};
	step.ingest = true;
	if (max_generated == 0) {
		step.skip = Skip::MaxZero;
		return step;
	}
	if (period <= 0.0 || m_interval == 0.0) {
		step.skip = Skip::NoInterval;
		return step;
	}
	const auto ticks     = static_cast<int64_t>(m_interval / period + 0.5);
	const auto generated = static_cast<uint32_t>(
	    std::clamp<int64_t>(ticks - 1, 0, std::min(max_generated, MAX_GENERATED)));
	if (generated == 0) {
		step.skip = Skip::FullRate;
	} else {
		m_count       = generated;
		m_next        = 2;
		m_stride      = static_cast<uint32_t>(std::max<int64_t>(1, ticks / (generated + 1)));
		m_wait        = m_stride - 1;
		step.generate = true;
		step.t        = 1.0f / static_cast<float>(generated + 1);
	}
	return step;
}

FrameGenPacer::Step FrameGenPacer::OnIdleTick() {
	Step step {};
	if (m_count == 0) {
		return step;
	}
	if (m_wait != 0) {
		m_wait--;
		step.wait = true;
		return step;
	}
	m_wait = m_stride - 1;
	if (m_next <= m_count) {
		step.generate = true;
		step.t        = static_cast<float>(m_next) / static_cast<float>(m_count + 1);
		m_next++;
	} else {
		m_count = 0; // C itself, once
	}
	return step;
}

void FrameGenPacer::Reset() noexcept {
	m_last_guest = 0;
	m_interval   = 0.0;
	m_count      = 0;
	m_next       = 0;
	m_stride     = 1;
	m_wait       = 0;
}

} // namespace Libs::Graphics
