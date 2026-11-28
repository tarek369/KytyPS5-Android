# Grand Theft Auto VI (PS5)

Status: **untested**. Title IDs `PPSA01547`, `PPSA29660`, `PPSA38500`; the presets target game version
`v01.002.001`. This page says what to expect and how to test it once the dump is on the tablet.

## What to expect

GTA VI runs on Rockstar's RAGE engine and is among the heaviest PS5 games. It targets a 30 fps cap on PS5 with
ray-traced effects and a 4K output. Our emulator reaches roughly 20 fps on Astro Bot in Performance mode and
about 2 fps on Commandos (UE5), so:

- **It may not boot yet.** A missing system call, a shader the translator cannot handle or a memory limit can all
  stop it before the first frame. Boot is the first milestone; fps comes much later.
- If it does render, expect single-digit fps. The presets below are about getting a picture at all, not 60 fps.
- A 16 GB tablet is tight for a game of this size. Close background apps before every run.

## The presets

Shipped under each title ID (`fps60`, `res50`, `res40`, `lowfx`, `perf-all`). All are **off by default** and
their descriptions say "untested on KytyPS5 Android; for v01.002.001 only". Each patch is found by a 64-byte
byte pattern taken from the game itself, which must match exactly once; on any other game version the patch is
skipped and logged, so a wrong version cannot be corrupted. The patch sites were researched by HSgod
([ps5-fpsunlocker-gta6](https://github.com/HSgod/ps5-fpsunlocker-gta6)); the data files and text here are our
own.

Only **one game patch** can be active, so presets do not stack; `perf-all` is the combination.

| Preset | What it does |
| --- | --- |
| `fps60` | Raises the game's 30 fps target to 60 (two sites) and lowers the frame-time floor to 1/3000 s so game time follows real time. The speed fix may also help when the emulator runs below 30 fps. |
| `res50` | Internal render size 50% of the output: 1920x1080 on the 3840x2160 output, a quarter of the pixels. |
| `res40` | 40%: 1536x864 on the same output, about 16% of the pixels. Softer. |
| `lowfx` | Shadow-map tier 1 and soft-shadow filter 2, ray-traced shadows off, reflection map 128, low volumetrics, LOD distance 75%, low BVH quality, motion blur off. Resolution unchanged. |
| `perf-all` | `fps60` + `res50` + all of `lowfx` with a 50% LOD distance. |

Left out on purpose: the PS5 Pro upscaler (PSSR) and Pro-only ray-tracing items, the close-game error fix
(CE-108255-1), render-heap expansion for high resolutions, the 120 Hz flip-rate constants (we run at 60 Hz) and
the console kernel specifics.

## Test plan

1. **Put the dump on the tablet.** Copy the whole game folder (keeping its name, for example
   `PPSA01547 Grand Theft Auto VI (01.002.001)`) or an `.exfat` image to the tablet's `Download` folder.
   Check that `sce_sys/param.json` is inside and the version reads `01.002.001`.
2. **Free memory.** Close every other app, keep the tablet cool (skin below about 38 C at the start) and plugged in.
3. **Baseline, no preset.** Open the game in the launcher, leave all presets off and launch. Note how far it
   gets. If it does not boot, no preset will help; report that (see below) and stop.
4. **Try `res50` first** if the baseline boots but is too slow. It is the least risky preset (one patch, scales
   only the 3D pass). If the log shows a skipped patch, the game version differs from `v01.002.001`.
5. **Then `lowfx`, then `perf-all`**, one at a time, restarting the game between them.
6. Try `fps60` last, and only if frames are fast enough to benefit.

### What to check

In the log (`files/_kyty.txt`, or logcat if you are connected):

- `Game patch "..." : entry N applied at 0x... (module +0x...)` and `Successfully applied patch: ...` for each mod.
  Every mod of the chosen preset should say this.
- `Game patch "...": skipped, entry N matched 0 times ... this game build differs`: the version is not
  `v01.002.001` or the game was updated. Not a crash; tell us which one.
- Boot progress: how far it gets (logos, loading, menu, in game) and the last lines before any crash or hang.
- Frame rate: run with `--perf-stats` (see [CONTRIBUTING.md](CONTRIBUTING.md)); read `files/_perf_log.txt` for
  fps, frame-time p50/p95 and GPU ms per frame.
- Memory: watch for out-of-memory kills (the log ends abruptly, the launcher restarts) and note the point where
  it happens.

## How to report

Open an issue (see "Reporting a game" in [CONTRIBUTING.md](CONTRIBUTING.md)) with:

- title ID, game version and the preset you used (or none);
- the device, the driver and the build commit;
- how far it got, and fps at a given scene if it renders;
- the `Game patch ...` lines, `files/_kyty.txt` (zipped), `files/_perf_log.txt` and a screenshot.
