# Android launcher: frontend features and provenance

KytyPS5 is GPL-2.0-only, so only GPL-2.0(-or-later), LGPL-2.1 and MIT/BSD code may be copied in.
The launcher has no AndroidX/Compose dependency; ideas and code from the projects below were ported
to platform views. Files that carry ported code name their source in a header comment.

| Feature | Files | Reused from (license) |
|---|---|---|
| GPU driver browser | `drivers/` (`GitHubReleases`, `DriverCatalog`, `GitHubReleaseSource`, `DriverAdvisor`, `DriverDownloader`, `DriverBrowserDialog`) | Flow of RPCSX-UI-Android `ui/drivers/GpuDriversScreen.kt` + `utils/DriversFetcher.kt` (GPL-2.0); recommendations from research/frontends.md |
| Touch controller | `input/` (`PadState`, `PadGeometry`, `OverlayLayout`, `OverlayProfileStore`, `OverlayGeometry`, `GamepadBridge`, `TouchControllerView`, `ControllerEditor`), `org/libsdl/app/KytyVirtualPad.java` | D-pad thirds rule and stick circle-to-square projection from Dolphin's InputOverlay via Vita3K (GPL-2.0-or-later); normalised global/per-game layouts after Vita3K `OverlayLayout`/`OverlayStore` (GPL-2.0); editor flow after RPCSX `OverlayEditActivity` (GPL-2.0) |
| Library home + per-game settings | `library/` (`ParamSfo`, `GameSettings`, `CoverLoader`, `GameCardAdapter`, `HeroPanel`, `LibraryScreen`), `settings/` (tab rail screen), `ui/` (component kit), `GameLibrary.readEntry` | Layout of Vita3K `AppsListScreen` / RPCSX `GamesScreen` (GPL-2.0); per-game env editor after Eden (GPL-3.0, design only) |
| Performance HUD | `hud/` (`HudSources`, `HudFormatter`, `PerformanceHud`) | Own implementation; GameNative's HUD (GPL-3.0) as design reference only |

## How input reaches the emulator

The overlay never calls native code of its own. `KytyVirtualPad` registers an SDL joystick through
SDL's existing Android JNI (`SDLControllerManager.nativeAddJoystick`), from SDL's own device poll so
it cannot race SDL initialisation. SDL builds a gamepad mapping from the button/axis masks, the
emulator opens it on `SDL_EVENT_GAMEPAD_ADDED` (window.cpp) and maps SDL buttons to PS buttons as
for any controller. Triggers are axes 4/5 (rest -1, pressed +1). Touch-pad click is SDL BACK, which
window.cpp turns into a centred touch-pad press for pads without a touch pad. While the overlay is
visible it consumes all touches, so the legacy "any tap = Cross" fallback (hostInput.cpp) only
applies with the overlay hidden.

## HUD data

FPS and frame time come from the emulator's window title (`frame: N, fps: X`, refreshed once per
second by window.cpp), which SDL forwards to `Activity.setTitle`; frame time is the 1 s average.
GPU load (`/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage` or `gpubusy`), GPU/CPU temperature (kgsl
`temp`, thermal zones named `gpu*`/`cpu*`) are shown only when readable; the sources found are
logged once under the `KytyHud` tag. RAM is MemTotal − MemAvailable from `/proc/meminfo` (zram
swap is shown on its own SWAP line, never added to RAM), the app's RSS comes from
`/proc/self/status`, battery from the sticky `ACTION_BATTERY_CHANGED` intent. The HUD sits in the
top-left corner below L2/L1.

## Per-game environment variables

Set in the game settings dialog (one `KEY=VALUE` per line) and applied with `Os.setenv` in
`GameActivity.onCreate` before SDL loads the emulator, so Turnip reads e.g. `TU_DEBUG=sysmem` when
the Vulkan driver loads. Keys set for a previous game in the same process are unset first;
`LD_PRELOAD`, `LD_LIBRARY_PATH` and similar are refused.

## Launcher UI

Programmatic platform views, no XML layouts and no AndroidX. `ui/` holds the theme (`Theme`: night
palette with one teal accent, condensed sans titles over plain sans body) and the reusable parts
(`Buttons`, `SegmentedControl`, `OptionRow`, `Card`, `ModalDialog`); every interactive surface draws
a bright focus ring for D-pad and gamepad use. `library/LibraryScreen` is the home (hero game with
PLAY, card grid; tap a card to select, tap again to play). `settings/SettingsScreen` is a tab rail
(Graphics, GPU driver, Controls & HUD, Storage & diagnostics, About; a per-game scope swaps the last
two for Presets & variables) with a sticky Restore defaults / Cancel / Apply bar; edits live in an
immutable `SettingsDraft` until Apply.

## GPU driver safety

* Import validation (`drivers/DriverValidator`, `ElfInspector`): meta.json, the named library,
  ELF64 little-endian shared object, AArch64, 16 KiB PT_LOAD alignment, not glibc or a Windows DLL,
  `minApi`, size. Each failure has its own message.
* Crash sentinel (`diagnostics/CrashSentinel`): written before a custom-driver launch, cleared when
  the emulator's window title first carries `frame:` (device and swapchain are up) or when native code
  calls `GraphicsInitSignal.onGraphicsInitialised()` (JNI, static). Two failed launches in a row with
  the same driver make `DriverCrashGuard` reset it to the system driver at the next launcher start.
  Optional C++ hook: after the first successful `vkCreateSwapchainKHR` in
  `src/graphics/presentation/window/swapchain.cpp` call
  `Java_com_kytyps5_android_diagnostics_GraphicsInitSignal_onGraphicsInitialised` (static method,
  signature `()V`, via `CallStaticVoidMethod`).

## Diagnostics

Debug switches (Settings > Storage & diagnostics) are global `KEY=VALUE` lines (`A-Z0-9_` names)
applied through the same `EXTRA_ENV` path as per-game variables, which win on a clash. Export game log
copies `files/_kyty.txt` (newest 8 MiB) to `files/shared_logs/` and shares it with `ACTION_SEND` through
`LogShareProvider`, a small read-only ContentProvider (the platform has no FileProvider and the app has
no AndroidX).

## CapyPS5 parity (library, settings, menus)

Ported or adapted from CapyPS5 (github.com/Ghael-V/CapyPS5, GPL-2.0), without its name, logo or art:
controller navigation (`ui/nav`: `NavKey` mapping, handler `NavStack`; B/Back close the innermost layer,
Start = settings/menu, Y = options, L1/R1 = tabs), library tabs and hints, the settings tab order
(Graphics, Post-processing, Performance, Controls, Game folders, System, About), the driver source list
(`drivers/DriverRepo.CURATED`), the crash dialog and the in-game pause menu (`PauseMenu`: Back, swipe from
the left edge, Home or Select + Start open it).

Settings that are not hand-written live in `settings/options/OptionCatalog`: one row per option with the
emulator flag or `KYTY_*` variable it drives. Values equal to the emulator default add nothing to the
command line. `KYTY_UPSCALER`, `KYTY_SHARPEN`, `KYTY_AA`, `KYTY_POSTFX` and `KYTY_FRAMEGEN` are read by the presentation path (frame generation also live, through
the pause menu); `KYTY_SHADOW_SCALE` and `KYTY_EARLY_DEPTH` are experimental: the renderer backend reads them as it lands.

Crash reports: the emulator ends the process with `_Exit` on fatal errors, so `diagnostics/RunMarker` records
each run (`files/last_run.json`) and the next launcher start looks for a `--- Error ---` block or a
`GPU fatal:` line in the run's part of `_kyty.txt`. Save log writes a zip (run.txt, device.txt, `_kyty.txt`,
`_perf_log.txt`, logcat.txt) to Downloads/KytyPS5 through MediaStore; Share sends it through `LogShareProvider`.
The pause menu's live knobs write `files/_live.txt` (`LiveKnobs`); every launch sets `KYTY_LIVE_KNOBS=1`.
