# Research: ps5lift (AOT guest code) and AnyPS5 HLE libraries vs ours

_Written 2026-11-28 from public sources only (no device, no edits to the emulator). Covers ROADMAP items 7 and 8.
Clones live in the session scratchpad; commit ids below are the ones read._

Two things in item 7 are easy to conflate, so up front:

- **ps5lift** (oberonlift, `github.com/oberonlift/AnyPS5`, branches `ps5lift` 2026-11-01 and `macos-native` 79f47ccc
  2026-11-06). C++/LLVM/Zydis static recompiler. PRs #15798-#15807 on boykopovar/AnyPS5, closed 2026-11-08/09 by
  maintainers: the stated reason is that ARM/lifting is not the project's focus (performance and stable Linux/Windows
  first); the #15807 close note also cites its dependency on closed PRs, +24k lines conflicting with `main`, failing
  Conventions and mixed topics. This is the one worth evaluating.
- **#5021 / #1835** (yabanana, `yabanana/AnyPS5` branches `feature/aot-cli-providers`, `feature/native-arm64-aot-compiler`).
  A different, Python+Capstone compiler. The author closed #5021 on 2026-11-12: about 20 ARM64 instructions per x86
  instruction, a `seq_cst` atomic on every guest access, whole guest state written back and reloaded on every call;
  57.5 s of process CPU on DOOM against 50.6 s for Rosetta. **The "DOOM runs as ARM64 AOT, 0 unsupported, 1,443
  functions" numbers are yabanana running DOOM through ps5lift's `macos-native` branch, not through #5021's compiler.**

Everything under Part A below is about ps5lift.

---

## Part A. ps5lift

### A1. What it is

Pipeline (docs `PS5LIFT_DESIGN.md`, `PS5LIFT.md`):

```
eboot.bin + sce_module/*.prx (decrypted SELF)
 -> AnyPS5 unwrap_self.py -> ELF
 -> AnyPS5 relinker (SCE dynamic tables -> Linux ELF, NID-named imports, --linux-fixed-base 0xFC00000000)
 -> GuestImage (AnyPS5 ElfReader): segments, PT_TLS, relocations applied STATICALLY at lift time, eh_frame starts
 -> Discovery (Zydis recursive descent + lea/reloc-target seeds + jump-table recovery)
 -> Lifter: one LLVM function per guest function, void guest_<addr>(Ps5LiftState*), parts of ~50k instructions,
    compiled in parallel; output is one static .a
 -> link with runtime + generated import bridges + native AnyPS5 libraries
```

Size (from the `ps5lift` branch, 2026-11-01): `Lifter.cpp` 3,773 lines, `Discovery.cpp` 814, `GuestImage.cpp` 482, runtime about 2,000 (X87 802, Runtime 593),
bridge generator 523 lines of Python on libclang. Single author, AI-assisted (commit trailers).

**Runtime model**

| Topic | What it does |
|---|---|
| Guest memory | Identity mapped on Linux (guest pointer == host pointer, one load/store per access). `macos-native` adds a constant offset B (64 TiB) added at every guest-to-host pointer conversion (`inttoptr(add g, B)`), code addresses stay guest addresses. |
| Registers | `Ps5LiftState` holds 16 GPRs, flags as bytes, FS/GS base, MXCSR, 16x256-bit vregs, x87. Each function caches the registers it names in allocas, spills to state before every call/ret/dispatch, reloads after. Status flags do not cross calls (SysV), only DF. |
| Direct calls | host calls to `guest_<addr>`; tail jumps are `musttail`. |
| Indirect calls | `ps5lift_dispatch`: lookup of the guest address in the function table. The `ps5lift` branch binary-searches a sorted array (about 20 dependent loads for a title); `macos-native` already has the hash table (`FunctionsByAddress.Build`, also on branch `dispatch-hash`). A miss **stops the program** with the address. |
| Stack | real guest stack in guest memory (`call` pushes, `ret` pops) plus nested host frames (512 MiB host stack per guest thread). |
| TLS / FS | static TLS block per image laid out as x86-64 does; `fs:0` thread pointer; TLS relocations resolved at lift time; runtime defines `__tls_get_addr`. |
| Imports | each import is a synthetic address -> `ps5lift_import_<NID>(Ps5LiftState*)`; generated bridges unpack SysV registers/stack and call the native AnyPS5 function by its C prototype. |
| Callbacks (native -> guest) | 256 pre-built thunks per signature; or a SIGSEGV/SIGBUS trampoline for pointers native code reads out of guest structs (one signal per call). |
| Exceptions | landing pads are resume points; `Unwinding` flag checked after every call. Guest C++ throw goes through AnyPS5's DWARF unwinder, or the title's own libc.prx libunwind (lifted) via a RSP-changed-at-`ret` check. `longjmp` the same way. |
| Self-modifying/JIT code | **not supported at all.** Design premise: "retail games cannot generate code at run time". Guest segments are mapped without execute; a fault on a non-function address stops the program. |
| x87 | Berkeley SoftFloat 80-bit per instruction (runtime call); transcendental ops (`fsin`...) unsupported. MMX aliasing implemented. |
| SSE/AVX | SSE through AVX2, FMA3, F16C, AES-NI, PCLMUL, SHA, SSE4.2 string ops, BMI1/2, SSE4a imm forms. `--float exact` (default) reproduces x86 NaN/min/max/convert bit for bit (a 17-vs-7 instruction penalty in a vector loop); `--float fast` drops it. **Unsupported:** AVX-512 (never selected when `cpuid` answers Zen 2), gathers, `maskmov*`, `rcl/rcr`, `pushf/popf`, `xsave/xrstor`, `syscall`, far control transfers. |
| Memory ordering | `--memory tso` (default): acquire loads (`LDAPR`), release stores, LSE atomics for locked ops, alignment test on every ordered access wider than a byte (unaligned -> plain + `DMB`). `--memory relaxed`: plain, only correct for single-threaded guests. On `macos-native` (not on `ps5lift`) accesses through `rsp`/`rbp` of non-escaping frames and loads from read-only segments are plain. Vector accesses wider than 64 bits are **not** ordered. |
| cpuid | answers as Zen 2 (4700S signature), max leaf 0xd. |
| Fibers | host stack per fiber (assembly switch). **Resuming a fiber on a different thread than the one that started it is unimplemented and stops the program.** `getcontext/setcontext/swapcontext` not implemented. |

**Linking to AnyPS5 libraries:** the AnyPS5 tree is built with `ANYPS5_GUEST_LIFTED` (368 libraries compile for aarch64);
the lifted program links the runtime as a shared library which the AnyPS5 libs call (`GuestCpu*`). 1,532 of libc's
exports get bridges (27 skipped: C++ classes by value, complex). Not applicable to us except as a reference for the
bridge ABI, because our HLE already has a `CallFrame` marshalling layer (see A3).

### A2. Results, maturity, licence

| Item | Value | Source |
|---|---|---|
| EVO Player (homebrew, 47 MB exe) | lifts, runs to its home screen at 60 fps on GB10 (aarch64 Linux) and natively on M4. 59,046 functions, 5.5M instructions, 1,618 jump tables; lift 2 m 24 s on 20-core GB10 (7 m 14 s, 13.4 GB RSS on an M4 with LLVM 23). | `NEXT.md`, `MACOS.md` |
| Unreal title A/B (static counts only) | 645,447 / 630,588 functions, 2.2M / 1.76M direct, 297k / 190k indirect call sites. Lift time "about 11 minutes and 13 GB on the GB10". | `OPTIMIZATIONS.md` |
| Retail games | "lift, link and start, but none is playable yet" (oberonlift, 2026-11-04). Nothing newer is public. | #1835 comment |
| DOOM PPSA99666 (lowbit/ps5-doom v1.1.1, public) | by **yabanana**, 2026-11-12, M5 Max, `macos-native` 79f47ccc: 104/104 ctest; 0 unsupported instructions, 1,443 functions, 121,521 instructions, 87 jump tables; lift 7-9 s; `-timedemo demo3` to the end with the expected 2,134 gametics. Whole-process CPU, median of 3: **ps5lift tso 31.0 s, relaxed 24.8 s, Rosetta 50.6 s**, #5021 57.5 s. 6.8 ARM64 instructions per x86 instruction. DOOM uses the CPU scaler (no AGC). | #1835 comment |
| Bench kernels, GB10, `ps5lift` branch (before the hash and ordering work) | lifted relaxed within about 20% of native; TSO costs 1.0x (chase) to 2.6x (heap sort, store-heavy). | `OPTIMIZATIONS.md` |
| Call boundary, M5 Max, `macos-native` (hash dispatch and the ordering exemptions already in) | `dispatch` kernel (65,536 functions called through a table) 2.8x native; a native body behind the state-passing call boundary 2.6-4.5x. | yabanana, #1835 |
| Tests | about 69-104 ctest cases, fixtures at -O0..-O3, qemu/native comparison against x86 output; AnyPS5's libc tests (7 programs). | docs |
| Licence | GPL-2.0 only (`ps5lift/LICENSE`), same as AnyPS5 and compatible with our tree's GPL-2 `LICENSE` (our SPDX headers from shadPS4 are GPL-2.0-or-later, which is fine inside a GPL-2.0-only combination). Deps: Zydis (MIT), SoftFloat (BSD), LLVM (Apache-2.0 + LLVM exception, lifter only, not shipped). | repo |
| Maturity / bus factor | One person. The `oberonlift` account has a single repo (the AnyPS5 fork), last push 2026-11-07, upstream declined. yabanana asked on 2026-11-12 whether it continues, whether contributions are welcome, and where; no public reply as of 2026-11-28. Adopting it means vendoring a fork. |  |

Things that are **unknown**: any retail-title speed number, any Android/bionic run, any comparison against FEX
(every public comparison is against Rosetta, which has hardware TSO on Apple silicon, so it is not a FEX proxy).

### A3. Plugging into our emulator instead of FEX for a game's own code

Our current seam (`src/cpu/guestCpu.h`, `guestCpuFex*.cpp`, `loader/guestAbi.h`):

- HLE function reached by an x86 stub (`MakeHleStub`: 20 bytes, `syscall 400`) -> `HleSyscall` -> `HleThunk(CallFrame&)`.
  `CallFrame` exposes `IntArg(0..5)`, `VecArg(0..7)`, `StackArg(i)`, `SetIntReturn/2`, `SetVecReturn`.
- Host -> guest: `CallGuest(entry, int_args)`, `CallGuestOnStack`, plus `AllocateGuestCode`, `RedirectTrappedGuest`
  (fiber/context switch without host stack), `CaptureTrappedGuestRegisters`, `CaptureFaultingGuestRegisters`,
  `RegisterHostFaultHandler` (GPU write tracking via SIGSEGV), `EnableAddressFold`, safe-point hook.

**Interface needed (a new `guestCpuLifted.cpp` implementing the same `Cpu::GuestCpu` API):**

1. `LiftedCallFrame : CallFrame` reading `Ps5LiftState` (`rdi,rsi,rdx,rcx,r8,r9`, `xmm0-7`, stack at `[rsp+8+8i]`) and
   writing `rax/rdx/xmm0`. ps5lift's `ps5lift_import_<NID>(Ps5LiftState*)` hook is exactly this shape, so
   **`generate_bridges.py` and the AnyPS5 libraries are not needed**: the lifter emits the import by NID, the runtime
   resolves the NID in our `SymbolDatabase` to the existing `HleThunk`. Expect HLE calls to get cheaper (no FEX
   syscall trap round trip), which matters for HLE-call-storm titles (UE5 polling noted in STATUS).
2. One address space of callable guest addresses. Keep the x86 stubs (`MakeHleStub`) as the address handed to the
   guest (function pointers, `dlsym` results, import slots filled by our runtime linker), and make dispatch check
   "is this a registered stub?" before the lifted-function table. That makes the same function pointers valid for
   lifted code, FEX code and HLE (ps5lift's own `dlsym` returns an uncallable host address, a listed gap).
3. Backend functions: `Init` (load the lifted function table and image descriptors instead of FEX bring-up),
   `AttachCurrentThread` (allocate a `Ps5LiftState` and a host stack per guest thread), `CallGuest*` (set state,
   `ps5lift_dispatch`), `SetGuestFsBase` (state FS base), `AllocateGuestCode` for stubs (data only, never lifted).
4. Fault chain: our `HostFaultHandler` first (it retries the access, which native code does naturally), then ps5lift's
   native-call trampoline handler. Handler order and SIGBUS from misaligned `LDAPR/STLR` need care.
5. Lift-time inputs from **our loader, not AnyPS5's relinker**: ps5lift bakes relocations, TLS offsets and the image
   base in at lift time, so the lift must use the exact addresses our runtime linker will use. See breakage list.

**What breaks or needs work**

| Area | Problem | Fix / cost |
|---|---|---|
| Base address | ps5lift links at 1008 GiB (`0xFC00000000`). Our ARM64 usable top is `0x7F00000000` (39-bit VA); modules sit at `0x800000000/0x900000000`. | Lift at our loader's addresses. Needs our loader to place every module deterministically (`runtimeLinker.cpp` starts from a fixed `g_desired_base_addr = SYSTEM_RESERVED + CODE_BASE_OFFSET`; whether every later module and `sceKernelLoadStartModule` load is deterministic needs checking). Image base is a lifter input; PS5 code is PIC so this is feasible. Small. |
| Address fold | UE5 titles: guest accesses in `[2^39, 2^40)` fold to `A & (2^39-1)`; FEX does it via `fex-addressfold.patch` on every access. ps5lift has no such mode; `macos-native`'s constant-offset conversion is the nearest hook. | Add `--address-fold` to the lifter: about 3 instructions per access (`lsr`/`cmp`/`and`+`csel`), only for titles that reach the domain. Medium (about 1 week incl. testing); a risk for the UE5 speed claim. |
| Load-time code patches | `guestInstructionPatcher.cpp` (extrq/insertq/rdpid/clwb/rsqrt trampolines, 1,797 lines), `gamePatch.cpp`, `astroPatches.cpp` patch code bytes after load. They never reach already-lifted code. | extrq/insertq/rdpid/clwb are lifted natively, so that patcher is not needed. Code-byte game patches must be applied **before** lift (patch the image the lifter reads); data patches (Astro `perf720` rodata tables) still work since data is read from memory. Per-title patch set becomes part of the lift key. |
| Fibers | Our fibers (`libKernel.cpp`, around line 2623-2670) switch guest context through `RedirectTrappedGuest`, so the host stack is not involved. Lifted frames live on the host stack, so a guest stack switch cannot be followed (ps5lift: "a guest context switch to another stack stops the program"). ps5lift's cross-thread fiber resume is unimplemented, and job-system titles resume fibers on any worker. | Per-fiber host stacks (AnyPS5 libSceFiber assembly is the reference) plus per-fiber `Ps5LiftState`. **Blocker for fiber-based engines** until cross-thread resume exists. Large (2-3 weeks, partly new design). Same for `libUlt` user threads. |
| Dispatch miss / unsupported instruction | ps5lift stops the program. Function pointers handed to HLE (thread entries, callbacks) and anything discovery misses end up here. | **Decision: keep FEX as the fallback; do not plan all-or-nothing.** The original x86 bytes remain in identity-mapped memory, so on a miss the runtime can run `CallGuest` in FEX on the same thread with state copied (GPRs, flags, xmm, fs). FEX code calling lifted functions simply executes the original bytes (slow but correct). Functions containing unsupported instructions are excluded from the lift and reached the same way. Costs state sync both ways, a thread attach for both engines, and cross-engine exceptions/`longjmp` do not work (document as unsupported). This roughly doubles Phase 2-3 effort but removes the all-or-nothing risk. |
| Self-modifying / JIT code | Not supported by ps5lift. Our FEX build already sets `SMCCHECKS=none` and only writes stubs before they execute, which is evidence that the titles we run do not self-modify. Retail PS5 titles cannot create executable memory without a special entitlement. | Low risk; JIT regions would use the FEX fallback. |
| Function pointers given to HLE | e.g. `scePthreadCreate` entry, Ult/fiber entries, audio callbacks: addresses must be function starts known to the lifter. | Seed discovery with relocation targets (ps5lift does) and record dispatch misses; fallback to FEX covers the remainder. |
| Exceptions / `setjmp` | Works only when the unwinder is guest code (title's own `libc.prx`, which we already load as a guest module) or AnyPS5's unwinder. Our HLE libc has no `__cxa_throw`. | Titles with their own libc.prx lift fine; others need testing. |
| Debuggability | Guest RIP is gone inside lifted code (ps5lift stores the return address at each call only). Our `CaptureFaultingGuestRegisters` (host PC -> guest RIP) does not apply. | Symbol map per lift, crash trace from stored return addresses. Medium. |
| Per-title storage and distribution | Output is a translation of the copyrighted executable: it cannot be shipped or shared, every user must lift their own dump. UE-scale lift is 11 min and 13 GB on a 20-core machine; a tablet cannot do that. | A desktop "lift helper" (Mac or PC) producing a per-build-id `.so` pushed to the tablet, or on-device lift only for small titles. A UX and support cost, and the largest product risk. Code size for 600k functions is unmeasured (likely hundreds of MB; branch islands needed beyond 128 MiB). |
| Toolchain | Lifter needs LLVM 18+ (23 works), libclang only for bridges (not needed by us). Runtime must build with the NDK (bionic): `getauxval`, `MAP_FIXED_NOREPLACE`, `sched_getcpu`, `getrandom`, FPCR AH/FIZ access, `dc cvac`. Likely fine, unverified. Target CPU: Oryon (8 Elite) needs `+lse,+rcpc,+rcpc-immo` and no SVE; `--cpu oryon-1` if LLVM knows it. | Small. |
| Floating point | `--float exact` costs real instructions. Games rarely depend on NaN payloads. | Use `--float fast` for games, `exact` for tests. |

### A4. Expected speedup versus FEX (unmeasured, treat as a hypothesis)

FEX costs on our setup:

- **TSO:** our `EnableHardwareTsoIfAvailable` only uses hardware TSO when `prctl(PR_GET_MEM_MODEL)` works and
  `PR_SET_MEM_MODEL_TSO` succeeds (Apple-style kernels); I assume Android kernels lack it (unverified on the device).
  At our pinned FEX commit `5285020d`, `Config.json.in` has `TSOEnabled` default `true`, `VectorTSOEnabled` and
  `MemcpySetTSOEnabled` default `false`, `HalfBarrierTSOEnabled` default `true` (unaligned accesses back-patched to
  half barriers). Our tree sets none of these, so FEX should be emitting ordered accesses for scalar loads/stores;
  whether the tablet's FEX config files or environment override that is **unverified**. If it is on, ps5lift's
  `--memory tso` pays a comparable per-access ordering and is **not** a differentiator (note ps5lift also leaves vector
  accesses wider than 64 bits unordered, like FEX's default); if FEX were effectively unordered for us, `--memory tso`
  would be a per-access regression and only `relaxed` would compare. Check with a one-line log of the effective
  `TSOEnabled` in Phase 0. The remaining differentiators are the `macos-native` exemptions (private frames, read-only loads, about 25-40% of scalar memory
  operands in the Unreal and EVO titles go through `rsp`, `rbp` or RIP-relative addressing (static counts)) and `--memory relaxed` for single-thread code are.
- Block lookup/linking, flag materialisation, JIT compile stalls at first execution (large code, streaming), and
  per-HLE-call syscall trap overhead are removed or reduced by AOT.
- ps5lift's own costs: state spill/reload around calls (2.6-4.5x on tiny call-heavy bodies), dispatch 2.8x native on
  indirect calls, `--float exact` vector penalty, 6.8 instructions per x86 instruction on DOOM.

Public evidence: DOOM 31.0 s (tso) / 24.8 s (relaxed) vs Rosetta 50.6 s on one Mac. DOOM is a tight scalar software
renderer, the best case for an AOT lifter. Unreal and Unity code is dominated by virtual calls (UE title: 297k indirect
vs 2.2M direct call sites) which is exactly where ps5lift is weakest until prototype recovery lands (planned, not done).

My estimate: **1.2x to 2x on the time spent in guest code**, lower for call-heavy engine code, with a tail risk of no
win. The end-to-end gain is that multiplied by the share of frame time spent in guest code. Our docs contain **no
figure for that share**; the recent wins in STATUS/ROADMAP are GPU front-end (native ARM64 already), uploads and shader
work. If guest code is 25% of frame time, a 1.5x guest speedup is about 8% fps; the GPU-bound titles gain nothing.
This must be measured before any build effort (Phase 0).

### A5. Phased plan with effort (one engineer)

| Phase | Work | Effort | Exit criterion |
|---|---|---|---|
| 0. Measure | (a) simpleperf on the tablet during Vampire Survivors, Delivery Service, Astro, Commandos: share of cycles inside FEX translated code + FEX runtime (compile) vs native threads vs GPU wait. (b) the Mac lift-only run of Experiment 1. (c) optional microbench of Experiment 2. | 3-5 days | Go/no-go: proceed only if guest code is above about 40% of CPU-bound frame time on a title we care about, and the lift of that title has 0 or few unsupported instructions. |
| 1. Our-loader lift | Exporter in Kyty producing the lifter input (flat final-address image, relocations applied, imports by NID, TLS offsets, `.eh_frame`) or a Kyty `GuestImage` frontend in ps5lift; lift the title at our addresses with game patches applied. | 1-2 weeks | Lifts Vampire-sized title; coverage report: every call target Kyty/FEX observed at run time is in the function table. |
| 2. Backend | `guestCpuLifted.cpp`: runtime on NDK, `LiftedCallFrame`, stub dispatch, thread states, `CallGuest*`, fault chain, FS base, TLS agreement with our loader. | 3-4 weeks | Vampire Survivors boots and plays under lifted code with HLE through our thunks. |
| 3. FEX fallback + fold | Dispatch miss -> FEX with state sync; unsupported-instruction functions excluded; `--address-fold`; debug symbol map. | 3-4 weeks | UE5/Unity title boots with some functions in FEX; no functional regression vs FEX-only. |
| 4. Fibers/Ult | Per-fiber host stacks and states, cross-thread resume. | 2-3 weeks | A fiber-job-system title runs. |
| 5. Perf | take `macos-native` (it already has the hash dispatch and the private-frame/read-only ordering exemptions; dispatch is still 2.8x native), SysV prototype recovery for leaf and hot functions (planned upstream, not done), PGO. | 4-8 weeks, open ended | A/B against FEX on the chosen title with same GPU clock step. |

Total to a first playable lifted title: about 10-14 weeks, high risk, plus an ongoing fork-maintenance cost (single
upstream author, no public home). **Recommendation: do Phase 0 only now (about one week); decide after the numbers.**

### A6. First experiment on a Mac (nothing here needs the device)

Use branch `macos-native` at `79f47ccc66` (the one yabanana verified), not `ps5lift`: `ps5lift` says lifted code runs
on Linux only and lacks the Mac runtime. Also note yabanana's two local fixes: `DepthSurface.cpp:1624` calls an
`OwnedImage::Allocate` signature that no longer exists at that head (fixed on current AnyPS5 `main`), and `Main.cpp`
passes only `eboot.bin` as `argv` (he read extra arguments from an environment variable).

Experiment 1: lift only (Vampire Survivors, PPSA21703, or any dump you have)

1. `git clone -b macos-native https://github.com/oberonlift/AnyPS5`; `brew install llvm lld cmake ninja`;
   `git submodule update --init --recursive 3rdparty/zydis 3rdparty/softfloat` (relinker needs its own submodules).
2. Build the lifter and AnyPS5's relinker only (relinker-only configuration, `ANYPS5_RELINKER_ONLY=ON`, already
   supported on Apple silicon); the lifter itself needs LLVM and Zydis only.
3. Inputs: the title's extracted `app0` directory containing a **decrypted** `eboot.bin` and `sce_module/*.prx`, the
   same class of dump our loader takes. `tools/ps5lift.py prepare` (or `game` for the full pipeline) runs
   `unwrap_self.py` and the relinker with `--linux-fixed-base 0xFC00000000`; the title's imports not covered by
   AnyPS5's libraries are listed in `audit.json` (ignore, we only need the lift).
4. `ps5lift out/app.elf -o guest.a --triple aarch64-unknown-linux-gnu --cpu <oryon-1 or generic+lse,rcpc> --float fast --memory tso`.
5. Record: lift time and RSS (expect 7-9 s for DOOM-sized, about 7 min and 13 GB for EVO-Player-sized on an M4, 11 min
   for UE-sized), functions, instructions, jump tables, **the list of unsupported instructions**, `.a` size.
6. Coverage check: add a debug env var to our FEX backend that logs the guest entry of every `CallGuest`, every
   callback target and every indirect-call target seen (or use FEX block entry dumps), then check the set is a subset of
   the lifter's function table. Anything missing shows how often the fallback would fire.

Experiment 2 (device, optional, 2 days): same freestanding x86-64 kernel (use `bench.c` from `macos-native`) run (a)
as raw bytes through `src/cpu/guestCpuSelfTest.cpp` under FEX and (b) lifted with the NDK-built runtime. Gives a FEX vs
ps5lift number on the real CPU for scalar, memory and call-heavy kernels without any HLE.

Sanity run on the Mac (optional): DOOM PPSA99666 from lowbit/ps5-doom v1.1.1 reproduces yabanana's setup and validates
the toolchain before spending time on a retail dump.

---

## Part B. AnyPS5 HLE libraries vs ours

Method: AnyPS5 export names (`APS5_VABI` functions, `_nid_*` suffixes stripped) hashed to NIDs
(SHA-1 of name + PS4 salt, first 8 bytes reversed, base64 with `/`->`-`) and compared with the NIDs in our `LIB_FUNC`
tables; then read both implementations and AnyPS5's `docs/dev/debt/*.md`, which tie behaviours to title ids.
Raw diff lists contain internals, `Unknown_` placeholders and exports AnyPS5 itself only throws on; those are
filtered out below. AnyPS5 clone: `67d64e4` (2026-11-29). AnyPS5's NGS2/AJM/SaveData real code lives in the
`*.native` library directories (`libSceNgs2.native` 25.9k lines incl. tests, `libSceAjm.native`, `libSceSaveData.native`).
Note: AnyPS5's NpTrophy2 cites **KytyPS5** as its reference, so ours is the original there.

Unresolved imports in our loader return 0 silently (`UnresolvedImportThunk`), so a missing export does not crash;
games continue with a fake success. That is what makes some of the gaps below hard to notice.

### B0. Step 0 for Part B: audit our own titles before porting anything

Evidence below is graded by whether a **PS5** title is behind it. Several AnyPS5 implementations are PS4-era
(tagged "(PS4)" in its debt files) or rest on one title. Before porting, grep the `Unresolved import stub called: <NID>`
lines in `files/_kyty.txt` (the loader logs up to 1024 per run) for the four titles we run, and the import tables of
any other dump at hand, and rank by what is actually imported. Also check for `app0/sce_sys/trophy/*.trp` (v1) versus
`app0/sce_sys/trophy2/*.ucp` (v2). I could not do this here (no dumps, no logs in the repo).

### B1. Trophies (the ask)

| Piece | Ours | AnyPS5 | Gap | PS5-title evidence |
|---|---|---|---|---|
| `libSceNpUniversalDataSystem` stat rules that unlock `.ucp` trophies | direct unsigned `latest` stats only (`common/trophies.cpp:332-337`) | `latest` and `max`; int32 and unsigned; `$._prop` JSON-path inputs; `>` filter conditions (the only comparator in the `udsNN.ucp` files of 116 titles). Borderlands 4 (PPSA01494) via `max` of `$._trophy_progress`; Demon's Souls (PPSA01341) and Horizon Call of the Mountain (PPSA05666) feed their trophies from `DsCollection`-style rules through a `> -1` / `> 0` filter. The `count` and `collection` **aggregations** are still unsupported in AnyPS5 (PPSA12544; 3,082 trophies in 94 titles name such a stat). | trophies for those titles never progress or unlock in ours | **Yes, three PS5 titles** |
| `libSceNpTrophy2` | 15 exports plus our store/toasts | same layout (it cites KytyPS5 as the source); adds `GetRewardIcon`, `ShowTrophyList`, `UnregisterUnlockCallback` as OK stubs | 3 trivial stubs | PPSA15552 (`ShowTrophyList`) |
| `libSceNpTrophy` v1 (`CreateContext/Handle`, `RegisterContext`, `UnlockTrophy`, `GetTrophyUnlockState`, `GetGameInfo`, `GetTrophyInfo`, icons) | **absent**: calls return 0 and do nothing | implemented (1,201 lines), reads `sce_sys/trophy/trophyNN.trp`, `TROPCONF.ESFM` is encrypted so it only counts icons | no trophies for any title that uses v1 | **None found.** AnyPS5's debt file names no PPSA title and tags every implemented call "(PS4)". Unverified for PS5 titles; our PS5 path is `trophy2/*.ucp` + UDS. |

### B2. Ranked port list (PS5-title evidence first, then effort)

| # | Port | PS5 title evidence | Effort |
|---|---|---|---|
| 1 | **UDS stat model**: `max` aggregation, signed stats, `$.path` inputs, `>` filter; plus the 3 Trophy2 stubs. Reference: AnyPS5 `libSceNpTrophy2/src/TrophyPackage.cpp` (680 lines). | PPSA01494, PPSA01341, PPSA05666, PPSA15552 | 2-3 days |
| 2 | **NGS2 sampler formats**: PCM u8/s24/s32/float/double (types 0x11, 0x14, 0x16, 0x18, 0x1a) and **VAG**. Ours hits `EXIT_NOT_IMPLEMENTED(format.waveform_type != 0x12)` and only parses s16 PCM and ATRAC9 (0x40); output only 0x12/0x18. AnyPS5 `Pcm.cpp` is 49 lines, `Vag.cpp` 107. A hard exit is worse than a silent miss. | PPSA36591 (VAG), PPSA04867, PPSA21402, PPSA14408 (block flags/streaming), PPSA01880, PPSA03311 | 3-5 days |
| 3 | **NGS2 missing exports**: `SystemRunCommands`, `RackRunCommands`, `SystemSetSampleRate`, `System/Rack Set/GetUserData`, `SystemEnumHandles/EnumRackHandles/QueryInfo`, `RackQueryInfo`, `VoiceGetOwner/GetMatrixInfo`, `ReportRegisterHandler/Unregister` (AnyPS5 never fires them), `GetWaveformFrameInfo`, `ParseWaveformFile/User`, `CustomRackGetModuleInfo`, `JobSchedulerResetOption`. Ours exports 29 of about 63. | PPSA03747 (peak-meter handler, reverb with 2 in / 8 out), PPSA04540 (CPU-load handler), PPSA18216 | 3-4 days |
| 4 | **Ult completion** (ours: 23 exports): `Queue Pop/TryPush/Destroy`, `ConditionVariable*`, `ReaderWriterLock*`, `Mutex TryLock/Destroy`, `Ulthread Exit/Yield/GetSelf/TryJoin`, factories, `Get*Info`, `*OptParamInitialize`. Missing calls return 0, which hangs or corrupts job code. Interacts with the fiber work in A3. | One PS5 title in AnyPS5's notes (PPSA28061); confirm with B0 | 1-1.5 weeks |
| 5 | **AMM remap family**: `CommandBufferRemap`, `MultiMap`, `ModifyProtect`/`ModifyMtypeProtect`, PRT ops (`AllocatePaForPrt`, `MapAsPrt`, `RemapIntoPrt`, `UnmapToPrt`), their `Measure*` sizes, `CommandBufferWaitOnCounter` and the WaitOn measures (AnyPS5 implements them, `Export.cpp` around line 932). Ours has APR and AMM Map/Unmap/Direct only. PRT needs GPU page-table semantics (we have a PRT aperture constant only), so it pairs with the zero-copy item. | AMM users in AnyPS5 notes: Forspoken, Borderlands 4, Ghost of Tsushima, Astro Bot (constructors/destructors only); the remap/PRT callers are not named | 1-2 weeks |
| 6 | **SaveData surface**: ours covers `Initialize3`, `Mount3`, `Umount2`, `*Memory2`, `DirNameSearch(2/Ps4)`, `Backup`, icons, params. Missing: `Initialize/Initialize2`, `Mount/Mount2/Mount5`, `Umount`, v1 `Setup/Get/SetSaveDataMemory`, `IsMounted`, `GetMountedSaveDataCount`, `Check/Restore/DeleteBackupData`, `Cancel/Abort/GetProgress`. Failure mode is a silent "success" with no save. AnyPS5 `.native` is 2,991 lines vs our 1,354. | 8 title mentions in AnyPS5's debt file, which APIs they use not checked here; confirm with B0 | 1 week after B0 |
| 7 | **AJM buffer-style batch** (`sceAjmBatchStartBuffer`, `BatchJobControlBufferRa`, `JobRunBufferRa`, `JobRunSplitBufferRa`, `JobInlineBuffer`), `DecMp3ParseFrame`, `InstanceCodecType/GetSize/Extend/Switch`; multichannel AAC; AT9 vibration decode (haptics). Codec coverage is otherwise equal (MP3, AT9, M4AAC, Opus). | **PS4 evidence only** (the buffer builders were confirmed against a PS4 Wwise trace, CUSA12435). Low until B0 shows a PS5 title importing them. | 4-6 days (+2-3 each for AAC 5.1 and AT9 vibration) |
| 8 | Trophy v1 core (14 exports) on our `.ucp` store and toast path. | **Unverified for PS5 titles** (see B1); worth it only if B0 finds `.trp` dumps or v1 imports. Names and grades also need `TROPCONF.ESFM` decryption (AnyPS5 skips it). | 3-5 days (+3 for ESFM) |
| 9 | Fiber: parity (all 14 public exports, both `Run`/`Switch` NIDs). Missing only the non-underscore `sceFiberGetThreadFramePointerAddress` NID. | n/a | 0.5 day |

Not worth porting: NGS2 FFT, streams (placeholders upstream), Convolution/Reverb custom modules (AnyPS5 throws too),
`sceNpTrophy*System*`, `UDS Int*` (system-internal), AnyPS5's AJM `ioctl`/driver queries.

Licence for B: AnyPS5 is GPL-2.0-only, compatible with our tree; port with attribution and keep their SPDX/comments
where code is copied, otherwise reimplement from their documented behaviours (their debt files cite sources and titles).

---

## Combined ranking (value per effort)

1. B0 import audit of our titles (the existing `Unresolved import stub called:` log): half a day. Re-rank Part B with it.
2. A Phase 0 measurement (FEX share of CPU time, effective FEX `TSOEnabled`, Mac lift-only run): 3-5 days. Gate for all of Part A.
3. B1 UDS stat model (+ Trophy2 stubs): 2-3 days.
4. B2/B3 NGS2 formats then exports: about 1 week.
5. B4 Ult completion: 1-1.5 weeks.
6. B6 SaveData and B7 AJM buffers, only as far as B0 shows PS5 titles importing them.
7. B5 AMM remap/PRT: 1-2 weeks, together with the UE5 zero-copy item.
8. A Phases 1-5 (ps5lift as a backend with FEX fallback): 10-14 weeks, high risk, only if Phase 0 says guest code
   dominates a CPU-bound title.
