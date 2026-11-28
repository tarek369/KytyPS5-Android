#include "graphics/presentation/frameGenPacer.h"

#include <cmath>
#include <cstdio>

namespace {

using namespace Libs::Graphics;

int g_failures = 0;

void Check(bool condition, const char* what) {
	if (!condition) {
		std::fprintf(stderr, "FAILED: %s\n", what);
		g_failures++;
	}
}

constexpr uint64_t FREQ   = 1'000'000; // 1 MHz clock
constexpr uint64_t PERIOD = FREQ / 60; // a 60 Hz vblank tick

// Guest frames every `ticks` ticks, fed until the interval average settles. `next` is the time
// of the next guest frame.
FrameGenPacer Settled(uint32_t ticks, uint32_t max_generated, uint64_t& next) {
	FrameGenPacer pacer;
	uint64_t      now = 1000;
	for (int i = 0; i < 12; i++) {
		(void)pacer.OnGuestFrame(now, FREQ, 60, max_generated);
		now += PERIOD * ticks;
	}
	next = now;
	return pacer;
}

void TestFullRateGeneratesNothing() {
	uint64_t next  = 0;
	auto     pacer = Settled(1, 1, next);
	const auto step = pacer.OnGuestFrame(next, FREQ, 60, 1);
	Check(step.ingest, "every guest frame is ingested");
	Check(!step.generate, "a game at the vblank rate has no empty ticks");
	Check(!pacer.Pending(), "nothing pending at full rate");
}

void TestHalfRateOneGenerated() {
	uint64_t next  = 0;
	auto     pacer = Settled(2, 1, next);
	const auto first = pacer.OnGuestFrame(next, FREQ, 60, 1);
	Check(first.generate && std::fabs(first.t - 0.5f) < 1e-6f, "30 on 60: G(0.5) on the flip tick");
	Check(pacer.Pending(), "C is still to be shown");
	const auto idle = pacer.OnIdleTick();
	Check(!idle.generate && !idle.ingest, "next tick shows C itself");
	Check(!pacer.Pending(), "then nothing is pending");
	const auto after = pacer.OnIdleTick();
	Check(!after.generate && !pacer.Pending(), "further idle ticks show nothing new");
}

void TestThirdRateTwoGenerated() {
	uint64_t next  = 0;
	auto     pacer = Settled(3, 3, next);
	const auto first = pacer.OnGuestFrame(next, FREQ, 60, 3);
	Check(first.generate && std::fabs(first.t - 1.0f / 3.0f) < 1e-6f, "20 on 60: G(1/3)");
	const auto second = pacer.OnIdleTick();
	Check(second.generate && std::fabs(second.t - 2.0f / 3.0f) < 1e-6f, "then G(2/3)");
	const auto last = pacer.OnIdleTick();
	Check(!last.generate && !pacer.Pending(), "then C");
}

void TestMaxGeneratedCaps() {
	uint64_t next  = 0;
	auto     pacer = Settled(4, 1, next);
	const auto step = pacer.OnGuestFrame(next, FREQ, 60, 1);
	Check(step.generate && std::fabs(step.t - 0.5f) < 1e-6f, "capped at one generated frame");
}

void TestFlipSupersedesPending() {
	uint64_t next  = 0;
	auto     pacer = Settled(3, 3, next);
	(void)pacer.OnGuestFrame(next, FREQ, 60, 3);
	Check(pacer.Pending(), "two pending");
	const auto early = pacer.OnGuestFrame(next + PERIOD, FREQ, 60, 3);
	Check(early.ingest, "an early flip is ingested");
	Check(early.generate, "and starts its own schedule from the smoothed interval");
}

void TestPauseDoesNotPoisonAverage() {
	uint64_t next  = 0;
	auto     pacer = Settled(2, 1, next);
	const auto gap = pacer.OnGuestFrame(next + 100'000'000, FREQ, 60, 1);
	Check(!gap.generate && pacer.SmoothedInterval() == 0.0, "a long gap clears the average");
	const auto resume = pacer.OnGuestFrame(next + 100'000'000 + PERIOD * 2, FREQ, 60, 1);
	Check(resume.generate, "the next interval is trusted at once");
}

void TestResetAndFirstFrame() {
	FrameGenPacer pacer;
	const auto first = pacer.OnGuestFrame(5000, FREQ, 60, 1);
	Check(first.ingest && !first.generate, "no interval yet, nothing generated");
	uint64_t next    = 0;
	auto     settled = Settled(2, 1, next);
	(void)settled.OnGuestFrame(next, FREQ, 60, 1);
	settled.Reset();
	Check(!settled.Pending() && settled.SmoothedInterval() == 0.0, "reset forgets everything");
}

void TestOffEnvelope() {
	uint64_t next  = 0;
	auto     pacer = Settled(2, 1, next);
	const auto step = pacer.OnGuestFrame(next, FREQ, 60, 0);
	Check(!step.generate, "max_generated 0 generates nothing");
}

// Astro Bot on the tablet: about 11 flips/s on a 60 Hz vblank, 5.45 ticks apart. This used to be
// taken for a pause (gap > 4 ticks), so nothing was ever generated.
void TestSlowGameGenerates() {
	FrameGenPacer pacer;
	const uint64_t gap = PERIOD * 109 / 20; // 5.45 ticks
	uint64_t       now = 1000;
	FrameGenPacer::Step step {};
	for (int i = 0; i < 6; i++) {
		step = pacer.OnGuestFrame(now, FREQ, 60, 2);
		now += gap;
	}
	Check(pacer.SmoothedInterval() > 0.0, "a 5.45 tick interval is a frame rate, not a pause");
	Check(step.generate && std::fabs(step.t - 1.0f / 3.0f) < 1e-6f, "G(1/3) on the flip tick");
	// 5 ticks / (2 + 1) shows = stride 1: G(2/3) at once, then C, then idle ticks show nothing.
	const auto second = pacer.OnIdleTick();
	Check(second.generate && std::fabs(second.t - 2.0f / 3.0f) < 1e-6f, "then G(2/3)");
	const auto last = pacer.OnIdleTick();
	Check(!last.generate && !last.wait && !pacer.Pending(), "then C");
}

void TestSlowGameSpreadsShows() {
	uint64_t next  = 0;
	auto     pacer = Settled(6, 2, next); // 6 ticks, 3 shows: one every 2 ticks
	const auto first = pacer.OnGuestFrame(next, FREQ, 60, 2);
	Check(first.generate && !first.wait, "G(1/3) on the flip tick");
	Check(pacer.OnIdleTick().wait, "one tick of waiting");
	const auto second = pacer.OnIdleTick();
	Check(second.generate && std::fabs(second.t - 2.0f / 3.0f) < 1e-6f, "G(2/3) two ticks later");
	Check(pacer.OnIdleTick().wait, "waiting again");
	const auto c = pacer.OnIdleTick();
	Check(!c.generate && !c.wait && !pacer.Pending(), "C two ticks later");
	Check(!pacer.OnIdleTick().generate, "nothing more until the next flip");
}

void TestSkipReasons() {
	FrameGenPacer pacer;
	Check(pacer.OnGuestFrame(1000, FREQ, 60, 2).skip == FrameGenPacer::Skip::NoInterval,
	      "first frame has no interval");
	uint64_t next  = 0;
	auto     full  = Settled(1, 2, next);
	Check(full.OnGuestFrame(next, FREQ, 60, 2).skip == FrameGenPacer::Skip::FullRate,
	      "vblank rate game");
	auto zero = Settled(3, 2, next);
	Check(zero.OnGuestFrame(next, FREQ, 60, 0).skip == FrameGenPacer::Skip::MaxZero,
	      "framegen_max 0");
	auto ok = Settled(3, 2, next);
	Check(ok.OnGuestFrame(next, FREQ, 60, 2).skip == FrameGenPacer::Skip::None, "generated");
}

void TestGapBeyondThirtyTicksIsAPause() {
	uint64_t next  = 0;
	auto     pacer = Settled(2, 2, next);
	(void)pacer.OnGuestFrame(next + PERIOD * 31, FREQ, 60, 2);
	Check(pacer.SmoothedInterval() == 0.0, "31 ticks is a pause");
}

} // namespace

int main() {
	TestFullRateGeneratesNothing();
	TestHalfRateOneGenerated();
	TestThirdRateTwoGenerated();
	TestMaxGeneratedCaps();
	TestFlipSupersedesPending();
	TestPauseDoesNotPoisonAverage();
	TestResetAndFirstFrame();
	TestOffEnvelope();
	TestSlowGameGenerates();
	TestSlowGameSpreadsShows();
	TestSkipReasons();
	TestGapBeyondThirtyTicksIsAPause();
	if (g_failures != 0) {
		std::fprintf(stderr, "%d check(s) failed\n", g_failures);
		return 1;
	}
	std::puts("frame generation pacer tests passed");
	return 0;
}
