#ifndef KYTY_LOADER_GUEST_WATCH_H_
#define KYTY_LOADER_GUEST_WATCH_H_

// Opt-in guest data watchpoint (ARM64 / FEX builds only): finds the guest code that reads or writes
// a guest address range. The host pages behind the range are made PROT_NONE; the SIGSEGV hook
// (cpu/guestCpu.h RegisterWatchFaultHook) records the faulting guest RIP, return addresses and
// argument registers, opens the page so the instruction completes, and a background thread closes
// it again after a short jittered delay. Accesses by other threads inside that window are missed, so
// it samples rather than traces. A hit cap disarms everything.
//
// Live-knob commands (files/_live.txt, KYTY_LIVE_KNOBS=1; see liveKnobs.h):
//   watch=<hexaddr> <hexlen> [max=<hexevents>]
//   watchsig=<hexpattern, ?? any> off=<+-hexoffset> len=<hexlen> [lo=hex] [hi=hex] [hits=hex]
//            [max=<hexevents>] [every=<seconds>]    (arm [match+off, +len) of every heap match;
//            with every=N the scan repeats so copies built later are armed too)
//   watchoff
//   watchstat

#include <cstdint>
#include <string_view>

namespace Loader::GuestWatch {

// Async-signal-safe. True when the fault was on an armed page (the page is reopened, the faulting
// instruction retries).
bool HandleFault(uint64_t fault_address, bool is_write, void* host_signal_context) noexcept;

// True for the keys above. Runs the command on a worker thread.
bool IsWatchCommand(std::string_view key);
bool RunCommandAsync(std::string_view key, std::string_view value);

} // namespace Loader::GuestWatch

#endif
