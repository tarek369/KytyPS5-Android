# KytyPS5 Android: status

_Last updated: 2026-11-28 · branch `android-boot-wip` (default); newest work on `tarek369/crinoid`_

This is an Android (ARM64) port of KytyPS5, maintained as its own project in this repository. It runs PS5
games on an Android tablet. The x86-64 guest code runs on an embedded FEXCore JIT, and the guest GPU work is
translated to Vulkan on Mesa Turnip (Adreno).

Reference device: **OnePlus Pad 3** (Snapdragon 8 Elite, Adreno 830, 16 GB RAM), Mesa Turnip
"mainline v32" driver loaded through libadrenotools. No other device has been tested yet. Reports are welcome.

## Games

| Game | Title ID | State | Speed on the reference device |
|---|---|---|---|
| Vampire Survivors | PPSA21703 | **Playable** | ~60 fps |
| Totally Reliable Delivery Service (Unity) | PPSA28855 | **Nearly playable** | 28–35 fps in gameplay |
| Astro Bot | PPSA21567 | Runs, default preset | **22–23 fps** standing, **14–16** moving at 720p (default `astro720` preset); ≈50–60 shown with 4× frame generation |
| Commandos: Origins (UE5) | PPSA14708 | Boots to the title menu, very slow | ~2 fps (turn on the `res50` preset, see below) |

Speeds are 3-second means at the same GPU clock step. The tablet throttles after a few minutes, which costs
roughly 15–25%.

![Astro Bot gameplay](screenshots/astro-bot-gameplay.jpg)

![Totally Reliable Delivery Service gameplay](screenshots/delivery-service-gameplay.jpg)

![Commandos: Origins title screen](screenshots/commandos-origins-title.jpg)

## Per-game presets (in the launcher)

The app ships known-good per-title settings. Most are **off by default** and you turn them on per game in the
launcher (`android/app/src/main/assets/presets/<TITLE>/<id>/preset.json`):

- **PPSA14708 `res50`** (Commandos: Origins): UE5 ini overrides for 50% screen percentage. About 2.3× faster,
  and it removes magenta tiles.
- **PPSA21567 `perf720`** (Astro Bot, "Performance mode (720p, faster lighting)"):
  - patches the game's render-size tables to 1280×720 and the post-processing size to 1664×936
    (a `--game-patch` file);
  - runs the ray-traced lighting at half rate (`KYTY_RT_HALF=1`).
  
  Result: +14–20% at the same clock and ~35% less GPU time per frame. The image is softer and edges are blockier.

- **PPSA21567 `astro720`** (Astro Bot, **on by default**): the AstroHybrid patches plus a byte-pattern patch that
  renders the 3D scene at 1280×720, mesh-draw merging (`KYTY_MESH_MERGE=1`), 3 GPU front-end workers and frame
  generation of up to 3 frames per real frame. `astro900` is the same at 1600×900 (opt-in).
  Measured moving through the first level: 14–16 fps real, 50–55 shown. Video:
  [astro-bot-gameplay-fps.mp4](videos/astro-bot-gameplay-fps.mp4).

![Astro Bot native vs Performance mode](screenshots/astro-native-vs-performance.jpg)

Presets can carry env knobs (`KYTY_*` only), `--render-scale` and a `--game-patch` file (schema version 2).

## What was done (high level)

- **CPU:**
  - FEXCore embedded as the guest JIT, with an address fold for UE5's 512 GiB reservation (39-bit VA on Android).
  - Guest-native `rdfsbase`/`RDTSC` to stop UE5's HLE polling storm.
  - A zeroed root frame record so Unity's backtraces don't crash.
- **GPU correctness on Adreno/Turnip:**
  - Barycentric and lane fixes for the magenta particles.
  - Helper-lane election fix for an Astro GPU hang.
  - `ds_swizzle` and fold-depth fixes for UE5.
  - Defined mesh outputs and culling of bad vertices.
  - Splitting of oversized dispatches.
- **GPU speed:**
  - Shader IR simplifications (lane broadcast, select fold, quad DPP, FTZ, UBO constants, VS exec fold, dead-lane fold).
  - Packing small compute workgroups (`KYTY_CS_PACK`).
  - Half-rate RT lighting with edge re-trace (`rt_half=2`, default).
- **GPU front-end (CPU side):**
  - SRT walk fan-out to worker threads, switched automatically by measured walk cost (`KYTY_GPU_FAN=auto`).
  - A record/submit pipeline thread.
  - A bind memo and byte-precise readbacks.
- **Uploads (Delivery Service, 2026-10-23, default on Android):** these lift Delivery Service from ~27 to ~30–35 fps.
  - `KYTY_STREAM_PROMOTE=2` (with backoff) and `KYTY_STREAM_CACHED=1`: stream-path fixes for small CPU-modified reads.
  - `KYTY_SRT_MEMO=auto`.
- **App:**
  - Launcher with a game library (folders and `.exfat` images).
  - On-screen controls.
  - GPU driver picker.
  - Per-game presets.
  - A thermal-aware GPU clock policy.

- **GPU front-end threads (2026-10-23, default on Android):** Astro Bot in Performance mode goes from 15.2 to 20.4 fps
  at the same clock, with no visual change. Two changes do it:
  - `KYTY_PIPE_SPIN`: the front, record and walk threads hand work over with a short spin instead of a sleep.
  - `KYTY_CPU_PLACE` split mode: while the two-stage pipeline runs, the GPU front and record threads get the two
    prime cores to themselves.
- **Upstream sync (2026-10-23):** 69 of upstream KytyPS5's 155 newer commits are cherry-picked. They include:
  - no more global barriers for PM4 flush events (fewer render-pass breaks on Adreno);
  - zero-initialised BDA/fault tables;
  - FIFO guest-mutex handoff;
  - about 50 shader correctness and instruction-count fixes.
  
  The rest needs porting onto our multi-threaded GPU front-end (see ROADMAP).
- **Upstream sync round 2 (2026-11-27, branch `tarek369/crinoid`, being measured on the tablet):**
  - Guest memory: backing reads go through a lock-free page table (upstream 1b59ee62 and its series),
    so the SRT walk workers no longer wait on the backing-store lock. The table covers the whole 39-bit
    host VA on ARM64 so folded UE5 addresses fit.
  - Memory tracker: dirty bits are read without the region lock, read-only binds over clean pages skip
    it, and the tracking spin lock waits on reads (TTAS).
  - Open upstream PRs ported early: #2463 (flat and per-vertex parameters as integer varyings, for
    Astro Bot; the emulated mesh path writes them as integers too), #2575 (image view usage masking),
    #2551's eviction ordering fixes, #2532 (`v_cmpx_nge_f16`).
- **Launcher redesign (2026-11-27):**
  - Library home with a hero panel and game cards; a tabbed settings screen (Graphics, GPU driver,
    Controls & HUD, Storage & diagnostics, About) with a description under every option, also used for
    per-game settings. Gamepad focus is visible everywhere.
  - Custom drivers are checked on import (meta.json, arm64 ELF shared object, page alignment against
    the device page size, no glibc or Windows builds, minimum API, size).
  - A driver that crashes two launches in a row reverts to the system driver, with a dialog.
  - Debug switches (KEY=VALUE environment for the next start) and a log export through the share sheet.

## Where the time goes now

| Game | Bottleneck |
|---|---|
| Astro Bot (`astro720`) | ~50 ms frames moving. The GPU is busy ~34 ms/frame (game draws ~50%, game compute ~25%, emulated mesh path ~4%) and idle ~20% waiting on command recording. Lower resolution (540p), smaller shadows and other drivers gave no real gain. |
| Delivery Service | CPU: guest write faults on CPU-written buffers, plus per-draw record cost. |
| Commandos (UE5) | Memory traffic: uploads and copies of large guest buffers. It needs zero-copy uploads. |

The Adreno 830 is roughly ¼–⅓ of a PS5 GPU before translation overhead. A stable 60 fps on heavy PS5 games is
not realistic on this hardware; 25–30 fps is the practical ceiling for them.

See [ROADMAP.md](ROADMAP.md) for what is next and [CONTRIBUTING.md](CONTRIBUTING.md) for how to help.
