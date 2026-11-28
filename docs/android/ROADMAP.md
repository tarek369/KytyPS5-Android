# KytyPS5 Android: roadmap / what's next

_Last updated: 2026-11-28._ Items are ordered by expected gain per effort. Anyone can pick one up; open an issue
saying which so work isn't duplicated.

## Done recently

- **GPU front-end threads:** spin handoffs plus prime-core placement give Astro Bot Performance mode +34%
  (15.2 → 20.4 fps). The sustained thermals of the prime-core placement over long sessions are still to be checked.

## Next

1. **Walk-worker memory lock: ported, measuring.** Upstream's lock-free backing page table (1b59ee62 and its
   series) is on `tarek369/crinoid`; the A/B on the tablet is next. Before starting any item here, check
   `git log upstream/main -- <files>` and the weekly "Upstream watch" issue: upstream may already have it.
2. **Performance mode toggle in the in-game menu.** Switch presets without going back to the launcher.
   Small and self-contained (Kotlin, `android/app/.../presets`).
3. **Zero-copy guest memory → Vulkan (Commandos / UE5).** UE5 spends its frame copying large guest buffers.
   - `VK_EXT_external_memory_host` is not in Turnip, and soft-dirty is not in the 6.6 kernel, so this needs
     either a Turnip patch or an import path via AHardwareBuffer/dma-buf.
   - Estimate 1.5–2 weeks. Without it UE5 games stay unplayable.
4. **Upstream round 2.** These upstream KytyPS5 commits conflict with our front-end, caches and shader changes and need porting:
   - **b5405794 and 4059179e:** colour-clear selection on the GPU and proven compute fills, which cut GPU→CPU readbacks.
   - **More shader work:** the remaining DPP/ALU instruction cuts and the DPP crash fix 9dcff95e.
   - **Later:** the bindless image-heap series and the shader "Profile" refactor.
   - **Note:** upstream 66f488a1 makes boolean options value-less, so the app's launch arguments must change with it.
5. **More games.** Each new title shows which fixes generalise. Please report the title ID, how far it gets,
   fps, and a log (`--printf-direction File`, `files/_kyty.txt`).
6. **Resolution patches for more titles.** This follows the Astro `perf720` method: find the render-size tables
   in rodata, ship a `--game-patch` JSON in a preset. See `android/app/src/main/assets/presets/PPSA21567/perf720/`.

7. **Native ARM64 game code via static recompilation (research).** `ps5lift` (oberonlift's AnyPS5 fork, PRs
   #15798-#15807 there, declined upstream as out of scope) lifts a PS5 executable and its modules from x86-64 to
   LLVM IR and compiles them ahead of time to aarch64, with no interpreter or JIT at run time; the original DOOM
   (PPSA99666) runs to the end of a timedemo. For us it would replace FEXCore for a game's own code while our HLE
   libraries stay native ARM64. First step: build it, lift Vampire Survivors or a small title, and compare CPU time
   with FEX. Risks: self-modifying/JIT code in games, indirect-call dispatch cost, per-title lift step.
8. **AnyPS5 HLE libraries for compatibility.** AnyPS5 (GPL-2.0-only, compatible) has fuller NGS2 audio, AJM codecs,
   APR/AMM command buffers and fibers; port pieces where a game hits a gap in ours. Running AnyPS5's converted
   x86 programs under Box64/FEX/Winlator was considered and rejected: every system library would run translated,
   where ours run native ARM64, and the 39-bit address limit still applies.

## int22 (Jetsku/KytyPS5) front-end review, 2026-11-28

Read against our code (the fork is 315 commits ahead of an older upstream; a wholesale port is not realistic):

- **Ported behind a switch:** record-state shadows (`KYTY_STATE_SHADOW`, default off) and per-phase draw
  timers (`draw:` in `[perf-wait]`). Measure first: `shadow:` shows how many pipeline, push-constant and
  vertex/index calls are redundant, `desc:` how many draws use push descriptors and how many writes they carry.
- **Not worth it here:** descriptor-set reuse (int22's own audit found no hit: every draw uploads a new SRT
  range), queued/coalesced submit (already ruled out), recorder/sequencer split (we already have front/record
  threads; Vulkan record is a few ms per frame), `drawPrep/` as a whole (tied to their sequencer; our walk jobs
  already carry a read-set and generation that `StillValid` checks).
- **Candidates, in order:** (1) binding plan on walk workers for the pure parts of `PrepareBindings`; the
  impure parts (image, view and buffer cache lookups) still have to stay ordered on the record thread, and
  `TextureDescMemo` already covers the descriptor translation, so only misses gain; (2) partial push
  descriptors (push only the per-draw buffers): Turnip copies the whole push set per push, so expect little;
  (3) a view memo in `RebindImages` (skip `FindTexture` while the resolve cache vouches); (4) a third
  pipeline stage that only issues Vulkan calls (int22's recorder), worth about the `d_emit` time.

## Known problems

- Astro Bot: blocky edges in Performance mode (half-rate RT edges); a sky stripe with the `kyty-a830 v4` driver
  (use mainline v32).
- Delivery Service: shadows look like simple blobs. That seems to be the game's own low-spec choice; an HLE trace
  showed no under-reporting.
- The tablet throttles after a few minutes of heavy load. Any A/B must compare runs at the same GPU clock step
  (the `[perf-probe]` line).

## Tried and ruled out (don't redo without new evidence)

- **Submit and barriers:** submit coalescing (Turnip v32 `vkQueueSubmit` blocks on the GPU), barrier narrowing,
  label forwarding.
- **Guest memory tracking:** fault windows > 64 KiB, ordered drains, "hot page" tracking (−17%), soft-dirty page
  tracking (not in the kernel).
- **Drivers and scaling:** the `kyty-a830 v4` driver (slower), `--render-scale` for UE5 (UE renders its own size),
  reporting 1080p VideoOut to UE.
- **Memo:** the SRT memo while walk fan-out is on (−27% on Astro, hence `auto`).
- **Dead ends:** BVH emulation variants; skipping RT entirely (+1.9 fps at most).
- **Upstream a5da4e39** (hand IR uses over at once on replacement): ported in batch 3 on 2026-11-28, it stops
  Delivery Service from presenting (black screen, 0 flips); bisected on the tablet and left out. Port again only
  together with a shader-dump diff against our translator.
