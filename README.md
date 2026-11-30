# KytyPS5 Android

[![Platform](https://img.shields.io/badge/platform-Android%20ARM64-3DDC84.svg)](#requirements)
[![GPU](https://img.shields.io/badge/GPU-Adreno%20%2B%20Mesa%20Turnip-red.svg)](#requirements)
[![Status](https://img.shields.io/badge/status-experimental-orange.svg)](docs/android/STATUS.md)
[![License](https://img.shields.io/badge/license-GPL--2.0-blue.svg)](LICENSE)
[![Release](https://img.shields.io/github/v/release/tarek369/KytyPS5-Android?include_prereleases&label=download)](https://github.com/tarek369/KytyPS5-Android/releases)
[![Stars](https://img.shields.io/github/stars/tarek369/KytyPS5-Android?style=social)](https://github.com/tarek369/KytyPS5-Android/stargazers)

**PlayStation 5 games on Android tablets and phones.**

KytyPS5 Android is a port of the [KytyPS5](https://github.com/KytyPS5/KytyPS5) PS5 translation layer to
Android ARM64. The games' x86-64 code runs on an embedded [FEXCore](https://github.com/FEX-Emu/FEX) JIT. Their
GPU work is translated to Vulkan and runs on Qualcomm Adreno GPUs through the open-source Mesa Turnip driver.
It is a separate project with its own goals: speed on mobile GPUs, thermals, touch controls and per-game tuning.

⭐ **If you'd like PS5 games on Android, star the repo.** It helps more people find the project and bring in contributors.

> [!IMPORTANT]
> This project is not affiliated with Sony Interactive Entertainment or PlayStation. It does not distribute
> games, keys or system software. Use only game dumps you own.

![Astro Bot running on a OnePlus Pad 3](docs/android/screenshots/astro-bot-gameplay.jpg)

## What runs today

Measured on a OnePlus Pad 3 (Snapdragon 8 Elite, Adreno 830):

| Game | State | Speed |
|---|---|---|
| Vampire Survivors | ✅ Playable | ~60 fps |
| Totally Reliable Delivery Service | 🟡 Nearly playable | 28–35 fps |
| Astro Bot | 🟡 Runs, default preset | 22–23 fps standing, 14–16 moving (≈50–60 shown with frame generation) |
| Commandos: Origins (Unreal Engine 5) | 🔴 Boots, very slow | ~2 fps |

Full details are in **[docs/android/STATUS.md](docs/android/STATUS.md)**, and **[docs/android/ROADMAP.md](docs/android/ROADMAP.md)** covers what's next.

<table>
<tr>
<td><img src="docs/android/screenshots/delivery-service-gameplay.jpg" alt="Totally Reliable Delivery Service"></td>
<td><img src="docs/android/screenshots/commandos-origins-title.jpg" alt="Commandos: Origins"></td>
</tr>
<tr>
<td align="center">Totally Reliable Delivery Service</td>
<td align="center">Commandos: Origins</td>
</tr>
</table>

### Astro Bot gameplay with the performance HUD

[![Astro Bot gameplay on a OnePlus Pad 3 with the FPS HUD (click for the full video)](docs/android/screenshots/astro-bot-gameplay-fps.gif)](docs/android/videos/astro-bot-gameplay-fps.mp4)

68 s of gameplay in the first desert level, recorded on the tablet ([full video](docs/android/videos/astro-bot-gameplay-fps.mp4)).
The HUD shows the frames shown on screen, including generated frames. The game itself renders about 14–16 fps
while moving and 22–23 standing.

The default Astro Bot preset (`astro720`) renders the 3D scene at 1280×720, uses the AstroHybrid game patches,
merges the emulated mesh draws and turns on 4× frame generation. Turn it off in the game's settings to go back to
native 1080p rendering.

**Astro Bot, native (left) vs 720p (right).**

![Astro Bot native vs Performance mode](docs/android/screenshots/astro-native-vs-performance.jpg)

## Features

- **Launcher:**
  - game library for unpacked folders and `.exfat` images;
  - per-game settings;
  - GPU driver picker (custom Turnip builds via libadrenotools).
- **On-screen controls:** a full DualSense layout with touch pad and sticks.
- **Per-game presets:** ship known-good settings per title. Examples: UE5 resolution overrides (opt-in), and
  Astro Bot's default 720p preset (render-size patch, faster lighting, mesh-draw merging, frame generation).
- **Mobile GPU work:**
  - shader translation tuned for Adreno/Turnip;
  - half-rate ray-traced lighting;
  - workgroup packing;
  - multi-threaded GPU command front-end;
  - thermal-aware clock handling.
- **Diagnostics:** `--perf-stats` per-second performance lines, live knobs and GPU breadcrumbs.

## Requirements

- An Android ARM64 device with a **Qualcomm Adreno** GPU. It is developed and tested on the Adreno 830; other
  GPUs are untested, and reports are welcome.
- **16 GB RAM recommended.** Astro Bot alone uses ~13 GB of system memory on the test device.
- A Turnip Vulkan driver loaded through the launcher. Mainline Turnip v32 is the default.

## Getting started

1. Download an APK from **[Releases](https://github.com/tarek369/KytyPS5-Android/releases)** and install it.
   `Nightly` is built automatically from every push; `v…` releases are milestones. The Turnip GPU driver is
   bundled. To build it yourself instead, follow
   [docs/android/CONTRIBUTING.md](docs/android/CONTRIBUTING.md) (Android NDK 28.2, CMake, Ninja, Gradle).
2. Copy your game dump (a folder, or an `.exfat` image) to the device's `Download` folder.
3. Open KytyPS5 and pick the game in the launcher. Per-game presets are in its settings.

## Contributing

Help is very welcome: performance work, more games tested, more devices tested, launcher UI.

- Start with **[docs/android/CONTRIBUTING.md](docs/android/CONTRIBUTING.md)**. It covers building, measuring
  and the knobs.
- Then pick an item from **[docs/android/ROADMAP.md](docs/android/ROADMAP.md)**.
- Testing a new game? Open an issue with the title ID, how far it gets, fps and the log.

### AI use

Much of this port was developed with AI coding agents working under human direction. Every change is built,
unit-tested and measured on a real device before it lands. Contributions made with AI help are welcome. Say
so in the pull request and describe how you tested.

## Star history

[![Star History Chart](https://api.star-history.com/svg?repos=tarek369/KytyPS5-Android&type=Date)](https://star-history.com/#tarek369/KytyPS5-Android&Date)

## Credits

- [KytyPS5](https://github.com/KytyPS5/KytyPS5): the PS5 translation layer this port is built on.
- [Kyty](https://github.com/InoriRus/Kyty) by InoriRus: the original project KytyPS5 grew from.
- [FEX-Emu](https://github.com/FEX-Emu/FEX): the x86-64 JIT (FEXCore). Our local FEX patch is ours alone and
  is never sent upstream.
- [Mesa Turnip](https://docs.mesa3d.org/drivers/freedreno.html) and the community Turnip builds: the Adreno
  Vulkan driver.
- [libadrenotools](https://github.com/bylaws/libadrenotools): custom driver loading on Android.
- [SDL3](https://github.com/libsdl-org/SDL): windowing, input and audio.
- [shadPS4](https://github.com/shadps4-emu/shadPS4): a reference for PS4/PS5 GPU and memory behaviour.
- [AstroHybrid](https://github.com/imnotsharingmyname/pcportastrobot) by imnotsharingmyname: the Astro Bot
  game patches (faster lighting, fixed 1080p, crash guards, cloth clamp), real-time game speed and several
  renderer fixes in our Astro Bot preset are ported from it.
- [CapyPS5](https://github.com/Ghael-V/CapyPS5) (GPL-2.0): the presentation image features (FSR 1 and Snapdragon
  GSR upscalers, RCAS sharpening, SMAA, the post-fx chain) and frame generation are ported from it, and its driver
  download screen shaped our driver browser. Shaders: AMD FidelityFX FSR 1
  (MIT, [`LICENSES/FidelityFX-FSR-MIT.txt`](LICENSES/FidelityFX-FSR-MIT.txt)), Qualcomm Snapdragon GSR 1
  (BSD-3-Clause, [`LICENSES/Snapdragon-GSR-BSD-3-Clause.txt`](LICENSES/Snapdragon-GSR-BSD-3-Clause.txt)) and
  SMAA (MIT, [`LICENSES/SMAA-MIT.txt`](LICENSES/SMAA-MIT.txt)).
- [Dolphin](https://github.com/dolphin-emu/dolphin) (GPL-2.0-or-later): the touch d-pad thirds rule and
  stick circle-to-square projection are ported from its Android input overlay; GPU turbo through libadrenotools
  follows its Android build.
- [Vita3K](https://github.com/Vita3K/Vita3K) (GPL-2.0-or-later): the on-screen controller layout (global and
  per-game scopes) is adapted from its Android overlay, and our layout editor follows its overlay editor.
- [RPCSX](https://github.com/RPCSX/rpcsx) and [RPCSX-UI-Android](https://github.com/RPCSX/rpcsx-ui-android)
  (GPL-2.0): the touch pad overlay design, the layout editor flow and the GPU driver browser flow follow them.
- GPU driver builds listed in the launcher's driver browser:
  [K11MCH1/AdrenoToolsDrivers](https://github.com/K11MCH1/AdrenoToolsDrivers),
  [whitebelyash/AdrenoToolsDrivers](https://github.com/whitebelyash/AdrenoToolsDrivers),
  [whitebelyash/freedreno_turnip-CI](https://github.com/whitebelyash/freedreno_turnip-CI),
  [StevenMXZ/Adreno-Tools-Drivers](https://github.com/StevenMXZ/Adreno-Tools-Drivers) and
  [MrPurple666/purple-turnip](https://github.com/MrPurple666/purple-turnip).
- Ideas and designs studied, no code copied: [RPCS3](https://github.com/RPCS3/rpcs3) and
  yuzu (deferred GPU label writes), Ryujinx
  (GPU sequence numbers), [AnyPS5](https://github.com/boykopovar/AnyPS5) (HLE library research on the roadmap) and
  [DXVK](https://github.com/doitsujin/dxvk) (invariant positions).

## License

[GNU General Public License version 2](LICENSE) (`GPL-2.0-only`), the same as KytyPS5. Kyty's original MIT
notice is preserved in [`LICENSES/Kyty-MIT.txt`](LICENSES/Kyty-MIT.txt). Third-party components keep their
own licenses.
