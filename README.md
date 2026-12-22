<p align="center">
  <img src="docs/taw-logo.jpg" alt="Taw — Marble Platformer" width="512">
</p>

# Taw

[![CI](https://github.com/hyzor/taw/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/hyzor/taw/actions/workflows/ci.yml)
[![CodeQL](https://github.com/hyzor/taw/actions/workflows/codeql.yml/badge.svg?branch=main)](https://github.com/hyzor/taw/actions/workflows/codeql.yml)

A desktop marble game: roll a glass marble through wooden courses.

Taw runs on **Kiln**, its own small game and rendering engine built on Vulkan.
The marble and the levels are generated procedurally: no textures and no hand-made models.

> *A taw is the shooter marble, the one you play with. Glass marbles are made in a kiln.*

**Status:** early development. Five hand-editable TOML courses (wooden platforms, ramps, narrow bridges and
walnut blocks, merged into one draw): Level 1 "First steps" (an easy introduction: bridges narrowing from
1.6 m to 1.2 m, a wide slalom, a small drop, a speed bump and a hole to roll round), Level 2 "Switchbacks"
(downhill gates, a hole, a gap and a steep climb), Level 3 "The Gauntlet" (longer: a block field, banked
walls, a wall-ride and small risky shortcuts), Level 4 "Full Tilt" (the fast timing course: descents,
gates, a gap and a gated bridge at speed, with a sliding shuttle and two fast spinners woven in, and one
checkpoint) and Level 5 "Halfpipe" (the downhill course: long descents, steel pegs at speed, two spinners
and halfpipes built from opposing ramps plus a kicker jump over a gap, with one checkpoint mid-course); pick them in
the course menu (with its difficulty rating, best time and medal) once unlocked, or play them with `--level game/levels/level2.toml`,
`--level game/levels/level3.toml`, `--level game/levels/level4.toml` or `--level game/levels/level5.toml`), and a playground (`--playground`): every piece laid out as
test stations (slope and bridge ladders, gates, bumps, a hole, jump lanes, a checkpoint, stairs, a steep climb, and
cherry-wood movers: shuttles and a lift; a spinner; steel pegs; a railed bridge, angled rails and banked lanes) for
trying the marble's physics and handling. Platforms can be banked (`bank`: degrees of tilt about their long axis);
levels can have walnut rails (`[[rail]]`: a low lip with a `length`, `height` and `yaw` that catches a slow marble
and lets a fast one hop it), moving platforms (`[[mover]]`: a slab travelling by a vector with a period, a dwell at each end and a phase),
spinners (`[[spinner]]`: one or two arms turning clockwise or counterclockwise about a pivot at a constant speed) and
steel pegs (`[[peg]]`: round posts with a `radius` and `height`, which the marble bounces off far livelier than off
wood) and checkpoints (`[[checkpoint]]`: a line across the flat platform under its `position`, centred on it, perpendicular
to its `direction` and spanning the platform's width, marked by a thin line with a pennant at each end; they
turn from red to green when the marble crosses it; a fall then respawns on its middle instead of at the start, and `R` still restarts from the
start). The goal (`[goal]`, with a `position` and `direction` like a checkpoint) is a finish line of the same kind: a checkered line with a checkered flag at each end. A seeded glass marble rolls on them: a Jolt rigid body that rolls,
climbs and descends ramps, and falls off open edges into a respawn. The arrow keys roll it in screen directions, seen
by a smoothed follow camera with a fixed heading per level. Crossing the finish line ends the run; the time (from the
first push) and the falls show in the title bar. Rendering: physically based (GGX) sun lighting, soft sun shadows
(shadow map with PCF), image-based lighting from a procedural environment generated on the GPU at startup (HDR, AgX
tonemapping), procedural wood, turned steel (anisotropic GGX with F82-tint Fresnel from measured optical
constants) reflecting the scene around it (screen-space reflections over a dynamic cubemap probe captured
near the marble, so pegs mirror the planks, blocks, other pegs and, close to it, the marble itself), and a glass marble
with striped, folded ribbons inside that refracts the scene behind it and casts a focused glass shadow.
`--test-scene` shows the lighting test scene. See [docs/PLAN.md](docs/PLAN.md) for the roadmap.

**Docs:** [docs/PLAN.md](docs/PLAN.md) (live roadmap; completed steps in
[docs/plan-history.md](docs/plan-history.md)) · [docs/GAME_DESIGN.md](docs/GAME_DESIGN.md) (game and level design) ·
[docs/HANDBOOK.md](docs/HANDBOOK.md) (timestamped decisions and findings) · [docs/PERF.md](docs/PERF.md) (raw
performance numbers, tabulated) · [AGENTS.md](AGENTS.md) (working rules for contributors and AI agents).

## Goals

- **Responsive controls:** a 240 Hz fixed simulation, input sampled every tick, low-latency presentation.
- **Performance first:** no allocations in the frame loop, data-oriented scene, the whole level in a single draw call.
- **Lighting that sells the glass:** HDR, physically based shading, image-based lighting, shadows,
  and a refractive glass marble with swirls inside, all generated in shaders.
- **Procedural content:** a seeded marble look, wood grain from shaders, generated level geometry.
- **Cross-platform:** Linux first, then Windows, then macOS (via MoltenVK).

## Controls

| Key | Action |
|---|---|
| Arrow keys | Roll the marble in screen directions (push back to brake harder); let go to brake on flat ground |
| `R` | Restart the run: back to the start, time and falls to 0 (falling off respawns, the clock keeps running; after the finish nothing respawns until `R` or `Enter`) |
| `N` | Next marble (steps the marble's seed) |
| `F` | Toggle the fly camera (debug): `W`/`S` forward/back, `A`/`D` strafe, `Q`/`E` down/up, arrow keys turn, `Shift` faster |
| `F1` | Debug panel: frame stats, marble state and live tuning (not saved). A run with tuned marble dynamics saves no best or ghost |
| `G` | Race ghost on/off: a faded, blue-tinted copy of the marble replays the course's best run on the run clock (saved; also in the `Esc` menu) |
| `H` | Hide/show the HUD (top-left course name, time and splits against your best, and the finish card; for clean `F12` shots). Benchmark and screenshot runs never show it |
| `F11` or `Alt+Enter` | Toggle fullscreen (borderless, at the display's size; `--fullscreen` starts that way) |
| `F12` | Screenshot to `screenshots/manual/` (the newest 20 are kept); the log gives the camera pose to reproduce it |
| `Esc` | Open/close the course menu (pauses the game; `↑`/`↓` + `Enter` or the mouse choose; Quit is in the menu; locked courses can't be picked). In benchmark/screenshot runs `Esc` quits |
| `Enter` | On finishing a course: next course. In the menu: choose the selected entry |

## Tech stack

| | |
|---|---|
| Language | C++23 |
| Build | CMake + Ninja |
| Graphics | Vulkan 1.3 (volk, VMA, vk-bootstrap) |
| Window / input / audio | SDL3 |
| Physics | Jolt Physics |
| Math | GLM |
| Shaders | GLSL compiled to SPIR-V with `glslc` |

Third-party libraries are fetched and pinned by CMake at configure time. The UI's font is **Fira Sans** (Regular and
SemiBold, SIL Open Font License 1.1), shipped in `game/assets/fonts/` with its licence and rasterised with stb_truetype.

## Building

**Requirements**
- A C++23 compiler (clang 23 or GCC 16 on Linux; clang-cl 23 on Windows, see below)
- CMake 4.x and Ninja
- Vulkan 1.3 capable GPU and driver with `VK_KHR_push_descriptor` (core in 1.4; offered by current AMD, NVIDIA,
  Intel and Mesa drivers, including lavapipe)
- `glslc` (shaderc)
- Vulkan validation layers (for Debug builds)

**Build and run**

```sh
cmake --preset release
cmake --build --preset release
./build/release/taw
```

Options: `--present-mode mailbox|fifo|immediate` (default fifo: vsync, uncapped since it paces itself; mailbox for
`--benchmark`), `--max-fps <n>` (0 = uncapped; mailbox and immediate default to the display refresh rate), `--run-for <seconds>`,
`--marble-seed <n>` (the marble's look, 0 to 16777215; default 1), `--level <file.toml>` (load a level file; default
`levels/level1.toml` next to the executable), `--playground` (the physics and handling playground, `levels/playground.toml`), `--test-scene` (the lighting test scene instead of a level), `--fullscreen` (start fullscreen; `F11`/`Alt+Enter`
toggles it in game), `--debug-menu` (start with the `F1` debug panel open; benchmark and screenshot runs always keep
it off), `--self-test` (run Kiln's and Taw's GPU self tests and exit with 0 on success),
`--benchmark` (see below), `--probe-size <64..512>` and `--probe-interval <frames>` (the metal reflection probe's
face size and capture cadence; defaults 256 and every 3rd frame), `--samples <1..16>` (temporal anti-aliasing: how many
jittered frames each pixel accumulates; default 4, 1 turns it off), `--no-occlusion` (no ambient occlusion, to compare).

**Benchmark:** `taw --benchmark` loads `levels/benchmark.toml` (every piece type in a compact space), shows each of
its `[[view]]`s in turn for 4 s with the marble at rest and the movers restarted, and logs one table of fps and
per-pass GPU times (measured after a 1 s settle per view), then exits. It runs uncapped unless `--max-fps` is given,
and takes `--level` for another level with views. Resizing, minimizing or hiding the window starts the run over;
a run stopped before its table exits with status 1. Use it for before/after numbers on rendering changes (docs/PERF.md)
and to look at the same views every time. After each view it also saves a screenshot.

`--ui hud|finish|finish-creator|finish-slow|menu` draws that piece of the game's UI with sample data over a screenshot or benchmark run,
to look at it or measure it, and `--size <width>x<height>` sets the window's size (default 1280x720).

**Screenshots** go to `screenshots/` in the working directory (run from the repository root; git ignores it), and
never pile up. `taw --screenshots` saves one PNG per `[[view]]` of a level (default `benchmark.toml`, `--level` for
another, `--view <name>` for one) without timing anything, a little over 1 s per view: `screenshots/<level>/latest/`,
with the run before kept as `previous/` for comparison. `taw --screenshot --camera x,y,z --target x,y,z [--marble x,y,z]
[--at <seconds>] [--level <file>] [--marble-seed <n>]` saves one image from any pose to
`screenshots/<level>/shot.png` (default level `level1.toml`; `--at`, default 1 s, is how long the scene runs first).
`F12` in play logs its pose as exactly these flags (level and marble seed included, so they restore the level, the
marble's look, the camera and its place) and as a `[[view]]` block (camera and marble place only, in the level file
it is pasted into). A level path containing an apostrophe logs a `--level <the level file below>` placeholder in the
flags instead, the path itself on the next log line: substitute it, shell-quoted. `--shots <directory>` writes
somewhere else. Agents use these to review visuals
(AGENTS.md, "Looking at the game").

Levels are data: `game/levels/*.toml` lists a level's platforms, ramps and blocks, its start and goal (the format is
described in `game/levels/level1.toml` and HANDBOOK G-008). The build copies them next to the executable; to try an
edit without rebuilding, run `taw --level game/levels/level1.toml`. A broken file stops the game with the file, line
and key at fault. A course's `revision` key numbers its layout: raise it when a change makes old times incomparable,
and the saved best and ghost from the previous layout are dropped on the next start.

Compiled shaders are loaded from `shaders/` next to the executable. The pipeline cache is kept in the per-user data
directory (`~/.local/share/Taw/pipeline_cache.bin` on Linux, `%APPDATA%\Taw\` on Windows); deleting it is safe.
Saved progress (best times, unlocks, last course) is `progress.toml` in the same directory; an unparsable file is
renamed `progress.toml.bad` and play starts fresh. Each course's best run is saved beside it as `ghosts/<course>-r<revision>.ghost` (the
race ghost); a ghost file that can't be read, or is from an older course revision, is ignored until the next best.
The ghost on/off setting is `settings.toml` beside them.

Presets: `debug` (validation layers, sanitizers), `release` (optimized, LTO), `profile` (release + Tracy + symbols).
The first configure downloads the dependencies and takes a minute or two; `ccache` speeds up rebuilds if installed.

### Building on Windows

The Windows toolchain mirrors Linux: **clang-cl** (same LLVM major version) with the MSVC standard library
and Windows SDK, Ninja, CMake and the Vulkan SDK (HANDBOOK A-058, docs/plan-history.md Track X.2). `cl.exe` is not a
supported target.

Install the pieces (winget, as on the development machine):

```powershell
winget install --id Microsoft.VisualStudio.2022.BuildTools -e   # workload: Desktop development with C++
winget install --id LLVM.LLVM -e                               # clang-cl, lld-link, clang-tidy (23.x)
winget install --id Ninja-build.Ninja -e
winget install --id KhronosGroup.VulkanSDK -e                  # glslc + validation layers (sets VULKAN_SDK)
```

Then, in a fresh PowerShell with `C:\Program Files\LLVM\bin` on `PATH` (the LLVM installer does not add it;
the Vulkan SDK installer sets `VULKAN_SDK` as a machine variable, so open a new terminal):

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
.\build\windows-release\taw.exe
```

Presets: `windows-debug` (validation layers + AddressSanitizer; UBSan and LeakSanitizer are not available
with clang-cl, so undefined-behaviour and host-leak coverage come from the Linux Debug build), `windows-release`
(optimized, LTO), `windows-profile` (release + Tracy). Verification mirrors Linux:
`tools\verify.ps1 [seconds]`, `tools\tidy.ps1`. The ASan runtime DLL is copied next to `taw.exe` by the build,
so Debug runs need no `PATH` changes. Runs need a real display and GPU: SDL's offscreen driver has no
headless Vulkan surface on Windows (unlike Linux CI's lavapipe setup). The conventions for working on
both systems are in AGENTS.md ("Cross-platform").

## Project layout

```
docs/           Project documents: PLAN, GAME_DESIGN, HANDBOOK, PERF (and the logo above)
cmake/          Build options, dependency pins, shader compilation
kiln/           The engine: platform, core, rendering, audio, physics wrapper, procedural meshes
  include/kiln/   Public headers
  src/            Implementation
  shaders/        Engine shaders (post-processing, lighting)
game/           Taw itself: marble, levels, gameplay
  assets/audio/   Sound clips
  assets/fonts/   UI font (Fira Sans, SIL OFL) with its licence
  assets/icons/   UI icons (medals, stopwatch, flags), and the images tools/ui_icons.cmake cuts them from
```

Kiln does not depend on the game; Taw depends on Kiln.
