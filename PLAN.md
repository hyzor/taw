# Taw — Implementation Plan

**Taw** is a cross-platform desktop marble game: a glass marble rolling through wooden courses.
It runs on **Kiln**, a small custom game + rendering engine (Vulkan), with third-party physics.
The marble and the levels are procedurally generated.

*(A "taw" is the shooter marble, the one you play with. Glass marbles are made in a kiln.)*

> **Live document.** Update step status, scope and order as work progresses (see [AGENTS.md](AGENTS.md)).
> Decisions and findings are logged with timestamps in [HANDBOOK.md](HANDBOOK.md).
> Status markers: ✅ done · 🚧 in progress · ⏳ planned.

**Current step:** Step 3: Vulkan bootstrap.

**Priorities:** performance, efficiency, responsive controls, and lighting quality.
A glass marble is mostly reflection and refraction, so lighting is a core engine feature, not polish.

## Decisions

| Area | Choice | Notes |
|---|---|---|
| Names | Game **Taw** (`taw`), engine **Kiln** (`kiln`, `namespace kiln`) | |
| Language | **C++23** (clang 23 primary, GCC 16 also supported) | `std::expected`, `std::span`, `std::print`, concepts, designated initializers. Header-based, not C++ modules (SDL3/Vulkan/Jolt are header libraries; modules still add build and clangd friction). Can revisit. |
| Build | **CMake 4.x + Ninja**, deps via `FetchContent` (pinned tags) | Presets `debug`, `release` (LTO), `profile`. Linker `lld`, `ccache` if present. |
| Window / input | **SDL3** | Wayland + X11 + Windows + macOS; Vulkan surface creation. |
| Graphics API | **Vulkan 1.3** core: dynamic rendering, synchronization2, buffer device address | macOS later via MoltenVK. |
| Vulkan helpers | **volk**, **VMA**, **Vulkan-Headers** (fetched, pinned) | |
| Math | **GLM** | |
| Shaders | GLSL → SPIR-V via `glslc` at build time | |
| Physics | **Jolt Physics** | |
| Profiling | **Tracy** (optional, `profile` preset) | CPU zones + GPU timestamps. |
| Controls | **Keyboard only**: arrow keys roll, `R` resets | Mouse/gamepad later. |
| Marble | **Glass sphere**, look generated in the shader | Plain sphere mesh; the swirl inside is computed by the shader. |
| Levels | **Wooden** courses, wood grain generated in the shader | No texture files. |

## Look and lighting

### Glass marble
- Sphere mesh; the fragment shader treats the marble as an **analytic sphere**. It refracts the view ray in,
  traces through the interior, and refracts it out. That makes the refraction exact and cheap for one object.
- **Interior swirl** (classic cat's-eye / swirl ribbons): a few curved ribbon surfaces defined in the marble's
  object space and intersected or ray-marched along the internal ray, with a short fixed step count.
  Defined in object space, so the swirl rotates with the ball and makes rolling visible.
  A seed picks ribbon colors, count and twist.
- **Fresnel** (Schlick) blends reflection and refraction; slight tint and absorption through the glass (Beer–Lambert).
- What the glass shows:
  - **Reflection:** prefiltered environment cubemap (see below).
  - **Refraction:** the already-rendered opaque scene (a copy of the HDR color buffer), sampled at a refracted offset.
    That way the wooden track is visible, distorted, through the marble. The environment cubemap is the fallback at screen edges.
- Specular highlight from the sun on the outer surface; optional fake caustic (a bright spot in the marble's shadow) later.

### Wood
- Procedural **wood grain** in the fragment shader: growth rings from distance to a per-plank axis, distorted with 3D noise,
  plus fine fibers. Each plank gets a random offset and orientation, so no two look alike.
- Species via per-vertex attributes (e.g. light maple track, darker walnut walls), with varnish as a clear-coat-ish specular layer.
- Bevelled edges on generated pieces so they catch light.

### Lighting pipeline
- **HDR** rendering (`R16G16B16A16_SFLOAT`) → **tonemapping** (ACES-fit or AgX) → swapchain.
- **PBR** shading (metallic/roughness, GGX) for the wood; the glass uses its own shader with the same lights.
- **Image-based lighting:** a procedural environment (sky gradient, sun, soft "workshop" shapes) rendered once into a cubemap,
  then prefiltered (specular mip chain + irradiance) and a BRDF lookup table, all generated on the GPU at startup.
- **Directional sun + shadow map** (single cascade to start; the level is small), with PCF soft filtering.
  The glass marble casts a lighter, tinted shadow.
- Later: SSAO or baked AO for the wooden joints; bloom on bright highlights.

## Performance and responsiveness strategy

These rules apply from Step 0 and are not left for a polish pass at the end.

**Input latency**
- Input is polled right before each simulation tick; simulation runs at a fixed **240 Hz** (~4 ms per tick).
- Rendering interpolates between the last two ticks, which adds at most one tick (~4 ms) of visual delay.
- Present mode **MAILBOX** if available, else **FIFO**; **IMMEDIATE** behind a flag for latency testing.
- **2 frames in flight**; the CPU waits on the frame fence as late as possible. `VK_KHR_present_wait` pacing later if measurably better.
- Control feel: torque plus a small assist force for immediate response, stronger braking when reversing.

**CPU efficiency**
- No heap allocations in the steady-state frame loop; a per-frame linear allocator for scratch memory.
- Data-oriented scene: components in contiguous arrays, entities as indices, no virtual dispatch in hot paths.
- One command buffer per frame, recorded single-threaded.

**GPU efficiency**
- All static level geometry merged into **one vertex/index buffer → one draw call** (plus one for the shadow pass).
- Device-local meshes uploaded once; per-frame data in persistently mapped buffers; per-object data in push constants.
- Pipelines created up front with an on-disk pipeline cache.
- IBL cubemaps, prefilter and BRDF LUT generated **once** at startup, not per frame.
- The refraction copy is a single image copy (or a mip-chain blit) per frame; the glass shader is costly per pixel but covers a small part of the screen.

**Measurement**
- Built-in frame stats: CPU frame time, GPU time per pass (timestamp queries), tick count; logged once per second in Debug/Profile.
- Tracy in the `profile` preset.
- Release: `-O3`, LTO, no asserts; optional `x86-64-v3` for local builds.

## Architecture

Two layers, with a one-way dependency: **taw → kiln**. Kiln knows nothing about marbles.

```
taw/
  CMakeLists.txt
  CMakePresets.json
  cmake/              # dependency fetching, shader compile helper
  kiln/               # the engine (static library)
    include/kiln/     # public headers, mirroring src/
    src/
      platform/       # SDL3 window, keyboard input, timing
      core/           # app loop, logging, allocators, scene, transforms
      render/         # Vulkan context, swapchain, pipelines, meshes, lighting, IBL, shadows, post
      physics/        # thin wrapper over Jolt
      procgen/        # mesh generators (icosphere, bevelled box, ramp), noise
    shaders/          # engine shaders (post, IBL, shadows)
  game/               # Taw (executable)
    src/
      main.cpp
      marble/         # marble parameters + controller
      level/          # level description, generator, goal/reset logic
    shaders/          # game shaders (glass marble, wood)
```

## Steps

Each step builds, runs and has a clear visible result before the next one starts.

### Step 0: Project skeleton · ✅ done (2026-12-10)
- CMake project with `kiln` (static lib) and `taw` (executable) targets; presets `debug`, `release`, `profile`.
- FetchContent for SDL3, Vulkan-Headers, volk, VMA, GLM, Jolt (Tracy optional); shader compile step via `glslc`.
- Strict warnings, ASan/UBSan in Debug, LTO in Release, `lld`, `compile_commands.json` for clangd.
- **Done when:** `cmake --preset debug && cmake --build --preset debug` produces `taw`, which prints a log line.

### Step 1: Window and platform layer · ✅ done (2026-12-10)
- SDL3 init, resizable window, event pump, quit on close or Escape.
- Keyboard state with *pressed / held / released* per tick, from key events so short taps are never missed (HANDBOOK A-010).
- Temporary software-framebuffer placeholder so Wayland shows the window before Vulkan exists (HANDBOOK F-006); removed in Step 3.
- `--run-for <seconds>` for unattended runs.
- High-resolution clock.
- **Done when:** an empty window opens on Wayland, resizes and closes cleanly; arrow-key states are logged.

### Step 2: Core game engine · ✅ done (2026-12-10)
- `Application` loop: fixed 240 Hz simulation with a clamped accumulator, variable-rate render with an interpolation alpha.
- Logging (`std::format`-based), asserts. (Linear frame allocator moved to Step 4, HANDBOOK A-013.)
- Data-oriented scene: entities as indices; `Transform` (previous + current, for interpolation) in arrays.
  Render and physics components arrive in Steps 4 and 8.
- Input actions (`RollForward/Back/Left/Right`, `Reset`) mapped to keys.
- **Done when:** a test entity moves in the fixed tick, the tick rate is stable regardless of frame rate, and frame stats are logged.

### Step 3: Vulkan bootstrap · 🚧 in review (awaiting manual resize test)
- Instance + validation + debug messenger (Debug only); surface from SDL3. Setup via vk-bootstrap (HANDBOOK A-016).
- Device selection (prefer discrete, accept integrated) with required 1.3 features; graphics/present queue.
- Swapchain with MAILBOX/FIFO and recreation on resize or minimize; 2 frames in flight.
- Remove `Window::present_placeholder()` (Step 1 workaround).
- GPU timestamp queries.
- **Done when:** the window clears to an animated color with zero validation errors, and resizing works.

### Step 4: Rendering basics · ⏳ planned
- Buffer/image helpers on VMA; staging uploads; persistently mapped per-frame buffers.
- Per-frame scratch allocator (`std::pmr::monotonic_buffer_resource`), HANDBOOK A-013.
- HDR color target + depth (`D32_SFLOAT`, reverse-Z); tonemap pass to the swapchain.
- Pipeline builder + on-disk pipeline cache.
- `Mesh` (ranges in shared vertex/index buffers), camera uniforms, push constants.
- **Done when:** a spinning cube renders with simple lighting through the HDR → tonemap path, with per-pass GPU timings logged.

### Step 5: Lighting core · ⏳ planned
- PBR (GGX) shading for opaque surfaces; directional sun.
- Procedural environment → cubemap → prefiltered specular mips + irradiance + BRDF LUT (compute shaders, once at startup).
- Sun shadow map with PCF.
- Skybox drawn from the environment cubemap.
- **Done when:** a test scene (spheres with varying roughness on a floor) shows correct reflections, soft shadows and
  smooth highlights; startup IBL generation is timed.

### Step 6: Procedural meshes and materials · ⏳ planned
- Generators: **icosphere**, bevelled box, ramp.
- Wood shader: procedural grain, per-plank variation, species colors, varnish.
- **Glass marble shader**: analytic sphere refraction, interior swirl ribbons, Fresnel reflection/refraction,
  absorption, and refraction of the scene through a copy of the HDR buffer. Seeded appearance.
- **Done when:** a marble sits on a wooden plank, the wood is visible distorted through the glass, the swirl reads clearly,
  and changing the seed changes the marble.

### Step 7: Level generation (super simple first) · ⏳ planned
- Level description: a grid of tiles (`Floor`, `RampUp`, `Goal`) with heights, plus a start position.
- The generator produces **one merged render mesh** and **collision shapes** from the same data.
- First level, hard-coded: start pad → straight wooden track with low side rails → one ramp up → flat section → goal pad.
- Later: generate the description from a seed.
- **Done when:** the level renders in one draw call, lit and shadowed, and a keyboard fly camera can inspect it.

### Step 8: Physics integration · ⏳ planned
- Jolt wrapper: world, broadphase layers, job system sized to the CPU, stepping inside the 240 Hz tick.
- Static bodies for tiles (boxes; convex hull for the ramp); dynamic sphere for the marble.
  Glass-on-wood tuning: glass density, low restitution (small bounce), moderate friction, light rolling resistance.
- Physics → transform sync with render interpolation.
- **Done when:** the marble drops onto the track, rolls down the ramp convincingly and comes to rest.

### Step 9: Gameplay · ⏳ planned
- Arrow keys roll the marble relative to the camera (torque + small assist force, braking when reversing).
- Smoothed third-person follow camera (fixed angle; no mouse).
- Fall detection → instant respawn (`R` also resets); goal trigger → "level complete" + time (log / title bar to start).
- **Done when:** the level is playable start to finish and the controls feel immediate.

### Later (not in the first pass)
- Bloom, SSAO or baked AO, fake caustics under the marble, MSAA or TAA.
- On-screen HUD (timer), Dear ImGui debug panel (physics params, seeds, lighting params).
- Seeded level generation, multiple levels, checkpoints.
- Audio (glass rolling on wood, tied to speed), gamepad, mouse camera.
- CI builds for Windows; macOS via MoltenVK.

## Toolchain (checked 2026-12-10)

All current: GCC 16.2, clang/lld 23.1, CMake 4.5, Ninja 1.13, shaderc/glslc 2026.4, SPIRV-Tools 1.4.363,
Vulkan loader/headers/validation layers 1.4.363, Mesa RADV 26.3, SDL3 3.4.22, gdb 18.1, RenderDoc 1.46, ccache 4.14.
