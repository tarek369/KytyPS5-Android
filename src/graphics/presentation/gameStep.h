#ifndef KYTY_GRAPHICS_PRESENTATION_GAME_STEP_H_
#define KYTY_GRAPHICS_PRESENTATION_GAME_STEP_H_

// Real-time game speed for Astro Bot (KYTY_GAME_SPEED=1). The game advances a fixed 1/FrameRate per
// frame from one global (f64 frame rate, f32 1/rate, u64 microseconds per frame), so below 60 FPS
// it plays in slow motion (30 FPS = half speed). Each presented frame writes the measured frame
// rate there, clamped to 20..120, and the game then steps by the real frame time.
// Ported from AstroHybrid (github.com/imnotsharingmyname/pcportastrobot, patch 0009). The block is
// located by the loader (Loader::GamePatch::LocateGameStep). Dependency-free for host tests.

#include <cstdint>
#include <string>

namespace Libs::VideoOut::GameStep {

constexpr double kMinRate        = 20.0;
constexpr double kMaxRate        = 120.0;
constexpr double kSmoothing      = 0.2;   // weight of the newest frame in the average
constexpr double kSnapTolerance  = 0.04;  // within 4% of refresh/k the rate is taken as exactly refresh/k
constexpr double kMinWriteChange = 0.25;  // do not rewrite the block for smaller changes
constexpr double kMaxGapSeconds  = 0.25;  // longer gaps (pause, loading) are not a frame rate
constexpr uint32_t kMaxSnapDivisor = 4;

// The block must still look like one: a frame rate with its reciprocal beside it.
bool LooksLikeFrameRateBlock(double fps, float dt);

// Exponential average of the instantaneous rate; [average] 0 = no value yet.
double SmoothRate(double average, double instant);

// The rate to write: [average] snapped to refresh/k (k = 1..4) when within 4%, clamped to 20..120.
double ChooseRate(double average, uint32_t refresh_hz);

class Controller {
public:
	// Starts using the block at [address]; false (and [message] says why) when it holds no frame rate.
	bool Attach(uint64_t address, std::string* message);
	bool Attached() const { return fps_ != nullptr; }
	bool Dead() const { return dead_; }

	// One presented frame at counter value [now] ([frequency] counts per second).
	void OnFrame(uint64_t now, uint64_t frequency, uint32_t refresh_hz);

private:
	double*   fps_    = nullptr;
	float*    dt_     = nullptr;
	uint64_t* micros_ = nullptr;
	bool      dead_   = false;
	double    average_ = 0.0;
	uint64_t  last_    = 0;
};

} // namespace Libs::VideoOut::GameStep

#endif // KYTY_GRAPHICS_PRESENTATION_GAME_STEP_H_
