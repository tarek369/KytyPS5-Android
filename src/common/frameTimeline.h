#ifndef KYTY_COMMON_FRAMETIMELINE_H_
#define KYTY_COMMON_FRAMETIMELINE_H_

// KYTY_TIMELINE=<start_s>,<len_s> (diagnostics, with --perf-stats): records timestamped events of
// the frame pipeline (every timed wait of perfWaits.h, command buffer ends and vkQueueSubmit
// calls, GPU completion of each timeline tick, flip requests and presents) into a ring during the
// window [start, start+len) seconds after the first event, then dumps them once as "[tl]" lines
// (tools/timeline_report.py turns them into per-frame idle-gap statistics). Off: one relaxed load.

#include <atomic>
#include <cstdint>

namespace Common::FrameTimeline {

enum class Ev : uint8_t {
	Wait,         // a = PerfStats::Wait kind, dur = its length (event time = end)
	SubmitEnd,    // command buffer ended on the recording thread: a = draws+dispatches, b = tick
	QueueSubmit,  // vkQueueSubmit returned: b = tick, dur = time inside the call
	GpuDone,      // the timeline tracker saw tick b complete
	FlipRequest,  // guest sceVideoOutSubmitFlip
	PresentBegin, // flip queue starts presenting a guest frame
	PresentEnd,
	SwapPresent,  // vkQueuePresentKHR (every shown frame, generated ones too)
};

namespace Detail {
extern std::atomic<bool> g_on;
void                     RecordSlow(Ev kind, uint32_t a, uint64_t b, uint64_t dur_ns);
} // namespace Detail

inline void Record(Ev kind, uint32_t a = 0, uint64_t b = 0, uint64_t dur_ns = 0) {
	if (Detail::g_on.load(std::memory_order_relaxed)) {
		Detail::RecordSlow(kind, a, b, dur_ns);
	}
}

} // namespace Common::FrameTimeline

#endif
