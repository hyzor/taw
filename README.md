# Taw

A desktop marble game: roll a glass marble through wooden courses.

Taw runs on **Kiln**, its own small game and rendering engine built on Vulkan.
The marble and the levels are generated procedurally: no textures and no hand-made models.

> *A taw is the shooter marble, the one you play with. Glass marbles are made in a kiln.*

**Status:** early development. The project is at the planning stage; see [PLAN.md](PLAN.md) for the roadmap.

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
| Arrow keys | Roll the marble |
| `R` | Reset to start |
| `Esc` | Quit |

## Tech stack

| | |
|---|---|
| Language | C++23 |
| Build | CMake + Ninja |
| Graphics | Vulkan 1.3 (volk, VMA) |
| Window / input | SDL3 |
| Physics | Jolt Physics |
| Math | GLM |
| Shaders | GLSL compiled to SPIR-V with `glslc` |

Third-party libraries are fetched and pinned by CMake at configure time.

## Building

Build support arrives with the project skeleton (Step 0 in the plan). The intended workflow:

**Requirements**
- A C++23 compiler (clang 23 or GCC 16 recommended)
- CMake 4.x and Ninja
- Vulkan 1.3 capable GPU and driver
- `glslc` (shaderc)
- Vulkan validation layers (for Debug builds)

**Build and run**

```sh
cmake --preset release
cmake --build --preset release
./build/release/taw
```

Presets: `debug` (validation layers, sanitizers), `release` (optimized, LTO), `profile` (Tracy).

## Project layout

```
kiln/      The engine: platform, core, rendering, physics wrapper, procedural meshes
game/      Taw itself: marble, levels, gameplay
shaders/   GLSL shaders
```

Kiln does not depend on the game; Taw depends on Kiln.
