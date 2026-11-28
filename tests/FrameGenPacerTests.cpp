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
	if (g_failures != 0) {
		std::fprintf(stderr, "%d check(s) failed\n", g_failures);
		return 1;
	}
	std::puts("frame generation pacer tests passed");
	return 0;
}
