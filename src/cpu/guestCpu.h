#ifndef KYTY_CPU_GUEST_CPU_H_
#define KYTY_CPU_GUEST_CPU_H_

// Arch-neutral interface to the guest x86-64 CPU.
//
// On ARM64 hosts guest code runs inside FEXCore (binary translation) and this interface is the only
// way native code enters or leaves it. Native HLE functions are reached from guest code through
// x86 trap stubs (MakeHleStub) that the translator forwards to the registered HleThunk.
//
// This header must stay free of FEX and fmt includes: it is consumed by code that also uses Kyty's
// own fmt copy, while the FEX implementation is built against a separately namespaced fmt.

#include "loader/guestAbi.h"

#include <climits>
#include <cstddef>
#include <cstdint>
#include <span>

namespace Cpu::GuestCpu {

using HleThunk = Loader::GuestAbi::HleThunk;

// Host-first SIGSEGV hook. Runs before the translator's own handling; return true to claim the
// fault (the faulting guest instruction is then retried), false to pass it on. The translator treats
// unclaimed write faults in the guest code window as self-modifying code and unprotects the page, so
// a host that write-protects guest memory (GPU write tracking) must claim its faults here.
using HostFaultHandler = bool (*)(uintptr_t fault_address, bool is_write);

// Diagnostic watchpoint hook (loader/guestWatch.h): runs before HostFaultHandler with the raw host
// signal context, so it can recover the guest RIP through CaptureFaultingGuestRegisters. Must be
// async-signal-safe. Only one hook is kept; installing it also installs the host SIGSEGV hook.
using WatchFaultHook = bool (*)(uintptr_t fault_address, bool is_write, void* host_signal_context);
void RegisterWatchFaultHook(WatchFaultHook hook);

// Largest number of integer arguments CallGuest passes in registers (RDI, RSI, RDX, RCX, R8, R9).
inline constexpr size_t kMaxCallArgs = 6;

// Brings up the translator once per process. Safe to call repeatedly. Returns false on failure.
bool Init();

// Binds the calling host thread to a guest thread context whose default guest stack ends at
// guest_stack_top. Must be paired with DetachCurrentThread on the same host thread.
bool AttachCurrentThread(uint64_t guest_stack_top);
void DetachCurrentThread();
bool IsCurrentThreadAttached();

// Sets the guest FS base of the innermost guest context on the calling thread.
void SetGuestFsBase(uint64_t base);

// Runs guest code at entry to its return on the calling thread and returns RAX. Integer arguments go
// to RDI..R9. Uses the attached thread's stack, or, when called from inside an HLE thunk, the guest
// stack below the interrupted guest RSP.
uint64_t CallGuest(uint64_t entry, std::span<const uint64_t> int_args);

// As CallGuest, but on an explicit guest stack (e.g. a main-entry or pthread stack).
uint64_t CallGuestOnStack(uint64_t stack_top, uint64_t entry, std::span<const uint64_t> int_args);

// Copies code into fresh executable guest-visible memory and returns its address.
uint64_t AllocateGuestCode(std::span<const uint8_t> code);

// Returns the guest address of a stub that, when called with SysV arguments, traps into the
// translator and runs the HleThunk registered for id (see RegisterHle). Ids must be < 2^31.
uint64_t MakeHleStub(uint32_t id);

// Registers the thunk for id. Re-registering an id replaces the previous thunk.
void RegisterHle(uint32_t id, HleThunk thunk);

// Ids below kFirstDynamicHleId are for fixed, hand-chosen registrations. AllocateHleId hands out ids
// from kFirstDynamicHleId upward, for traps created at run time (one per host function a guest sees).
inline constexpr uint32_t kFirstDynamicHleId = 64;
uint32_t AllocateHleId();

// Id of the trap whose thunk is running on the calling thread, or kNoHleId outside a thunk.
inline constexpr uint32_t kNoHleId = UINT32_MAX;
uint32_t CurrentHleId();


// Guest integer register file, indexed in x86 encoding order (RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI,
// R8..R15).
struct GuestRegisters {
	enum : uint32_t { kRax = 0, kRcx, kRdx, kRbx, kRsp, kRbp, kRsi, kRdi, kR8, kR9, kR10, kR11, kR12, kR13, kR14, kR15 };
	uint64_t gpr[16] {};
	uint64_t rip     = 0;
	uint64_t fs_base = 0;
};

// Captures, from inside an HLE thunk, the guest state of the caller of the trapped import: the trap
// stub's own frame (id slot and return address) is unwound, so RIP is the guest return address and RSP
// the caller's stack pointer after the call returns. Returns false outside a thunk.
bool CaptureTrappedGuestRegisters(GuestRegisters* out);

// From a host signal handler running on the faulting thread: when the faulting host PC lies in this
// thread's translated guest code, fills out with the guest state at the faulting x86 instruction
// (RIP reconstructed from the host PC, integer registers read from the signal context) and returns
// true. Returns false for a fault in host code or on a thread the translator does not run.
bool CaptureFaultingGuestRegisters(void* host_signal_context, GuestRegisters* out);

// Finishes the trapped import in another guest context: when the thunk returns, guest execution
// continues at regs.rip with RSP = regs.rsp and the other integer registers taken from regs, except
// RAX, which still receives the thunk's return value. fs_base is ignored. The host stack is not
// involved, so a thunk can switch guest contexts (fibers) and still unwind normally. Writes the
// return address to [regs.rsp - 8], a slot the guest ABI already treats as clobbered by a call.
// Returns false outside a thunk.
bool RedirectTrappedGuest(const GuestRegisters& regs);

// Guest code cannot be interrupted at an arbitrary instruction from the host. Host events aimed at a
// guest thread (emulated guest signals) are instead delivered at safe points; the return of every HLE
// thunk is one. The hook runs on the trapping thread after the thunk, still inside the trap, so it may
// call CallGuest and CaptureTrappedGuestRegisters. It must be cheap when there is nothing to deliver.
// Only one hook is kept; later calls replace it.
using SafePointHook = void (*)();
void RegisterSafePointHook(SafePointHook hook);

// Folds every guest memory access of code compiled from now on with `mask` (guest address A is
// accessed at A & mask) and drops all compiled code so it is recompiled that way. See
// kernel/addressFold.h. Idempotent for the same mask.
void EnableAddressFold(uint64_t mask);

// Installs the process-wide host SIGSEGV hook. Only one handler is kept; later calls replace it.
void RegisterHostFaultHandler(HostFaultHandler handler);

// Tells the translator that [base, base + size) may hold guest code. FEX only decodes addresses
// its VMA table knows about, and Kyty maps guest memory with host mmap (bypassing FEX's syscall
// layer), so the guest address window is registered once. This is bookkeeping only: it maps
// nothing and does not change host page protections.
void RegisterGuestCodeRange(uint64_t base, uint64_t size);

} // namespace Cpu::GuestCpu

#endif /* KYTY_CPU_GUEST_CPU_H_ */
