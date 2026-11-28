#include "graphics/presentation/gameStep.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace Libs::VideoOut::GameStep {

bool LooksLikeFrameRateBlock(double fps, float dt) {
	return fps >= 10.0 && fps <= 240.0 && std::abs(static_cast<double>(dt) * fps - 1.0) <= 1e-3;
}

double SmoothRate(double average, double instant) {
	return average == 0.0 ? instant : average + (instant - average) * kSmoothing;
}

double ChooseRate(double average, uint32_t refresh_hz) {
	double rate = average;
	for (uint32_t divisor = 1; divisor <= kMaxSnapDivisor && refresh_hz != 0; divisor++) {
		const double target = static_cast<double>(refresh_hz) / divisor;
		if (std::abs(rate - target) <= target * kSnapTolerance) {
			rate = target;
			break;
		}
	}
	return std::clamp(rate, kMinRate, kMaxRate);
}

bool Controller::Attach(uint64_t address, std::string* message) {
	auto*  fps = reinterpret_cast<double*>(static_cast<uintptr_t>(address));
	auto*  dt  = reinterpret_cast<float*>(static_cast<uintptr_t>(address + 8));
	char   text[160];
	if (!LooksLikeFrameRateBlock(*fps, *dt)) {
		std::snprintf(text, sizeof(text), "0x%llx does not hold a frame rate (%g, %g), real-time speed off",
		              static_cast<unsigned long long>(address), *fps, static_cast<double>(*dt));
		*message = text;
		dead_    = true;
		return false;
	}
	fps_    = fps;
	dt_     = dt;
	micros_ = reinterpret_cast<uint64_t*>(static_cast<uintptr_t>(address + 16));
	std::snprintf(text, sizeof(text), "real-time step on @0x%llx (game rate %g)",
	              static_cast<unsigned long long>(address), *fps);
	*message = text;
	return true;
}

void Controller::OnFrame(uint64_t now, uint64_t frequency, uint32_t refresh_hz) {
	if (fps_ == nullptr || frequency == 0) {
		return;
	}
	if (last_ != 0 && now > last_) {
		const double seconds = static_cast<double>(now - last_) / static_cast<double>(frequency);
		if (seconds <= kMaxGapSeconds) {
			average_ = SmoothRate(average_, 1.0 / seconds);
		}
	}
	last_ = now;
	if (average_ == 0.0) {
		return;
	}
	const double rate = ChooseRate(average_, refresh_hz);
	if (std::abs(rate - *fps_) < kMinWriteChange) {
		return;
	}
	*fps_    = rate;
	*dt_     = static_cast<float>(1.0 / rate);
	*micros_ = static_cast<uint64_t>(1000000.0 / rate);
}

} // namespace Libs::VideoOut::GameStep
