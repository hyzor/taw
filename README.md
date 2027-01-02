<p align="center">
  <img src="docs/taw-logo.jpg" alt="Taw" width="640">
</p>

# Taw

[![CI](https://github.com/hyzor/taw/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/hyzor/taw/actions/workflows/ci.yml)
[![CodeQL](https://github.com/hyzor/taw/actions/workflows/codeql.yml/badge.svg?branch=main)](https://github.com/hyzor/taw/actions/workflows/codeql.yml)

A desktop marble game: roll a glass marble through wooden courses, against the clock.

Taw runs on [**Kiln**](https://github.com/hyzor/kiln), a small game and rendering engine built on Vulkan and made alongside it. The marble, the wood and the
course geometry are generated procedurally: no textures and no hand-made models.

> *A taw is the shooter marble, the one you play with. Glass marbles are made in a kiln.*

**Status:** early development. Five courses, a tutorial, and endless random courses in five difficulties. Runs on Linux and Windows.

## Controls

Keyboard and controller work side by side; a controller can be plugged in at any time. PlayStation 4 and 5, Xbox 360,
Xbox One and Xbox Series controllers are supported, and others that SDL knows.

| Key | Controller | Action |
|---|---|---|
| `WASD` | Left stick, D-pad | Roll the marble |
| `Space` | Bottom button (Cross, A) | Jump, whenever the marble is on the ground |
| Arrow keys, mouse | Right stick | Turn and tilt the camera |
| `C` | Click the right stick | Swing the camera back to the course's own view |
| Arrow keys, mouse in the menu | Left stick, D-pad | Move and choose |
| `R` | Top button (Triangle, Y) | Restart the run |
| `N` | Back, View or Create | On a random course: another one of the same difficulty |
| `Enter` | Bottom button (Cross, A) | Next course, after finishing; select in the menu |
| `Esc` | Options, Menu or Start | Menu (pauses the game): courses, [random courses](docs/USAGE.md#generated-courses), [marbles](docs/USAGE.md#marbles), these controls, settings |
| Left/right arrows, `Tab` in the menu | D-pad, shoulder buttons | Change tab under Courses |
| `Del` in the menu | Left button (Square, X) | Delete a saved course, after asking |
| `Esc` in the menu | Right button (Circle, B) | Back a screen, then out of the menu |
| `F11` or `Alt+Enter` | | Fullscreen |
| `F12` | | Screenshot |

## Building

You need:

- clang 23 or GCC 16 (Windows: clang-cl 23)
- CMake 4.x and Ninja
- `glslc` (shaderc), and the Vulkan validation layers for debug builds
- A GPU and driver with Vulkan 1.3 and `VK_KHR_push_descriptor`

Clone with the engine, which is a git submodule:

```sh
git clone --recurse-submodules https://github.com/hyzor/taw.git
```

In a clone without it, and after every pull, run `git submodule update --init`. CMake downloads the other libraries on the first run.

### Building on Linux

```sh
cmake --workflow --preset release
./build/release/taw
```

Other presets: `debug` (validation layers, sanitizers) and `profile` (release + Tracy).

### Building on Windows

Install the toolchain:

```powershell
winget install --id Microsoft.VisualStudio.2022.BuildTools -e   # workload: Desktop development with C++
winget install --id LLVM.LLVM -e
winget install --id Ninja-build.Ninja -e
winget install --id KhronosGroup.VulkanSDK -e
```

Add `C:\Program Files\LLVM\bin` to `PATH`, open a new terminal, then:

```powershell
cmake --workflow --preset windows-release
.\build\windows-release\taw.exe
```

Other presets: `windows-debug` and `windows-profile`.

## Tech stack

C++23, Vulkan 1.3 (volk, VMA, vk-bootstrap), SDL3, Jolt Physics, GLM, and GLSL compiled to SPIR-V.
The UI font is Fira Sans (SIL Open Font License 1.1).

## Project layout

| Path | Contents |
|---|---|
| `kiln/` | The engine, a submodule: [hyzor/kiln](https://github.com/hyzor/kiln), with its own plan, rules and tests |
| `game/` | Taw itself: marble, levels, gameplay |
| `cmake/` | The game's own dependency pins; the rest of the build is in `kiln/cmake/` |
| `tools/` | Verification and lint scripts |
| `docs/` | Project documents |

## Documentation

- [Usage](docs/USAGE.md): command-line options, debug keys, benchmark, screenshots, levels, saved files
- [Plan](docs/PLAN.md): the roadmap
- [Game design](docs/GAME_DESIGN.md): game and level design
- [All documents](docs/README.md)
- [AGENTS.md](AGENTS.md): working rules for contributors and AI agents
