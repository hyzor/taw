# Taw — Implementation Plan

**Taw** is a cross-platform desktop marble game: a glass marble rolling through wooden courses.
It runs on **Kiln**, a small custom game + rendering engine (Vulkan), with third-party physics.
The marble and the levels are procedurally generated.

*(A "taw" is the shooter marble, the one you play with. Glass marbles are made in a kiln.)*

> **Live document.** Update step status, scope and order as work progresses (see [AGENTS.md](AGENTS.md)).
> Decisions and findings are logged with timestamps in [HANDBOOK.md](HANDBOOK.md).
> Game design, level design and aesthetics live in [GAME_DESIGN.md](GAME_DESIGN.md); this plan is the
> implementation side, and engine work is pulled by design needs from there.
> Status markers: ✅ done · 🚧 in progress · ⏳ planned.

**Current step:** Step 10.2 in progress (moving platforms and obstacles). 10.2f (screen-space reflections for
metal) is ✅ done as the interim step (2026-12-13: merged PR #60/#64, tuning PR #66, cost measured and
re-looked, G-040/F-043 — planks mirror on pegs and the look is accepted for now, but the marble's reflection
stays a flat proxy and the peg views' `transparent` pass ran ≈ 0.50 ms (720p) / ≈ 0.85 ms (1920×1142) above
the no-metal baseline at the same sizes — a pass difference, not an isolated march cost, F-043); 10.2g
(dynamic reflection probe) slices 1-2 are merged (#75, #78); slice 3 (game integration) is implemented and
playtested (G-043/G-044/G-045: pegs mirror the world, sky reflection good after the probe-LOD floor;
peg-side band/wedge fixed by keeping SSR layered for downward rays and floor exits, A-076/A-077,
re-playtest pending), GPU cost measurement on the 780M still
against the 0.5 ms budget -- 10.2g is not done until then. It carries the remaining metal look (the marble
with its swirl in reflections, rays that leave the screen), before 10.2e; 10.2h (sky and clouds) is
implemented as a cloud sea (G-042), merged (#79). Track X done (X.1–X.5). Track A (audio): A.1, the rolling sound, in progress.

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
| Controls | **Keyboard only**: arrow keys roll, `R` resets (`N`: next marble look, for testing) | Mouse/gamepad later. |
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
- Later: dither before 8-bit output in `tonemap.frag` (the smooth sky gradient shows 1-level banding, F-045);
  re-look at the environment cube's dark ground now that the visible world below is a cloud deck (G-042).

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

### Step 3: Vulkan bootstrap · ✅ done (2026-12-10)
- Instance + validation + debug messenger (Debug only); surface from SDL3. Setup via vk-bootstrap (HANDBOOK A-016).
- Device selection (prefer discrete, accept integrated) with required 1.3 features; graphics/present queue.
- Swapchain with MAILBOX/FIFO and recreation on resize or minimize; 2 frames in flight.
- Remove `Window::present_placeholder()` (Step 1 workaround).
- GPU timestamp queries.
- **Done when:** the window clears to an animated color with zero validation errors, and resizing works.

### Step 4: Rendering basics · ✅ done (2026-12-10)
Goal: a lit, spinning cube rendered into an HDR target, tonemapped to the swapchain, with per-pass GPU timings.
Split into sub-steps, **one PR each**, each building, running validation-clean and showing a visible or logged result.

**Design decisions for Step 4** (recorded in HANDBOOK when implemented):
- **Per-frame data via buffer device address (BDA):** per-frame uniform data (camera, time, light) lives in a
  persistently mapped buffer per frame in flight; shaders get its 64-bit address in push constants. No descriptor
  sets needed for buffers.
- **Textures/images via push descriptors** (`VK_KHR_push_descriptor`, core in Vulkan 1.4, widely supported on 1.3
  drivers including RADV, NVIDIA, Intel and MoltenVK): bound per pass with no descriptor pools to manage.
  Becomes a device requirement in 4.4.
- **Vertex input:** classic vertex buffers + `vkCmdBindVertexBuffers` (one interleaved binding), not vertex pulling:
  fast everywhere, easy to inspect in RenderDoc. Revisit if a measurement says otherwise.
- **Reverse-Z with an infinite far plane:** depth `D32_SFLOAT`, cleared to 0, compare `GREATER`. Best precision
  for large view distances.
- **HDR target:** `R16G16B16A16_SFLOAT`, linear Rec.709. **Tonemapper:** AgX (base look), applied in a
  fullscreen-triangle pass that writes the sRGB swapchain. ACES fit kept as an option for comparison.
- **Uploads:** load-time only for now, through a staging buffer and a one-shot command buffer on the graphics queue
  with a fence. A dedicated transfer queue only if loading becomes measurably slow.
- **Pipeline cache** saved to the user's preference directory (`SDL_GetPrefPath`); drivers validate cache headers,
  so a stale or foreign cache is simply ignored.

#### 4.1 GPU memory with VMA · ✅ done (2026-12-10)
- Create the `VmaAllocator` in `GpuContext` (Vulkan 1.3, volk function pointers, BDA flag).
- RAII `Buffer` (handle, allocation, size, optional persistent mapping, device address) and `Image`
  (handle, allocation, view, format, extent) types with creation helpers in `kiln/render/`.
- `taw --self-test` mode runs these checks on the GPU and exits 0/1 (HANDBOOK A-019).
- **Done when:** test buffers (device-local, host-visible mapped) and a test image are created and destroyed;
  VMA statistics are logged at startup; validation clean; VMA reports no leaked allocations at shutdown.

#### 4.2 Upload path · ✅ done (2026-12-10)
- `UploadBatch`: collects buffer and image uploads, copies data into one staging buffer, records copies
  (with layout transitions for images) into a one-shot command buffer, submits with a fence and waits.
- **Done when:** a device-local test buffer is uploaded and read back through a host-visible buffer, contents
  verified; upload time logged.
- Done as `UploadBatch` + `OneShotCommands` (`kiln/render/upload.hpp`, HANDBOOK A-028); the self test also uploads
  and reads back an RGBA8 image. Overlapping uploads to one destination in a batch are rejected (F-017).

#### 4.3 Shaders, pipeline builder, pipeline cache · ✅ done (2026-12-10)
- Locate compiled SPIR-V next to the executable (`SDL_GetBasePath()` + `shaders/`) and load it into shader modules.
- `GraphicsPipelineBuilder`: shaders, vertex layout, topology, rasterization (cull mode), depth test/write/compare,
  color attachment formats (dynamic rendering), blending, push-constant range; dynamic viewport/scissor.
- On-disk pipeline cache: load at startup, save at shutdown, log hit/size and pipeline creation time.
- **Done when:** the tonemap pipeline (fullscreen triangle + placeholder fragment shader) is created at startup;
  the second run loads the cache and creation is faster; validation clean.
- Done as `ShaderModule`, `PipelineCache` and `GraphicsPipeline` + `GraphicsPipelineDesc` (a designated-initializer
  struct instead of a fluent builder) in `kiln/render/pipeline.hpp` (HANDBOOK A-029). The renderer draws the
  placeholder tonemap pass every frame. Cache miss 5.7 ms → hit 0.45 ms (Debug), 3.4 ms → 0.07 ms (Release).
  Pipeline recreation on a swapchain format change was exercised by temporarily forcing it: rebuilt cleanly, and a
  forced failure stops the renderer (exit 1) without leaks or validation messages.

#### 4.4 HDR target, depth, tonemapping, per-pass timings · ✅ done (2026-12-10)
- HDR color and depth targets owned by the renderer, sized to the swapchain, recreated on resize.
- Frame becomes two passes: **scene** (clears HDR + depth) → **tonemap** (samples HDR through a push descriptor,
  AgX, writes the swapchain). Correct sync2 barriers between them.
- Require `VK_KHR_push_descriptor`.
- Timestamp queries per pass (named), reported in frame stats as `scene x ms, tonemap y ms`.
- **Done when:** the clear color is now an HDR value (above 1.0) and visibly tonemapped; resizing recreates the
  targets; per-pass GPU times are logged; validation (including sync validation) clean.
- Done (HANDBOOK A-031): `begin_scene`/`end_scene` render into RGBA16F + D32 targets, `end_frame` runs AgX through
  a push descriptor. The self test tonemaps 0 / 0.18 / 1 / 16 on the GPU and matches a CPU reference exactly
  (0, 128, 202, 254 in sRGB). The clear color is now HDR (red ≈ 1.4). Per-pass GPU time at 1280x720 (780M):
  scene 0.12 ms, tonemap 0.21 ms. Resizes to 800x600 and 1600x900 rebuilt the targets cleanly (forced in a
  temporary test patch); minimize was handled, restore not exercised.

#### 4.5 Per-frame data, camera, allocation tracking · ✅ done (2026-12-10)
- Per-frame persistently mapped buffer per frame in flight (`Dynamic` memory), `FrameData`: view, projection,
  view-projection and its inverse, camera position, sun direction/color, time. Shaders read it through a buffer
  device address in push constants (`kiln/shaders/frame_data.glsl`, `GL_EXT_buffer_reference`).
  API: `Renderer::set_frame_data(frame, make_frame_data(camera, aspect, sun, time))`, `Frame::frame_data`.
- `Camera` (`kiln/render/camera.hpp`): position, orientation, vertical FOV, near plane; reverse-Z infinite
  projection in Vulkan clip space (Y flipped in the matrix); `yaw_pitch_orientation()`.
- `Renderer::draw_sky()`: procedural sky (`sky.frag`, gradient by view direction + sun disk), the scene's background.
  Taw shows it from a slowly turning camera that follows the marble.
- **Heap allocation tracking:** counting global `operator new`/`delete` (`kiln/src/core/new_delete.cpp`, compiled
  into the executable), `KILN_TRACK_ALLOCATIONS` option (on; off automatically in Debug with sanitizers). Frame
  stats report allocations per second and warn on steady-state allocations (after 1 s warm-up); a summary at exit
  feeds `tools/verify.sh`, which now also runs the Release game and requires zero.
- The per-frame scratch allocator moved to 4.7, where its first consumer (the draw list) appears (HANDBOOK A-033).
- **Result:** the frame loop makes **0 tracked C++ heap allocations** (C libraries and drivers calling `malloc`
  aren't counted; 21 000+ uncapped frames in 5 s, Release; also 0 during
  warm-up). A resize allocates 16 times per swapchain rebuild, reported as a warning. Self tests: camera
  conventions on the CPU, and the sky rendered on the GPU for three cameras matches a CPU reference within 1e-3
  (frame data reaches the shader through its address; the sky follows the view). Scene pass with the sky
  0.14 ms at 1280×720 on the Radeon 780M (was 0.11 ms with only the clear). Validation clean, including resize.

#### 4.6 Meshes · ✅ done (2026-12-10)
- Vertex format (`kiln/render/mesh.hpp`): position, normal, UV, RGBA8 color, interleaved, 36 bytes;
  `kVertexLayout` for pipelines.
- `MeshPool`: shared device-local vertex and index buffers (32-bit indices), meshes appended at load time through
  an `UploadBatch` as ranges (`MeshRange`: first index, count, vertex offset); bump allocation, `reset()` for
  level changes. Owned by the `Renderer` (`renderer.meshes()`, capacity in `RendererDesc`).
- `procgen::box()` (`kiln/procgen/box.hpp`): 24 vertices with per-face normals, 36 indices, counter-clockwise
  from outside.
- **Result:** Taw generates a cube at startup and logs `Mesh 'cube': 24 vertices at offset 0, 36 indices from 0
  (1008 bytes uploaded in ~2 ms)`. Self tests: box geometry (outward normals, winding, extents); pool ranges, rejection
  of full-pool and out-of-range meshes, and a byte-exact readback of both buffers. Validation clean.

#### 4.7 Spinning lit cube · ✅ done (2026-12-10)
- Forward pipeline (`mesh.vert`, `lit.frag`): model matrix and color in push constants, camera and sun from the
  per-frame data via BDA; Lambert + normalized Blinn-Phong from the sun, the sky as ambient light, linear HDR;
  reverse-Z depth test and write, back faces culled (counter-clockwise front faces). `Renderer::draw_meshes()`.
- Per-frame scratch allocator (moved from 4.5): `FrameArena`, a `std::pmr::monotonic_buffer_resource` over a
  1 MiB buffer owned by the game loop, reset before every `render()` (`FrameContext::arena`), with a counting
  upstream that warns on overflow. First consumer: the frame's draw list (`append_mesh_draws()`).
- `MeshRenderer` component in `kiln::Scene` (mesh range + color); Taw's marble entity is a cube that spins in
  `tick()` and is drawn interpolated in `render()`. The camera no longer orbits (fixed orientation, following the
  marble), so the only motion is the cube's spin. The sun's color is now its irradiance; the sky draws the disk 15×
  brighter.
- Mirrored models (negative determinant) draw through a clockwise-front-face pipeline; singular ones are skipped.
  The renderer and the self test share the recording code (`kiln/render/mesh_draw.hpp`).
- **Result:** the lit cube spins under the sky; Release, uncapped: 0 heap allocations over 20 759 frames. GPU at
  1280×720 on the Radeon 780M (Debug shaders, uncapped): scene 0.151 ms (sky + cube), tonemap 0.096 ms. A GPU self
  test renders a near box (normal and mirrored) and a larger box behind it through the renderer's recording code and
  matches the centre pixel to a CPU lighting reference; it fails as expected with inverted front faces, the depth
  test off, LESS instead of GREATER, or a mirrored model drawn with the normal pipeline. Validation clean. The spin
  was confirmed smooth by eye by the user (default run).

### Step 5: Lighting core · ✅ done (2026-12-10)
Goal: physically based lighting for opaque surfaces: GGX from the sun, image-based lighting from a procedural
environment, and a soft sun shadow.
Split into sub-steps, **one PR each**, each building, running validation-clean and showing a visible or logged result.

**Design decisions for Step 5** (recorded in HANDBOOK when implemented):
- **BRDF:** Cook-Torrance with GGX distribution, height-correlated Smith visibility and Schlick Fresnel; Lambert
  diffuse. Metallic/roughness parameters (perceptual roughness, squared for alpha), F0 = 0.04 for dielectrics.
  The same functions live in one shader include (`brdf.glsl`) and are mirrored on the CPU by the self tests.
- **Material per draw in push constants:** `MeshDraw`/`MeshRenderer` gain `roughness` and `metallic`; push constants
  stay within the guaranteed 128 bytes (model 64 + color 16 + frame address 8 + material 8 = 96).
- **The sun is not in the environment map:** it is the analytic directional light (and casts the shadow), so it
  isn't counted twice. The environment is the sky gradient plus a few soft bright "workshop" panels that give
  glossy surfaces something to reflect; the skybox adds the sun disk analytically, as `sky.frag` does now.
- **IBL generated on the GPU once at startup** with compute shaders, in one one-shot submission, timed with
  timestamps and logged: environment cube 256² RGBA16F with a mip chain (for filtered importance sampling);
  prefiltered specular cube 128² RGBA16F, 6 mips, roughness = mip / 5; irradiance cube 32² RGBA16F; split-sum
  BRDF LUT 128² RG16F (Karis 2013). Regenerated only if the environment changes (not per frame).
- **Binding:** lit shaders get the IBL images and the shadow map through one push-descriptor set (combined image
  samplers), as the tonemap pass does; no descriptor pools.
- **Shadow:** one orthographic cascade fitted to a bounding sphere given by the game (`set_shadow_bounds()`; the
  level is small), D32 2048², reverse-Z like the main view, slope-scaled depth bias plus a normal offset, PCF with a
  comparison sampler (hardware 2×2 per tap, a 4×4 tap grid). New GPU pass `shadow` in the frame stats. The glass
  marble's lighter, tinted shadow comes with the glass shader (Step 6).
- **Icosphere moves here from Step 6:** the test scene needs spheres.

#### 5.1 PBR direct lighting, icosphere, test scene · ✅ done (2026-12-10)
- `procgen::icosphere(subdivisions)` (`kiln/procgen/icosphere.hpp`): shared vertices, smooth normals, UVs, CCW.
- `brdf.glsl` (GGX, Smith, Schlick); `lit.frag` uses it for the sun. Ambient stays the sky-based approximation
  (diffuse only) until 5.3. Material (roughness, metallic) in `MeshDraw`, `MeshRenderer` and push constants.
- Taw shows a **lighting test scene** until levels exist (Step 7): a floor box, two rows of spheres (dielectric and
  metal) with roughness 0 → 1, and the spinning cube as the marble placeholder.
- **Done when:** highlights shrink and sharpen as roughness falls, metals take their albedo as specular color;
  self tests: icosphere geometry (unit radius, outward normals, winding), and the BRDF evaluated on the GPU for a
  few (n·l, n·v, roughness, metallic) points matches a CPU reference. Validation clean, zero frame-loop allocations.
- **Result** (HANDBOOK A-037): `brdf.glsl` + `lit.frag`; the sun's highlight is never narrower than its 1.8° disk
  (GGX alpha ≥ 0.0316), so roughness 0 shows a small round highlight instead of a sub-pixel spark.
  `procgen::icosphere()` (capped at 6 subdivisions; UV seam and poles handled). Taw's test scene: blue plastic row
  in front, gold row behind, roughness 0 → 1 left to right; the camera moved higher and further back (camera-space
  offset (0, 1.1, 6.7), pitch −0.47) so the whole cube sits below the spheres on screen (CodeRabbit, PR #26). Smooth metals look black away from the highlight, as expected
  until 5.3 (no specular ambient). Self tests: icosphere geometry (winding, unit radius, closed volume, seam), and a
  sweep of six BRDF cases (rough, highlight peak with and without the sun-lobe clamp, metal, n·v = 0.27, sun behind)
  through the renderer's recording path matches the CPU reference within 1e-4 relative. Release: 0 heap
  allocations over 15 325 uncapped frames. GPU at 1280×720 (780M, Debug, uncapped): scene 0.260 ms (was 0.151 with
  sky + cube; now ~62k triangles), tonemap 0.092 ms. Validation clean.

#### 5.2 Compute pipelines, cubemaps, environment and skybox · ✅ done (2026-12-10)
- `ComputePipeline` (+ desc) in `pipeline.hpp`; `Image` gains array layers / cube compatibility and per-mip views
  for storage writes; RAII `Sampler`.
- `env.comp`: renders the procedural environment (sky gradient + workshop panels, no sun) into the environment
  cube, then its mip chain (blits). One-shot at renderer creation, GPU time logged.
- Skybox: `sky.frag` samples the cube instead of computing the gradient, plus the analytic sun disk.
- **Done when:** the skybox looks like the old sky plus the panels; self test: cube texels match a CPU reference of
  the environment function per face (checks face orientation), and mips average their parents.
- **Result** (HANDBOOK A-038, F-021): `Environment` (`kiln/render/environment.hpp`) owns the cube and its sampler;
  `ComputePipeline`, `Sampler`, `ImageView` and cube/array `Image`s are new engine types; the skybox is shared code
  (`kiln/render/sky_draw.hpp`) used by the renderer and the self test. Three panels: an overhead softbox, a window
  to the left and a warm strip light front right. Generation (256², 9 mips): 0.17 ms GPU, 1.1 ms CPU including
  pipeline creation (Release, pipeline cache hit); 0.39 ms GPU in Debug. Self tests: every texel of a 16² cube
  matches the CPU environment (worst 9.4e-4 relative, fp16), mip 1 equals the 2×2 average of mip 0 (8.1e-4); the
  skybox through the production path matches the analytic sky for six views whose centres sample all six faces
  (≤ 0.8% away from the gradient's two kinks, F-021; 3% allowed, 12% within 1.2° of the horizon, all channels).
  Hardware sampling confirms the orientation where the content allows it: a view straight at the window sees it at
  the centre, looking down sees the ground and looking up the zenith; the uniform ground can't reveal a flip within
  the −Y face. The graphics queue family is now chosen to support compute too (CodeRabbit, PR #27). GPU at 1280×720 (780M, Debug, uncapped): scene 0.297 ms (was 0.260; sampling the cube
  instead of the analytic gradient), tonemap 0.091 ms. Release: 0 heap allocations over 13 534 uncapped frames.
  Validation clean (including sync validation).

#### 5.3 Image-based lighting · ✅ done (2026-12-10)
- Compute shaders: irradiance convolution, GGX prefiltered specular (importance sampling with filtered sampling from
  the environment mips), BRDF LUT. Generated after the environment, same submission; total time logged.
- `lit.frag`: diffuse irradiance + split-sum specular (with multi-scatter energy compensation if cheap), replacing the
  sky ambient.
- **Done when:** smooth spheres mirror the panels and the sky, rough ones show a blurred, dimmer reflection, and
  metals don't go black in the shade; self tests: BRDF LUT at sample points vs a CPU reference, a white furnace test
  (uniform environment → irradiance and prefiltered texels equal the environment, LUT scale + bias ≤ 1).
  Startup IBL generation time logged (Debug and Release).
- **Result** (HANDBOOK A-039, F-022): `Environment` now also owns the irradiance cube (32², E/π), the prefiltered
  specular cube (128², 6 mips for roughness 0, 0.2, ..., 1) and the BRDF LUT (128², RGBA16F), generated by
  `irradiance.comp`, `specular.comp` and `brdf_lut.comp` in the same submission as the environment. `lit.frag`
  uses diffuse irradiance plus split-sum specular with multiple-scattering compensation (Fdez-Agüera); the maps are
  pushed as one descriptor set per `record_mesh_draws()`. Smooth spheres mirror sky, ground and panels, rough ones
  blur and dim, metals keep their color in the shade. Self tests: white furnace (irradiance and every specular
  mip equal the uniform radiance, worst 4.9e-4), LUT texel for texel against the CPU integration (4.9e-4,
  A + B ≤ 1, ≥ 0.9995 when smooth), irradiance of the procedural environment against a fine CPU integration
  (≤ 2.2%, F-022), the roughest specular mip against the same GGX estimator on the CPU (≤ 1%, F-022), the lit
  and BRDF tests now include the IBL terms under a uniform environment (≤ 1e-4), and per-mip colors check that
  roughness selects the specular mip (lod 2 and 2.5). Generation: IBL 5.5 ms GPU (Release and Debug alike),
  13 ms CPU for environment + IBL including pipeline creation (Release). Scene pass 0.298 → 0.339 ms (780M, Debug, uncapped). Release: 0 heap allocations in the
  frame loop. Validation clean.

#### 5.4 Sun shadow map with PCF · ✅ done (2026-12-10)
- Shadow pass before the scene pass: depth-only pipeline (`shadow.vert`, no fragment shader) drawing the same draw
  list; light-space matrix in `FrameData`; `shadow` GPU timing.
- `lit.frag`: PCF lookup on the sun term only (IBL is unshadowed: no ambient occlusion yet).
- **Done when:** the spheres and the cube cast soft-edged shadows on the floor without acne or visible peter-panning;
  self test: a depth-only draw of a known quad into the shadow map gives the expected depths and the PCF lookup
  returns 0, 1 and a partial value at a shadow edge. Shadow pass time logged; validation (including sync) clean.
- **Result** (HANDBOOK A-040): `ShadowMap` (`kiln/render/shadow.hpp`: D32 2048², comparison sampler, depth-only
  pipeline) and `record_shadow_pass()`, shared by the renderer and the self tests; `Renderer::draw_shadows()` runs
  before `begin_scene()` with the same draw list. Shadow bounds come with the frame data (`make_frame_data(...,
  ShadowBounds)`, matrix from `sun_shadow_matrix()`) instead of a `set_shadow_bounds()` call. Slope-scaled bias
  (−1 constant, −2 slope) plus a 0.75–1.5 texel normal offset; 4×4 bilinear PCF taps. Taw's bounds cover the
  floor (radius 9 m, 8.8 mm texels): the cube and spheres cast soft shadows that meet the spheres at the contact
  point, no acne seen. Self tests: depths of a box drawn into the map (exact to 6e-8, clear elsewhere) and, through
  the lit path, visibility 0 in the umbra, 0.46 on the edge and 1.000 in the open (on a receiver at 45° to the
  sun). GPU (780M, Debug, uncapped): shadow 0.12 ms, scene 0.339 → 0.385 ms. Release: 0 heap allocations in the
  frame loop. Validation, including sync validation, clean.

**Step 5 is done when** the test scene shows correct reflections, soft shadows and smooth highlights, and startup
IBL generation is timed.

### Step 6: Procedural meshes and materials · ✅ done (2026-12-11)
Goal: the game's two looks: bevelled wooden pieces with procedural grain and varnish, and a seeded glass marble that
reflects the environment and refracts the scene behind it.
Split into sub-steps, **one PR each**, each building, running validation-clean and showing a visible result.

**Design decisions for Step 6** (recorded in HANDBOOK when implemented):
- **Bevels as sphere-swept convex prisms:** one generator, `procgen::rounded_prism(profile, depth, radius,
  segments)`, takes a convex 2D profile and sweeps it into a prism whose edges are quarter cylinders and whose
  corners are sphere patches (a Minkowski sum of the shrunken prism with a sphere). `bevelled_box()` (rectangle
  profile) and `ramp()` (right-triangle profile: a wedge) wrap it. Smooth normals across bevels, flat on faces, so
  edges catch the light. The bevel matches Jolt's *convex radius* (rounded box / convex hull shapes, Step 8), so
  render and collision shapes agree exactly. Bevel ~1 cm, 3 segments per quarter circle.
- **Game materials through custom fragment shaders:** Kiln stays game-agnostic. `create_lit_pipelines()` takes the
  fragment shader name (and a blend/depth mode), so the game builds pipelines from its own shaders with the same
  vertex shader, pipeline layout and lighting inputs. `MeshDraw` gains a material index (into a small table of
  pipelines held by the renderer, 0 = the default `lit.frag`) and a `vec4 params` for material-specific values
  (push constants 96 → 112 of 128 bytes). `record_mesh_draws()` rebinds the pipeline only when it changes.
- **Shared lighting include:** the body of `lit.frag` moves into `lighting.glsl` (`shade_surface(material, position,
  normal)`: sun with shadow + IBL), so custom shaders compute their surface and call it; `lit.frag` becomes a thin
  wrapper and the self tests keep covering the production code. `kiln_add_shaders()` gets an include path so game
  shaders (`game/shaders/`) can include Kiln's.
- **Wood** (`game/shaders/wood.frag`): growth rings from the distance to a per-plank grain axis in object space,
  distorted by 3D value noise, plus fine fibres and pores; early/late wood colors from the species base color.
  Per-vertex data, so it also works for the merged level mesh of Step 7 (one draw, many planks): the vertex color's
  rgb is the species color, alpha packs the grain axis (2 bits) and a plank seed (6 bits) that offsets and tilts the
  rings. Species: maple (track) and walnut (rails, blocks). **Varnish** as a clear-coat lobe: a second GGX lobe
  (roughness ~0.08, F0 0.04) on top, whose Fresnel attenuates the base layer (Filament's clear-coat model), added to
  `brdf.glsl` with a CPU mirror in the self tests.
- **Scene color copy for refraction:** after the opaque draws and the sky, `Renderer::capture_scene_color()` ends the
  rendering pass, copies the HDR target into a `scene_color` image (same size, recreated with the swapchain; one
  copy per frame), and resumes rendering with load ops for the transparent draws. Transparent draws test depth
  without writing it, with the depth target in a read-only layout, so the glass shader can also sample scene depth.
  The copy and the glass draws are timed as a new GPU pass `transparent`.
- **Glass marble** (`game/shaders/glass.frag`, drawn on the icosphere mesh): the shader intersects the view ray with
  the analytic sphere (centre and radius from the model matrix), so the silhouette refraction is exact.
  Schlick Fresnel splits reflection (prefiltered environment, roughness 0, plus the sun's GGX highlight) from
  refraction (IOR 1.5): the ray refracts in, marches a fixed number of steps (48, F-024) through the interior in object
  space (so the swirl rolls with the ball), accumulates swirl ribbons and Beer–Lambert absorption, refracts out
  (total internal reflection falls back to the internal reflection direction), and the exit ray samples the scene
  color copy at its projected screen position. Samples off screen or whose scene depth lies in front of the marble
  fall back to the environment cube.
- **Swirl:** 2–4 thin ribbons, each a twisted sheet through the axis (angle ≈ θ₀ + twist · y, thickness falling off
  towards the surface), opaque-ish colored glass with soft edges, plus a faint core. **Seeded look:** a
  `MarbleLook` struct (game code, built from a 32-bit seed with a small hash): ribbon count, colors from curated
  palettes, twist, thickness, glass tint and absorption. Passed in the draw's `params` (seed bits; the shader rebuilds
  the look with the same hash, mirrored on the CPU).
- **Glass shadow:** a glass sphere casts a lighter, tinted shadow, computed analytically instead of through the depth
  shadow map: `FrameData` gains up to 4 *sphere occluders* (centre, radius, transmittance tint); `shade_surface()`
  multiplies the sun by a soft transmittance where the sun ray passes through one, with a slight brightening at the
  centre (a cheap caustic). The marble is left out of the shadow map (`MeshDraw` gets a `casts_shadow` flag).

#### 6.1 Bevelled box and ramp · ✅ done (2026-12-10)
- `procgen::rounded_prism()` (`kiln/procgen/rounded_prism.hpp`), `bevelled_box()`, `ramp()`; UVs in metres
  (for later use), white vertex color.
- Taw's test scene: the floor becomes bevelled planks, plus a bevelled block and a ramp.
- **Done when:** the bevels catch the sun as thin highlights; self tests: for both generators: closed volume,
  counter-clockwise winding, unit-length outward normals, every vertex within `radius` of the unrounded shape and
  the bounding box equal to the requested extents, normals continuous across bevel seams. Validation clean.
- **Result** (HANDBOOK A-041): one generator builds rings around the shrunken profile from the -Z cap to the +Z cap
  (every vertex = core point + radius × normal), with fans for the caps; shared vertices, so the surface has no hard
  edges. UVs: u around the outline, v along the surface between the caps (the caps reuse their rings' UVs), since a
  smooth shared-vertex mesh can't also have per-face UVs. The ramp keeps a vertical lip at its low end
  (`RampDesc::low_height`): rounding an acute edge pulls it back from the sharp tip (~6.7 r for a 15° slope), the lip
  lets it meet a floor flush. Taw's floor is 24 bevelled planks (1.5 cm bevels: 110 vertices each), plus a bevelled
  block and a ramp; the plank seams and block edges show as thin lines of light. Self tests (bevelled box, a box with
  no flat sides, a hexagonal prism, the ramp): every vertex inside the sharp shape and at `radius` from its core, each
  face touched, unit normals, counter-clockwise winding, closed (every welded edge shared by two triangles in opposite
  directions), equal positions share their normal, triangle normals within two bevel steps. Validation clean.

#### 6.2 Material pipelines and wood · ✅ done (2026-12-11)
- Kiln: `lighting.glsl`, clear coat in `brdf.glsl`, `MeshDraw::material` / `params`, material table in the
  renderer (`Renderer::add_material(fragment_shader, MaterialDesc)` → index), shader include path for game shaders.
- Taw: `wood.frag`, species colors and plank packing helper (`game/src/wood.hpp`); the test scene's planks, block and
  ramp use it (maple floor, walnut block).
- **Done when:** grain reads as wood (rings on end faces, long streaks on the sides, no two planks alike), varnish
  shows a sharp reflection on top of the grain; self tests: a custom material pipeline built from a test shader
  draws through the production path, the clear-coat BRDF matches the CPU reference, `lit.frag` still matches
  `lit_reference()`. Scene pass time logged (before/after).
- **Result** (HANDBOOK A-042, G-006, F-023): a material is a fragment shader on the shared vertex shader, pipeline
  layout and lighting inputs; `Renderer::add_material()` builds its pipeline pair (normal and mirrored winding) up
  front and returns its index, and `MeshDraw::material` / `MeshRenderer::material` pick it (0 = `lit.frag`).
  `MeshDraw::params` (a `vec4` push constant) carries per-draw material data; `mesh.vert` also passes the object-space
  position. `lighting.glsl` holds the shared sun + shadow + IBL lighting (`shade_surface()`), with an optional clear
  coat (Filament's model) in `brdf.glsl`; `lit_coated.frag` is a Kiln material reading the coat from `params`.
  `kiln_add_shaders(... INCLUDE_DIRS ${KILN_SHADER_INCLUDE_DIR})` lets game shaders include Kiln's.
  Taw's `wood.frag` grows rings around a per-plank pith in object space, with fibres and pores, a per-plank seed
  (vertex color alpha) combined with a per-draw seed, and varnish as a clear coat; feature sizes are scaled to the
  game's oversized pieces (F-023). The floor is 20 rows of maple planks 0.6 m × 3.25 m with staggered joints (three
  plank meshes), plus a walnut block and a maple ramp. Self tests: a custom material (`lit_coated.frag`) draws through
  the production path and matches the CPU clear-coat reference, `lit.frag` still matches `lit_reference()`.
  Scene pass ~0.45 → ~1.0 ms (Debug, 1280×720, uncapped; GPU clock not pinned, so rough), the grain pattern being
  most of the increase (HANDBOOK G-006). Validation clean, zero steady-state heap allocations.


#### 6.3 Scene color copy and glass marble · ✅ done (2026-12-11)
**Frame order** (the game's `render()`): shadows → `begin_scene` → sky → `draw_meshes(draws)` (opaque materials
only) → `capture_scene_color()` → `draw_meshes(draws)` again (now only transparent materials) → `end_scene` →
tonemap. Calling `draw_meshes()` twice with the same list keeps the game side simple; each call skips the draws of the
other pass (a material-index check, ~100 draws).

**Kiln**
- `MaterialDesc::pass` (`MaterialPass::Opaque` default, `MaterialPass::Transparent`): transparent pipelines test
  depth without writing it and don't blend (the glass shader composes the background itself from the copy).
- Lit descriptor set (push descriptors, set 0) grows two bindings: 4 `scene_color` (sampler2D), 5 `scene_depth`
  (sampler2D). The opaque pass pushes bindings 0-3 only (unused bindings may stay unwritten); the transparent pass
  pushes all six. Declared in a new `kiln/shaders/scene_inputs.glsl` with helpers: world → screen UV, reverse-Z
  depth → view distance.
- `Renderer::capture_scene_color(frame)`: ends rendering (depth now stored, not discarded), copies the HDR target into
  `scene_color_` (`vkCmdCopyImage`, same size and format, recreated with the swapchain), moves depth to a read-only
  layout (depth test + sampling at once) and resumes rendering with load ops. Depth gains `SAMPLED` usage.
  Without a capture (no transparent draws), the frame is unchanged.
- GPU pass `transparent` (copy + transparent draws): one more timestamp, `GpuTimes::transparent`, shown in the
  frame stats line.
- Self test (Kiln): a transparent test material that outputs `scene_color` at its own pixel reproduces the opaque
  image exactly, and its sampled depth equals the depth written by the opaque pass.
- `kiln/render/test_support.hpp`: the offscreen render + readback helpers that `self_test.cpp` already has, made
  public, so Taw can test its own shaders through the production pipelines (Kiln still never includes game code).

**Taw**
- `game/shaders/glass.frag`: analytic sphere from the model matrix (centre, uniform scale); Schlick Fresnel
  (F0 from the IOR) splits reflection (environment at roughness 0 + the sun's GGX highlight) from refraction:
  refract in, march 48 steps through the interior in object space (so the swirl rolls with the ball), accumulate
  swirl ribbons and Beer-Lambert absorption, refract out (total internal reflection → reflect inside, one bounce,
  then environment). The exit ray's background: estimate its distance from the scene depth under the exit point,
  project, refine once, sample `scene_color`; off screen, or depth in front of the marble → environment cube.
  `params`: x = seed, y = IOR (1.5 in game), z = look strength (0 disables swirl and absorption, for tests).
- `game/src/marble_look.hpp`: `MarbleLook` from a 32-bit seed (ribbon count 2-4, colors from curated palettes,
  twist, thickness, tint, absorption), the same hash and decoding as `glass.frag` (CPU mirror for tests and logs).
- The spinning cube becomes the marble: icosphere (5 subdivisions), radius 0.5 m, resting on the floor; it rolls
  with its movement (rotation from displacement / radius) instead of spinning, so the swirl turns with the ball.
  `--marble-seed N` (default 1) and `N` steps to the next seed (logged). It still casts an opaque shadow-map
  shadow until 6.4.
- `game/src/self_test.cpp`, run by `--self-test` after Kiln's tests: over a known scene copy (gradient + checker),
  a glass sphere with IOR 1 and look strength 0 passes the scene through unchanged; with IOR 1.5 the centre pixel
  shows the point straight behind; with a black copy, uniform white environment and no sun, the centre is ≈ 0.04
  (Fresnel at normal incidence); `MarbleLook` decoding is deterministic per seed and seeds differ.

**Done when:** the wood is visible, distorted and flipped, through the glass, the swirl reads clearly and rotates
with the ball, changing the seed changes the marble; the self tests above pass; GPU cost of the copy and the glass
draw logged (`transparent` pass); validation clean (incl. sync validation for the copy), zero steady-state heap
allocations; resize and minimize/restore exercised (the copy target is recreated).
- **Result** (HANDBOOK A-043, G-007, F-024, F-025): the frame order, capture and transparent pass as planned;
  `record_scene_color_capture()` and `test_support.hpp` shared by renderer and tests. `glass.frag` uses exact
  dielectric Fresnel (Schlick left a rim at IOR 1) and 48 march steps (24 speckled). Vanes are narrow (seeded reach
  0.35-0.65 of the radius, ending short of the poles) with crisp edges: full planes read as painted plastic, soft
  edges as a blur face-on. Reflections and refractions both trace the scene copy (accepted where the ray's depth
  matches the scene's), so the rim mirrors the wood instead of a grey environment ring (F-025). Self tests
  pass (Kiln: copy reproduces the opaque image, depth readable, transparent depth state; Taw: GPU decodes the CPU's
  MarbleLook, IOR 1 invisible with zero error, IOR 1.5 centre matches the point behind, F0 = 0.040, image flipped).
  `transparent` pass 0.225 ms (copy 0.135, glass ~0.09; Debug, 720p, clock not pinned). Validation clean, zero
  steady-state heap allocations.


#### 6.4 Glass shadow · ✅ done (2026-12-11)
- **Goal:** a glass marble casts a glass shadow, not an opaque one: a tinted shadow with a dark rim and a bright
  focused spot (a ball is a lens), where the shadow map would give a solid disc.
- **Approach:** transparent spheres don't go in the shadow map. They're passed to the shaders as analytic **sun
  occluders**, and `sun_visibility()` becomes a colour: the shadow map's opaque visibility × the occluders'
  transmitted light. For a receiver point, follow the ray towards the sun; it meets the sphere at impact parameter
  b = ρ/R (ρ: distance from the sphere's sun axis):
  - **direct:** light passes only outside the sphere's disc (ρ > R);
  - **refracted** (*superseded after review by exact tracing, see Result; kept as the original plan*: paraxial ball
    lens, focal length f = nR / (2(n − 1)) from the centre): at distance d behind the
    centre, the light that entered at impact b lands at ρ = b·R·m, with m = |1 − d/f|, spread over m² the area. So
    a receiver point gets T(ρ/(R·m)) / m², where T(b) = (1 − F)² × tint^(chord/diameter) (exact Fresnel at the
    entry angle, as glass.frag uses). The sun disc's angular size blurs the focus: m is floored by the sun's
    angular radius (√(m² + (α·d/R)²)), so the brightest spot stays finite.
  - the result: a dark ring at the shadow's rim (light there bends towards the centre), a tinted shadow, and a
    bright caustic in the middle when the floor sits near the focal distance. With IOR 1 it reduces to
    tint^(chord/diameter) inside the disc, which the self test checks.
  - The swirl's ribbons don't colour the shadow (Kiln knows nothing of them); Taw can darken the tint by their
    average coverage. Glass doesn't shadow itself (its own shader doesn't use `sun_visibility()`).
- **Kiln:**
  - `camera.hpp`: `struct SunOccluder { glm::vec3 centre; float radius; glm::vec3 transmittance; float ior; }`
    (transmittance: light left after one diameter) and `kMaxSunOccluders = 4`; `FrameData` gains the occluder array
    (two vec4 each) and their count in `shadow.y`; `make_frame_data(..., std::span<const SunOccluder> occluders = {})`
    copies them (more than 4: asserts in Debug, the rest are ignored); `frame_data.glsl` mirrors it.
  - `MeshDraw::casts_shadow` (default true): `record_shadow_draws()` skips draws without it.
  - `lighting.glsl`: `vec3 sun_occlusion(position, l)` loops over the occluders (a few ALU per pixel, no textures)
    and `shade_surface()` multiplies the sun by it. `lit_reference()` (the CPU mirror) follows.
  - Self test: a lit floor under one occluder sphere and no shadow casters. IOR 1: the pixel under the sphere's
    centre equals the unoccluded value × tint, pixels outside the disc equal the unoccluded value. IOR 1.5 at a
    known distance: the centre's gain equals 1/m² (within a few %), and a ring just inside the disc's edge is darker
    than the centre. *(Superseded with the paraxial model: the final tests are listed in the Result.)*
- **Taw:** the marble draw sets `casts_shadow = false` and passes a `SunOccluder` each frame (interpolated centre,
  0.5 m radius, the look's tint, `kGlassIor`); a `kShadowBounds` check that the marble stays inside the bounds isn't
  needed for occluders (they're analytic).
- **Measure:** GPU scene pass before and after (Debug, uncapped; rough, as the clock isn't pinned).
- **Done when:** the marble's shadow is lighter, tinted with the glass colour, with a dark rim and a brighter
  centre, and moves with the marble; the self tests in the Result pass (traced 48-ring model: IOR 1 tint, clear soft
  glass unchanged, IOR 1.5 core and dimmer ring, pattern carried across); validation clean; `tools/verify.sh` passes;
  HANDBOOK entry (A-044: sun occluders and the traced refraction model, superseding the paraxial lens).
- **Revision (user review, 2026-12-11): ribbons in the shadow.** The analytic shadow looked disconnected from the
  marble's swirl (a plain bright spot). Approved addition, a **sun transmittance map**:
  - `ShadowMap` also owns an RGBA8 map (default half the shadow map's size) over the same sun view, cleared to white
    each frame; materials may name a `sun_transmittance_shader` (`MaterialDesc`), drawn after the depth pass from
    the sun (`sun_mesh.vert`, multiplicative blend) for draws that don't cast a shadow-map shadow. It holds what
    the occluder's contents let through along the sun ray, beyond its tint.
  - `sun_occlusion()` reads it where each traced ring of light entered the sphere, so the swirl's colours travel
    with the light into the caustic.
    Lit set binding 4 = the map (opaque pass pushes 5 bindings); scene color and depth move to 5 and 6.
  - `GraphicsPipelineDesc::blend` (none / premultiplied alpha / multiply) replaces `alpha_blend`.
  - Taw: `glass_shadow.frag` marches the straight sun ray through the ball (48 steps, the interior code shared with
    glass.frag), ribbons tinting the light by their colour. `SunOccluder::softness` (0 for the marble: as sharp as the
    other shadows) can blur the edges.
  - Self test: a pattern material (half the disc tinted) casts its pattern scaled and flipped where predicted; the
    CPU mirror matches away from the pattern's edge.
- **Result** (HANDBOOK A-044): after three review rounds, the refracted light is traced exactly instead of
  paraxially: 48 rings of sunlight followed through the sphere to the receiver, each blurred by the sun disc, carrying
  the transmittance map's colour from where it entered. Spherical aberration then gives what photos of real marbles
  show: a dark shadow, outlined as sharply as the other shadows, around a small bright caustic core with a soft halo,
  flecked with the ribbons' colours (at their true density). The paraxial lens, `max_focus` and the disc averaging
  are gone. Self tests pass (GPU matches the CPU mirror; IOR 1: the tint at the centre within 1%, full sun outside;
  IOR 1.5: core 3.5× the sun, ring dimmer, no shadow outside the disc; a tinted half carried to the far side, its
  tint continuous across the axis; clear IOR-1 glass with soft edges passes all the sun, at the rim and beside it).
  Debug, uncapped: shadow pass 0.165 → 0.193 ms, scene pass ~1.02 → ~1.10 ms (the tracing near the marble).

**Step 6 is done when** a marble sits on a wooden plank, the wood is visible distorted through the glass, the swirl
reads clearly, and changing the seed changes the marble.

### Step 7: Levels from data files · ✅ done (2026-12-11)
Goal: levels are **data**: a hand-editable file per level (e.g. `levels/level1.toml`) that the game loads at
start-up; changing a platform's height is a file edit, no rebuild. The level is built from pieces (platforms, ramps,
blocks) with open edges, so the marble can roll off and fall: falling is part of the challenge (fall → "die" →
respawn, Steps 8-9). Start with a small first level and grow it progressively.
Split into two sub-steps, **one PR each**.

**Design decisions for Step 7** (recorded in HANDBOOK when implemented):
- **File format: TOML, parsed with toml++** (header-only, MIT, pinned tag, `SYSTEM`, only included by the level
  loader `.cpp`). TOML has comments and is easy to edit by hand; JSON has no comments, and a custom format would be
  a parser to maintain. New dependency → HANDBOOK entry.
- **Pieces, not a tile grid:** a platform, ramp or block is placed and sized directly, which is what editing a level
  means ("raise this platform 0.5 m"). A grid can come back later as a generator *producing* pieces (seeded levels).
  First file shape (metres, Y up, -Z forward; sizes are full extents):
  ```toml
  name = "First steps"
  kill_height = -5.0                  # below this the marble has fallen off: respawn

  [start]
  position = [0.0, 0.0, 0.0]          # on the surface; the marble's centre is placed one radius above

  [[platform]]                        # maple planks, top face at position.y
  position = [0.0, 0.0, -2.0]
  size = [3.0, 0.3, 6.0]

  [[ramp]]                            # maple, rises towards `direction` from the platform it joins
  position = [0.0, 0.0, -5.0]         # centre of its low edge, on the surface
  width = 3.0
  length = 4.0
  rise = 1.0
  direction = "forward"               # forward | back | left | right

  [[platform]]                        # the upper platform, at the ramp's top (z -9 .. -15)
  position = [0.0, 1.0, -12.0]
  size = [3.0, 0.3, 6.0]

  [[block]]                           # walnut box: an obstacle
  position = [0.8, 1.0, -11.5]        # centre of its bottom face
  size = [0.8, 0.8, 0.8]

  [goal]
  position = [0.0, 1.0, -14.0]
  ```
  Unknown keys and out-of-range values are load errors with the file, line and key (`std::expected`), so typos don't
  silently do nothing.
- **Kiln vs game:** the loader and level types live in the game (`game/src/level.{hpp,cpp}`, `namespace taw`).
  Kiln gains only a generic merge helper, `procgen::append(MeshData& dst, const MeshData& src, const glm::mat4&)`
  (positions by the matrix, normals by its inverse transpose, indices offset), in `kiln/procgen/mesh_merge.hpp`.
- **One merged mesh, one draw:** every piece is generated with the existing bevelled generators (`bevelled_box`,
  `ramp`), painted with `paint_wood()` (species, grain axis and plank seed per vertex, so merged planks still differ)
  and appended to one `MeshData` in level space; wood.frag's grain is in object space, which is level space after
  merging. Platforms are laid as maple planks (grooves between them, like the current floor); blocks are walnut.
  The goal is marked by a distinct inset pad on the surface (look refined later).
- **No rails yet:** edges are open, so the marble can fall. Rails can come later as an explicit piece type.
- **Collision shapes from the same data:** `build_level()` returns the merged mesh plus one collision shape per piece
  (a box or ramp with its exact transform, extents and convex radius = bevel radius, A-041). A platform's planks are
  several render pieces but one collision box. Step 8 turns the shapes into Jolt bodies. No Jolt in Step 7.
- **Loading:** levels are copied next to the executable at build time (like shaders); `--level <path>` picks a file
  (default: level 1). A level that fails to load is a start-up error with the parser's message. Hot reload is Later.
- **Test scene behind a flag:** the lighting test scene (sphere rows, planks, block, ramp) stays for tests and
  debugging behind `--test-scene`; the default start loads the level.
- **Shadow bounds from the level's bounds.** If the larger area looks too soft in the 2048² map, raise the
  resolution or fit the bounds to the view (measured, noted in HANDBOOK).

#### 7.1 Level file, loader, merged mesh and collision data · ✅ done (2026-12-11)
- **Files:** `cmake/KilnDependencies.cmake` (toml++), `kiln/include/kiln/procgen/mesh_merge.hpp` +
  `kiln/src/procgen/mesh_merge.cpp`, `game/levels/level1.toml`, `game/src/level.{hpp,cpp}` (types, TOML loader,
  `build_level()`), `game/src/taw_game.{hpp,cpp}` and `game/src/main.cpp` (`--level`, `--test-scene`, one draw,
  shadow bounds, spawn at the start), `game/CMakeLists.txt` (copy levels), self tests in
  `kiln/src/render/self_test.cpp` (merge) and `game/src/self_test.cpp` (loader errors, level build).
- **First level:** a start platform, a ramp up to a higher platform, a walnut block on it, the goal at its end.
- **Done when:** `level1.toml` loads at start-up and renders as **one MeshDraw**, lit and shadowed, validation-clean;
  editing a platform's height in the file and restarting moves it; a broken file fails with a clear message; self
  tests cover `append()`, loader errors and that each collision shape's bounds match its render pieces;
  `--test-scene` still shows the lighting scene; `tools/verify.sh` passes; screenshots of the level.
- **Result:** as planned (HANDBOOK G-008, A-045, A-046), with two refinements: ramps are laid from planks up the
  slope like platforms (one collision ramp), and the default level is loaded from `<build>/levels/` (copied at build
  time; `--level game/levels/level1.toml` loads the source file directly). Level 1: 5188 vertices, 9456 triangles,
  one draw. The shadow map needed no change at this size.

#### 7.2 Keyboard fly camera · ✅ done (2026-12-11)
- `F` toggles a free camera (debug aid; the follow camera stays the default). Keyboard only, per the controls
  decision: `W`/`S` forward/back, `A`/`D` strafe, `Q`/`E` down/up, arrow keys turn (yaw/pitch), `Shift` faster.
  The marble keeps its placeholder controls only while the fly camera is off. Generic parts (a yaw/pitch fly-camera
  state with `update(input, dt)`) go in Kiln next to `camera.hpp`; key bindings stay in the game's action map.
- **Done when:** the whole level can be inspected from any angle at 240 Hz ticks with interpolated rendering (no
  stutter), toggling back restores the follow camera, and `tools/verify.sh` passes.
- **Result:** `kiln::FlyCamera` (`kiln/render/fly_camera.hpp`, HANDBOOK A-047) with self tests for movement, turning,
  the pitch clamp and tick interpolation. Checked visually from a side view of level 1. No key injection tool is
  available to agents here, so the `F` toggle, flying and toggling back to the follow camera were tested by hand by
  the user (2026-12-11): they work.

### Step 8: Physics integration · ✅ done (2026-12-11)
Goal: the marble is a Jolt rigid body on the level's collision shapes: it drops, rolls, climbs and descends the ramp,
comes to rest, and falls off open edges into a respawn. Split into two sub-steps, **one PR each** (like Step 7).

**Design decisions for Step 8** (recorded in HANDBOOK when implemented):
- **Jolt stays behind a thin Kiln wrapper** (`kiln::physics`, `kiln/include/kiln/physics/`): public headers use GLM
  types and small handles only; Jolt headers are included by `kiln/src/physics/*.cpp` alone (pimpl), so the game and
  most of Kiln don't pay Jolt's compile cost. Game-agnostic: no marble or level knowledge in Kiln.
- **Global setup as one RAII owner:** `physics::Runtime` registers Jolt's allocator hooks, factory and types on
  construction and unregisters them on destruction; declared in `main.cpp` before anything that creates a `World`
  (dependency order, AGENTS.md). Jolt's allocation hooks route through our `operator new`/`delete`, so the allocation
  tracker sees Jolt's heap use too.
- **No heap allocations per tick:** a preallocated `TempAllocatorImpl` (sized up front, e.g. 1 MiB) and fixed body /
  pair / contact limits from `WorldConfig`. A self test counts allocations across many steps (expected: 0).
- **Job system: single-threaded to start** (`JobSystemSingleThreaded`). With one dynamic body, a thread pool's
  wake-up and sync cost would exceed the work; it also keeps the laptop quiet. The step time is measured (expected
  well under 0.1 ms per tick); `JobSystemThreadPool` sized to the CPU is a one-line switch if the body count grows,
  justified by a measurement.
- **Stepping inside the 240 Hz tick:** one `PhysicsSystem::Update(dt, 1 collision step)` per tick, after input is
  applied and before transforms are synced, so input reaches the simulation in the same tick.
- **Two object layers, two broadphase layers:** `Static` and `Moving`; static never collides with static.
- **The whole level is one static body** (static = never moves itself; the marble rolls on, climbs and descends every
  piece of it): a `StaticCompoundShape` with one sub-shape per collision shape: a
  `BoxShape` (half extents, convex radius = bevel radius) or a `ConvexHullShape` from the ramp's eight sharp corners
  (`procgen::ramp_corners()`; the low end has a lip)
  with the same convex radius. Jolt rounds both as the Minkowski sum of the shrunk shape and a sphere, exactly what
  `rounded_prism()` renders (A-041). One body lets the marble's **enhanced internal edge removal** work across all
  pieces, so it doesn't catch on seams where a platform meets a ramp (ghost contacts).
- **The marble:** a dynamic `SphereShape`, motion quality `LinearCast` (CCD: a fast marble can't tunnel through a
  thin platform), enhanced internal edge removal on, never sleeping while the player can push it (or woken on input).
- **Glass on wood, physically based starting values** (tuned by eye in 8.2, final numbers in HANDBOOK): glass density
  2500 kg/m³ (mass follows from the radius), restitution 0.3 (a small bounce when dropped, none when rolling),
  friction 0.5 (rolls without slipping on the ramp), linear damping 0 (air drag is negligible). Rolling resistance:
  Jolt has none built in; start with a small angular damping and measure the roll-out distance. If that reads wrong
  (damping also slows a free spin in the air), replace it with a contact-based rolling resistance torque
  (μ_r · N · r against the angular velocity while touching), which is the physical model.
- **Gravity 9.81 m/s².** The marble is 0.5 m in radius, so it rolls like a large ball, slower than a tabletop marble
  would look. If it feels sluggish in 8.2, scale gravity (a tuning constant, logged in HANDBOOK) rather than shrink the
  world, which would move every level and camera number.
- **Physics → render sync:** after each step the game copies the marble body's position and rotation into its
  `Scene` transform; `Scene` already keeps the previous tick for interpolated rendering, and its rotation blend
  makes the swirl turn smoothly. Respawn sets the body's transform, zeroes its velocities and `teleport()`s the
  entity, so it doesn't interpolate across the level.
- **Placeholder push until Step 9:** arrow keys apply a torque about the world's horizontal axes,
  enough to drive the marble onto the ramp and off an edge. Step 9 replaces it with camera-relative torque, assist
  force and braking.

#### 8.1 Kiln physics wrapper and physics self tests · ✅ done (2026-12-11)
- **Files:** `kiln/include/kiln/physics/physics.hpp` (`Runtime`, `WorldConfig`, `World`, `BodyId`, shape and body
  descriptions, `BodyMaterial{friction, restitution}`), `kiln/src/physics/physics.cpp` (Jolt layers, filters, world,
  body creation, step, body state get/set, forces/torques, `cast_ray()` for tests and later gameplay),
  `kiln/CMakeLists.txt` (new sources), `kiln/src/render/self_test.cpp` or a new `kiln/src/physics/self_test.cpp`
  hooked into `--self-test` (CPU tests).
- **API sketch:** `World::create(const WorldConfig&) -> std::expected<World, std::string>`;
  `add_static_compound(span<const StaticShape>, BodyMaterial)`; `add_dynamic_sphere(SphereBodyDesc)`;
  `step(float dt)`; `position()`, `rotation()`, `linear_velocity()`, `angular_velocity()`; `set_transform()` (zeroes
  velocities); `add_torque()`, `add_force()`; `cast_ray()`. Move-only; destroying the `World` removes its bodies.
- **Self tests (CPU, deterministic):**
  - A sphere dropped on a rounded box comes to rest at `top + radius` (±1 mm) and its first bounce is low
    (restitution sanity).
  - A sphere released on a slope of angle θ rolls without slipping: its acceleration matches **5/7 · g · sin θ**
    (solid sphere) within 3 % over the first second.
  - The rounded collision shapes match `rounded_prism()`: rays cast at a box's and a ramp's edges and corners hit
    within 0.5 mm of the rendered surface.
  - A fast sphere fired at a thin platform doesn't tunnel through it (CCD).
  - **Zero heap allocations** across 1000 steps after warm-up (allocation tracker), and the mean step time is logged.
- **Done when:** the self tests pass in Debug (sanitizers) and Release, the step time is measured and logged in
  HANDBOOK, `tools/verify.sh` passes. No game changes yet.
- **Result:** as planned (HANDBOOK A-048; the API names became `add_static_body()` and `reset()`), with two
  findings. Jolt clamps convex radii above 5 cm and its ray/shape
  casts see rounded shapes sharp (F-027): larger radii are rejected, and the rounding is tested with contact queries
  (`collide_sphere()`, added for that) instead of rays. Jolt's broadphase allocates on every step while a body moves
  (F-028): Jolt's small blocks are recycled in its allocation hook, so stepping makes zero allocations. Step time:
  1.5 µs (Release), one sphere rolling on a box.

#### 8.2 Marble on the level: bodies, sync, respawn, tuning · ✅ done (2026-12-11)
- **Files:** `game/src/taw_game.{hpp,cpp}` (the level's static compound from `LevelGeometry::shapes`, the marble body,
  step and sync in `tick()`, kill height and `R` respawn, placeholder push), `game/src/main.cpp` (`physics::Runtime`),
  `game/src/self_test.cpp` (level 1's compound: a ray straight down at the start hits `start.y`; a marble spawned
  there settles on the platform), README (controls).
- `--test-scene` gets the same treatment from its pieces (floor, block, ramp; spheres as static spheres) so the
  marble can be rolled there too, or keeps no physics if that turns out not to be worth it (decided in the PR).
- **Done when:** the marble drops onto the start platform, rolls up and down the ramp convincingly, comes to rest,
  and rolling off an edge falls and respawns (and `R` resets at any time); no stutter at 240 Hz with interpolated
  rendering; zero steady-state heap allocations in the frame stats; physics step time measured in the game;
  `tools/verify.sh` passes. Manual checks by the user: rolling, the ramp, falling, respawn.
- **Result** (HANDBOOK G-009 to G-013): as planned. The marble constants and push live in `game/src/marble.{hpp,cpp}`,
  the level body in `level.cpp` (`add_level_body()`); `--test-scene` has physics too (its floor, block, ramp and
  spheres as one static body). Self tests on level 1: resting height, push acceleration, climbing the ramp onto the
  upper platform, rolling down with the speed lossless rolling predicts (within 2.4 %; a marble without rolling
  resistance, to measure only other losses). Falling and respawning checked by hand, in a run with a level whose start
  is off the platform (not a self test). Step time in the game: 5.8 µs on average. The user's playtest: all
  good except that the marble stopped far too late, so rolling resistance became a contact torque with a constant
  1.5 m/s² deceleration instead of angular damping (HANDBOOK G-010). Second playtest: better, but a stopped marble
  kept spinning about the vertical after glancing off the block, so it now has spinning resistance too (G-011, with a
  self test that reproduced the bug). Third playtest: relax the resistance, and a marble stopped on the ramp rolled
  back down far too slowly, so rolling resistance is now a small constant part plus a speed-proportional one (G-012);
  Jolt kept the marble awake after stopping, fixed in the wrapper (F-031). Fourth playtest: slopes still too slow, so
  rolling resistance is now near real, with a release brake on flat ground and a top speed for the push (G-013).
  The user's final playtest: fine.

### Step 9: Gameplay · ✅ done (2026-12-11)
Goal: level 1 is a short course you play start to finish: camera-relative controls that feel immediate, a smooth
follow camera, a goal that ends the run with a time, and edges narrow enough that falling off is a real risk.
Split into two sub-steps, **one PR each** (like Steps 7 and 8).

**Design decisions for Step 9** (recorded in HANDBOOK when implemented):
- **Camera yaw is fixed per level, not steered** (no mouse, G-003): the camera keeps one heading, from an optional
  `camera_yaw` in the level file (degrees, default 0 = looking along -Z). "Relative to the camera" then means the
  arrows always map to the same screen directions, which is what keeps keyboard steering predictable; a camera that
  swings round behind the marble's motion would rotate the controls under the player's fingers. Auto-yaw stays a
  "Later" option, if a level with turns needs it.
- **The push keeps 8.2's model** (rolling torque, fading to `kPushTopSpeed` along the push, release brake on flat
  ground, G-013: the user's tuned feel), with two additions:
  - **Reversing brakes harder:** the component of the push against the current motion gets `kReverseBoost` × the
    acceleration (e.g. 1.5 × 4 = 6 m/s², capped by grip so it doesn't skid; the cap is computed from μ and the
    slope, not guessed). Turning and stopping get quicker without making the top speed higher.
  - **Small assist force** at the centre, `kAssistAcceleration` (e.g. 0.5–1 m/s²), along the push: it gives a little
    steering in the air and while skidding, where a torque alone does nothing useful. Small enough that a jump is
    still committed (numbers offered for the user to pick, as in Step 8).
- **Follow camera in Kiln, generic:** `kiln::FollowCamera` (`kiln/render/follow_camera.hpp`) tracks a target point
  with a frame-rate-independent critically damped spring (separate horizontal and vertical smoothing times), a fixed
  yaw / pitch / distance, updated in `tick()` and interpolated in `render()` like `FlyCamera` (A-047). Vertical
  follow is slower than horizontal so bumps and the ramp don't bob the view, and it stops following below a floor
  height (the level's lowest surface) so a fall is seen from above, not chased down. No camera collision: levels are
  open.
- **The run as a small state machine in game/** (`game/src/run.{hpp,cpp}`): `Ready` (at the start, timer 0) →
  `Running` (on the first push, so time spent looking around doesn't count) → `Finished` (marble in the goal).
  Falling off respawns and counts a fall; the clock keeps running. `R` restarts the run (time and falls to 0).
  Pure data and functions, tested without a window or GPU.
- **Goal trigger:** the marble's centre inside the goal pad's square (x/z) and within a few cm of resting height
  above it; checked per tick after the physics step. No physics sensor body: one cheap test, no Jolt callbacks.
- **Display in the title bar for now** (HUD is "Later"): "Taw · First steps · 12.34 s · 2 falls", updated at most
  ~10 times a second, formatted into a fixed buffer (no heap allocation per update). Finishing also logs the result.
  `TawGame` gets the `Window&` it needs for this through its constructor.

#### 9.1 Controls and follow camera · ✅ done (2026-12-11)
- **Files:** `kiln/include/kiln/render/follow_camera.hpp` + `kiln/src/render/follow_camera.cpp` (new, with self tests:
  converges to the target, frame-rate independence across tick rates, floor clamp), `game/src/marble.{hpp,cpp}`
  (camera-relative direction, reverse boost, assist force), `game/src/taw_game.{hpp,cpp}` (follow camera replaces the
  placeholder; fly camera toggle starts from it), `game/src/level.{hpp,cpp}` (optional `camera_yaw`),
  `game/src/self_test.cpp` (push direction rotates with the yaw; reversing stops sooner than coasting; assist force
  acts in the air), README (controls).
- **Done when:** the arrows roll the marble in screen directions at any `camera_yaw`, reversing visibly stops it
  sooner, the camera follows smoothly with no stutter at 240 Hz ticks and any refresh rate, zero steady-state heap
  allocations, `tools/verify.sh` passes. Manual check by the user: feel of steering, reversing, the camera.
- **Result** (HANDBOOK G-014, A-050): as planned. Assist 0.75 m/s² (of the 4 m/s² push), reverse brake up to 2 m/s²
  (from 4 m/s to 0.5 m/s in 0.56 s instead of 0.81 s), camera stiffness 10/s horizontally and 4/s vertically (trailing
  1.2 m at 6 m/s). The user's playtest: feels good, no changes.

#### 9.2 Goal, timer, falls and a real course · ✅ done (2026-12-11)
- **Files:** `game/src/run.{hpp,cpp}` (new: run states, timer, falls), `game/src/taw_game.{hpp,cpp}` (goal check,
  title bar), `game/src/main.cpp` (pass the window), `game/levels/level1.toml` (redesigned course),
  `game/src/self_test.cpp` (run state transitions; goal detection; level 1 still loads and its start settles).
- **Level 1 redesign** with the pieces we have (platforms, ramps, blocks): start platform → ramp up → a narrowing
  bridge (3 m → ~1.2 m) → a sideways jog with a block to steer round → a ramp down → the goal. Roughly 30–40 s at
  a careful pace; edges you can roll off on every section after the first ramp. Iterated with the user's playtests.
- **Done when:** level 1 is playable start to finish, falling off is a real risk, the time and falls show in the
  title bar and are logged on finishing, `R` restarts the run, `tools/verify.sh` passes. Manual check by the user:
  a full run, a fall, a restart.
- **Result** (HANDBOOK G-015, F-032): as planned. Level 1 is 35 m: two 1.2 m bridges, a landing that jogs 4 m right
  round a block, a ramp down to the goal. The title bar's live timer costs one SDL-internal title copy per change
  (F-032), accepted until the HUD. The user's playtest: "a good start"; difficulty tuning and more levels come later
  (seeded level generation, multiple levels and a HUD are in "Later").

### Step 10: More levels and new pieces · 🚧 in progress
Goal: a small set of courses worth replaying for a time, with the pieces a wooden marble track wants: rails,
round pegs, checkpoints and banked surfaces. Split into sub-steps, **one PR each**, levels first so difficulty
is tuned by playtest before new code depends on it.

#### 10.1 Levels 2 and 3 with the existing pieces · ✅ done (2026-12-12, PR #44; playtested start to finish, G-017, G-018, G-036)
- **Files:** `game/levels/level1.toml` ("First steps" fleshed out as the introduction: ~48 m, bridges
  narrowing 1.6 m → 1.4 m → 1.2 m, a wide slalom, a small drop, a speed bump, a hole to roll round; easy
  throughout, no speed or timing asked), `game/levels/level2.toml` ("Switchbacks", ~57 m: a downhill gate slalom at speed, a platform
  with a hole, a 1.8 m gap with a narrow side-bridge alternative, small turning pads, speed bumps on a
  bridge, a 26° climb to a small goal pad), `game/levels/level3.toml` ("The Gauntlet", ~63 m: a steep drop
  into a downhill chicane with 1.05 m gaps, a 0.9 m beam, a gap with a short run-up, a guarded hole, a
  staircase with a missing step, a gated narrow bridge, a 27° climb),
  `game/CMakeLists.txt` (ship all three levels), `game/src/self_test.cpp` (every shipped level loads),
  README, PLAN, HANDBOOK (G-016).
- No progression yet: levels 2 and 3 are played with `--level`. A fall respawns at the start, as in level 1.
- **Done when:** both levels load in the self test, CI is green, and the user has playtested both start to
  finish. First playtest (2026-12-12, HANDBOOK G-017): the first versions were way too easy — with a strong
  push and a release brake, every static section could be crawled. The levels above are the rework:
  difficulty from commitment and speed (gaps, holes, downhill gates, small pads), not just narrower bridges.
  If they are still too easy, the answer is 10.2's moving pieces, not narrower static geometry.

#### 10.1b Camera framing from velocity · ✅ done (2026-12-12, PR #52; user request, A-052, G-024 to G-026)
Rolling back towards the fixed-heading camera showed little of the track behind the marble (playground
playtest). Keep the heading (arrows stay screen directions, G-014) and frame by velocity instead:
`kiln::FollowCamera` gains a backing-up framing (steeper pitch, longer offset, and a capped look-ahead added to
the focus spring's aim) blended in while the target moves towards the camera, driven by a smoothed velocity so
collisions don't jerk it; off by default. Rolling forward the camera is the plain follow (G-024, G-025). Taw turns
it on (`kCamera*` in `taw_game.cpp`).
- **Done when:** self tests cover the backing-up blend and look-ahead cap, no framing forward or sideways, a dead
  stop as smooth as the plain follow, a bounce that doesn't flip the view, and tick rates; `tools/verify.sh` passes; the user has playtested rolling back in the playground.
- Later, only if a course needs it: heading snaps (Q/E or level triggers) or a free orbit with a gamepad
  (GAME_DESIGN §12, question 3).

#### 10.2 Moving platforms and obstacles · 🚧 in progress (plan reviewed 2026-12-12, PR #48)
Static geometry alone is not interesting difficulty (G-017): the marble can crawl it. This step adds timing
pieces (GAME_DESIGN.md §6) and the cheap static pieces that make a wooden track read as one. Six PRs (10.2d was
split in two, G-029), each building, running and showing a result:

**Playground** · ✅ done (2026-12-12, PR #50; user request, G-021): `game/levels/playground.toml`, run with
`taw --playground`, every piece as a test station round a start hub (slope ladder 10–33°, bridge ladder
2.0–0.9 m, gates 1.8–1.05 m, bumps, a hole, jump lanes 1.0–1.8 m, stairs with a missing step, a 26° climb).
Each following PR adds its piece as a station, so feel is tuned by playtest there before level 4 uses it.
The rendering test scene (`--test-scene`) stays separate and grows with new materials (steel in 10.2d).

**10.2a Kinematic bodies in Kiln physics** (engine only) · ✅ done (2026-12-12, PR #49)
- `kiln::physics::World`: `add_kinematic_body(shapes, material, position, rotation)` (same `StaticShape` list
  as static bodies, in body-local space, on the moving layer with Jolt's `EMotionType::Kinematic`),
  `move_kinematic(body, position, rotation, dt)` (Jolt `BodyInterface::MoveKinematic`, so the body gets a real
  velocity for the step and friction carries what rests on it), and `point_velocity(body, point)` (Jolt's
  `GetPointVelocity`), which the marble needs to brake relative to a moving surface.
- Self tests: a kinematic slab carries a sphere moving with it, gives a free rolling sphere 2/7 of its
  velocity when it accelerates (rolling inertia, F-033), wakes a sphere asleep on it, lifts and lowers one
  in contact; a turntable keeps a free sphere orbiting at 2/7 of its spin; a sweeping arm knocks a sphere
  away; stepping with kinematic bodies makes no steady-state heap allocations.
- **Files:** `kiln/include/kiln/physics/physics.hpp`, `kiln/src/physics/physics.cpp`,
  `kiln/src/physics/self_test.cpp`, HANDBOOK (A- entry).

**10.2b Movers in levels: shuttle and lift** · ✅ done (2026-12-12, PR #51)
- `[[mover]]` in TOML: a maple platform (`position`, `size`) that travels from `position` to
  `position + travel` (a vec3, so one piece covers shuttles, lifts and diagonal movers) with `period`,
  `phase` and `dwell` (seconds paused at each end; motion between is smoothstep-eased so boarding and
  arrival are gentle). Position is a pure function of tick time (`run` time, reset on restart), so runs are
  reproducible and independent of frame rate.
- Each mover is its own scene entity (own mesh, interpolated like the marble) and kinematic body, moved in
  `tick()` before `physics().step()`. Not merged into the static mesh or body.
- Marble on a moving surface: `ground_normal()` also returns the touched body; rolling resistance, the release
  brake, the reverse brake and the push's top speed use the marble's velocity **relative to the surface
  point under it** (`point_velocity`). Without this, standing still on a shuttle fights friction and the
  marble slides off (GAME_DESIGN §6 mover rules: carried by friction, not glued; leaving keeps the velocity).
  An accelerating platform gives a free rolling marble only 2/7 of its velocity (F-033), so mover
  accelerations and the brake/grip on movers are tuned together; options are listed in F-033.
- Look: movers must not be mistaken for static track (GAME_DESIGN §8). First pass: a distinct wood tint
  (cherry/darker maple via vertex colour); a brass edge strip once the metal material exists (10.2d; added in 10.2e); refined in Step 11.
- `R` resets mover time with the run, so a restart sees the same phases; a fall does not (the clock keeps
  running, and phases are tuned so a respawn doesn't soft-lock the rhythm, GAME_DESIGN §6).
- Self tests: mover position at known tick times (ends, dwell, mid-travel), a level with a mover loads and
  builds, a marble resting on a shuttle stays on it for a full period, and leaves with its velocity.
- **Files:** `game/src/level.{hpp,cpp}` (parse, build mesh/shape per mover, motion function),
  `game/src/taw_game.{hpp,cpp}` (entities, bodies, tick update), `game/src/marble.{hpp,cpp}` (relative
  velocity), `game/src/wood.hpp` (mover tint), `game/src/self_test.cpp`, `game/levels/playground.toml` (new
  stations: shuttle over a short drop, then a long one, a lift up to a ledge), README, GAME_DESIGN, HANDBOOK.

**10.2c Spinner** · ✅ done (2026-12-12, PR #53; playtested, G-027)
- `[[spinner]]` in TOML: an arm (`position` = pivot on the surface, `length`, `width`, `height`) in the
  movers' cherry, not walnut, which reads as a static block (GAME_DESIGN §6, §8), rotating about Y at `speed`
  (degrees/s) in a `direction` (`"clockwise"` or `"counterclockwise"` seen from above; user request) from a start `angle` (degrees; instead of the planned `phase` in seconds,
  which is harder to picture for a rotation), with one or two arms (`arms = 1 | 2`). Same kinematic machinery,
  rotation instead of translation; a sweep at constant angular speed (no dwell: the gap between passes is the
  timing window).
- A pivot hub (a walnut block until 10.2d's cylinder mesh) so the axis is readable.
- Playground station: two arms sweeping a 6 × 6 m pad behind the hub, between an approach and a far pad.
- **Done when:** self tests cover parsing and rejection, the rotation (direction, start angle, reverse, long
  runs), the direction, geometry, and an arm sweeping a resting marble without lifting it; the playground runs it with no
  validation errors and no steady-state allocations; the user has playtested it.

**10.2d Steel peg and metal** · ✅ done (2026-12-13; merged 2026-12-12 as PR #54, look playtested
G-030 to G-034, steel bounce playtested G-035; split from rail and bank, G-029)
- **Peg** `[[peg]]` (`position`, `radius` default 0.15 m, `height` default 0.6 m): a round **steel** post for
  slaloms and deflection, the metal fitting among the wood (user decision 2026-12-12). `procgen::cylinder()` mesh
  (rounded rims, radial normals) and a collision cylinder: Jolt's `CylinderShape` as
  `StaticShape::Kind::Cylinder`. Pegs are one static body of their own with `kSteelMaterial` (friction 0.3,
  restitution 0.7 against wood's 0.3: the user asked for a livelier bounce off steel; tuned by playtest).
- **Metal material and shading** (A-053, G-029): Kiln's conductor model in `brdf.glsl` / `lighting.glsl`
  (anisotropic GGX and Smith, F82-tint Fresnel, the BRDF LUT's third channel for F82's split sum, a bent
  reflection vector for anisotropic IBL, `shade_conductor()`); `game/shaders/metal.frag` with steel and brass
  presets from measured complex IOR (`game/src/metal.hpp`), tool marks and chatter bands in object space.
  The tangent is derived in the shader (turned about the object's Y axis), not a vertex attribute, so each peg
  is its own draw.
- **Local reflections** (A-054, after the user's first look, G-030): conductors' reflections trace the frame's
  glass spheres (the marble) and a ground plane (the floor under the peg) instead of seeing only the sky; the
  peg's finish went through several playtests (G-030 to G-034) and is now polished (roughness 0.06, no brushing,
  tool marks polished off). The flat-colour floor proxy reads as a tan tint, not a reflection, so its reach is a
  stopgap (1 m) until screen-space reflections (10.2f) show the real floor.
- Test scene: a steel and a brass peg beside the marble. Playground: a peg station behind the spinner (a
  slalom, a staggered field, a big peg to knock off).
- **Done when:** self tests cover the cylinder mesh and collision agreement, the conductor model on CPU and GPU
  (normalized anisotropic D, energy, F82, furnace, GPU vs CPU reference), the presets against the measured
  indices and metal.frag, peg parsing and geometry, and the marble's rebound off steel and wood; screenshots of
  the pegs under the sun and in shade; `tools/verify.sh` passes; the user has playtested the bounce and look.

**10.2f Screen-space reflections for metal** · ✅ done (2026-12-13, as the interim step; merged as PR #60, environment-fallback self test PR #64, tuning PR #66 (A-066/A-067); playtested G-037 to G-039, re-looked and cost-measured 2026-12-13 (G-040, F-043); user decision 2026-12-12, G-034; done before 10.2e; remaining look gap carried by 10.2g)
- **Goal:** polished steel mirrors what is actually around it: the planks and grain of the floor and the blocks,
  not a flat-colour stand-in (which reads as a tan tint) or the dark ground of the sky (which reads as near black).
  The marble keeps its analytic sphere proxy (A-054), which is exact and also works off screen. Metal does not
  reflect other metal: pegs draw in the `Reflective` pass, after the capture they sample, so other pegs are not in
  the copy (A-062). Peg-to-peg reflections would need another pass; see Later.
- **Approach** (Kiln, generic):
  - A third `MaterialPass`, `Reflective`: depth test and write like `Opaque`, but drawn after the scene copy and
    before `Transparent`, with the scene inputs bound (`scene_color`, `scene_depth`). So the floor and every other
    opaque surface are in the copy when the metal is shaded, and the marble still depth-tests against the pegs. The
    capture copies the depth too, not just the color: reflective draws write the depth attachment while sampling
    the depth copy, where sampling the attachment itself would be a feedback loop (A-062).
  - `screen_reflection()` in a new `kiln/shaders/screen_reflection.glsl`: march the reflection ray in view space
    against `scene_depth` (linear steps growing with distance, then a binary refinement, a thickness test so rays
    don't pass behind thin objects), sample `scene_color` at the hit. Confidence fades out near the screen edges,
    for rays towards the camera, with distance, and with roughness (fully off above about 0.35, since the copy has
    no blur chain); where confidence is below 1 the current path fills in: the sphere proxy, then the environment.
    The ground proxy (A-054) goes away for metal once this works.
  - The marble's refraction samples the copy taken before the `Reflective` pass, so pegs seen through the marble
    would vanish: take a second copy after the `Reflective` pass when any reflective draw exists (one
    `vkCmdCopyImage` of the HDR target; measured, and skipped when there is no metal on screen).
  - `metal.frag` moves to the `Reflective` pass and calls `screen_reflection()` in `image_based_light_conductor()`'s
    place of the plain environment lookup.
- **Files:** `kiln/include/kiln/render/mesh_draw.hpp` (pass enum), `kiln/src/render/mesh_draw.cpp` (depth write,
  scene bindings), `kiln/render/scene_color.{hpp,cpp}` (color and depth copies), `kiln/render/renderer.{hpp,cpp}`
  (pass order, second capture), `kiln/shaders/screen_reflection.glsl` (new), `kiln/shaders/lighting.glsl`
  (conductor IBL takes the screen reflection), `kiln/shaders/screen_reflection_test.frag` (new),
  `kiln/shaders/screen_reflection_conductor_test.frag` (new: the production conductor path with the march),
  `kiln/src/render/self_test.cpp`, `game/shaders/metal.frag`, `game/src/metal.hpp`, `game/src/taw_game.cpp`,
  `game/src/self_test.cpp`, HANDBOOK A-062.
- **Cost and measurement:** the march runs only on metal pixels (pegs are a small part of the screen); target
  under 0.3 ms at 1080p on the 780M for a screen full of pegs, measured with GPU timestamps before/after, plus the
  second copy's cost.
- **Done when:** a self test renders a mirror facing a coloured box and reads the box's colour in the mirror
  (and the environment where the ray leaves the screen: `test_screen_reflection_environment`, the production
  conductor path against the CPU reference), with no validation errors; pegs in the playground mirror
  the planks around their base and the marble (not other pegs, A-062), without tan or black bands; screenshots from low and high
  cameras; GPU cost recorded; `tools/verify.sh` passes; the user has looked at it.
- **Result** (HANDBOOK G-040, F-043; closed 2026-12-13 as the interim step, by user decision): the self tests
  pass and `tools/verify.sh` passes. The final re-look (playground, fly camera low at the big peg and the
  regular camera with every peg in view): pegs mirror the planks around their base and the user accepts the
  look for now; the marble's reflection on the pegs still reads bad — the flat contents proxy has no swirl
  (G-039), which the 10.2g probe carries. Closed with that gap named rather than met: "without tan or black
  bands" holds for the floor reflection, not for the marble at low angles. **Cost** (Radeon 780M, Debug,
  uncapped, clocks not pinned): `transparent` 0.793–0.800 ms at 1280×720 with the big peg and the pegs behind
  it in view, against a 0.296 ms no-metal baseline at the same size (one capture + glass): the pass
  difference is ≈ 0.50 ms at 720p; at 1920×1142 (regular camera, every peg in view) `transparent`
  stabilised at 1.46–1.52 ms against a 0.62 ms no-metal baseline at that size, a ≈ 0.85 ms difference.
  These differences are upper bounds on the march + second capture — they also carry the pegs' own shading
  and any glass-coverage difference between the views — so they do not by themselves prove the 0.3 ms
  march + copy target (stated at 1080p screen-full) was missed; isolating that cost needs the same view
  measured with the march and second capture off. Whole-frame GPU stayed small (2.59 ms avg in the
  720p fly view, 3.97 ms at 1920×1142).

**10.2g Dynamic reflection probe for metal** · 🚧 in progress (slices 1-2 done, merged #75/#78; slice 3
implemented and playtested (G-043 to G-048; LOD-floor re-playtest done in G-044), re-playtest of the
A-076/A-077 downward-ray fixes, the G-046 glass-sky fix and the G-047 footprint sampling and the G-048 glass edge cross-fade, pending; GPU cost
measured with `--benchmark` (F-047: 256² every frame misses the 0.5 ms budget, 256² every 3rd frame meets it), the
face size/cadence choice pending the user's look; plan reviewed
2026-12-13; user decision after the
10.2f re-looks, G-037 to G-039; before 10.2e, see Order below)
- **Goal:** polished steel mirrors an actual image of its surroundings at every camera angle: planks and grain
  below, sky above, blocks, other pegs and the marble with its swirl, with the contrast that reads as shiny.
  Screen-space reflections (10.2f) cannot do this alone: at low camera angles most reflection rays from a peg's
  side leave the screen, so the peg is mostly fallback (environment, ground proxy, contents average), and every
  fallback tried read wrong in a different way — near-black (G-037), pale matte sky (G-038), flat tan (G-039).
  A dynamic cubemap probe rendered from near the action gives every reflection ray a real image; SSR stays as
  the local-detail layer on top where it hits.
- **Order:** before 10.2e (rail and banked platform). 10.2f's done-when ("pegs mirror the planks around their
  base and the marble, without tan or black bands; screenshots from low and high cameras") is only partly met
  by SSR plus proxies (10.2f closed 2026-12-13 as the interim step: planks mirror and the look is accepted
  for now, the marble's reflection does not read, G-040/F-043), and 10.2e's mover brass strip is another
  metal surface that would inherit the same look problem. What remains of that done-when — the marble with
  its swirl in reflections, and rays that leave the screen — is carried by this step; its done-when below
  states the combined look target directly.
  PR #66 (fallback tuning, G-037/G-038) merges after this plan as the interim look: it also carries the
  occluder receiver fade and march jitter, which stand either way, and its ground-proxy/contents fallbacks
  become the probe-disabled path. This plan's HANDBOOK entries are G-039/A-065. A-063 on main now names the
  Track X.5 runtime-CI decision (merged via #67/#69, before this plan), so #66's reflection entries renumber
  to the next free identifiers (A-066/A-067, its F-041 to F-042) when its branch updates.
- **Approach** (Kiln, generic; one probe, no per-object probes):
  - New `kiln/render/reflection_probe.{hpp,cpp}`: owns an RGBA16F cube (`Environment::kFormat`) with a full mip
    chain, a D32 depth target reused per face, and its own sampler (trilinear, clamp; seamless cube sampling).
    Face size from `ReflectionProbeDesc` (default 256, see Cost). Created once with the renderer, not per frame
    and not on resize: its size does not follow the swapchain. Level change needs no recreation, only a forced
    recapture (below).
  - Capture: six 90° renders of the scene from the probe position, recorded by
    `Renderer::capture_reflection_probe(frame, draws, position)` before `begin_scene()`, after
    `draw_shadows()` (the probe reuses the frame's shadow map and frame data, so shadows and the marble's
    caustic appear in reflections). Per face: a `FrameData` variant with the face's view/projection (90°,
    aspect 1, same near plane, reverse-Z infinite far) written to a dedicated mapped buffer — the main frame
    data buffer is not touched, so `set_frame_data()` order is unchanged. Face order and orientation follow
    Vulkan cube convention (+X, −X, +Y, −Y, +Z, −Z; the environment cube's generation is the reference).
  - What the probe draws, per face, in order: sky (`draw_sky` path), opaque draws, reflective draws,
    transparent draws — i.e. the same `record_mesh_draws()` passes as the main view, minus the scene captures.
    Reflective draws inside the probe sample the probe's *previous* capture (one frame old, or the environment
    on the first frame): pegs mirror other pegs with one frame of latency and there is no feedback loop, because
    the face being written is never the image being sampled in the same submission — double-buffer the cube
    (two cubes, ping-pong per capture) so sampling and writing never alias. Transparent draws (the marble)
    need a scene copy to refract; inside the probe they get none, so the marble renders with its glass shader's
    environment fallback plus swirl — recognisably the marble, which is what the reflection needs. If that reads
    wrong, the fallback is a dedicated opaque marble proxy material for the probe only; decide from the first
    screenshots, not in advance.
  - No-scene-input path (capture draws pegs and marble without scene copies): today
    `record_mesh_draws()` rejects reflective/transparent draws when scene inputs are null
    (mesh_draw.cpp:197-202), `screen_reflection()` marches the copies, and `glass.frag`'s `trace_scene()`
    samples scene depth before its environment fallback (glass.frag:51-77) -- so capture as sketched above
    cannot record at all without a defined path. Specify it as: (a) the renderer owns dummy 1x1 colour and
    depth copies, bound as bindings 5-6 during capture so descriptors are always valid; (b) a capture-mode
    flag in frame data (`probe_position.w`: 0 = probe disabled, 1 = probe enabled, 2 = capturing into the
    probe) selects no-scene sampling -- `screen_reflection()` returns `kNoScreenReflection` immediately when
    capturing (reflective draws then shade from the previous probe capture via binding 7, which is the
    peg-in-peg path), and `trace_scene()` in glass.frag branches to the environment/probe-previous colour
    without sampling scene depth or colour; (c) `record_mesh_draws()` accepts reflective/transparent draws
    when capturing with the dummy inputs bound, and still rejects them in the main view without real copies.
    Files: `kiln/src/render/mesh_draw.cpp` (accept rule + dummy binding), `kiln/shaders/scene_inputs.glsl`
    (capture-mode helper), `kiln/shaders/screen_reflection.glsl` (early-out), `game/shaders/glass.frag`
    (trace_scene branch), `kiln/shaders/frame_data.glsl` + `kiln/include/kiln/render/camera.hpp` (mode flag).
    Self test: capture a scene containing a reflective box and a transparent glass sphere with no scene
    copies and assert both appear in the probe faces (colour readback), with validation clean -- this is in
    slice 1, since capture is useless without it.
  - Culling and cost control: draws are the same list as the main view; frustum-cull per face against mesh
    bounds if `MeshRange` gains bounds, otherwise submit all (levels are one merged static mesh plus a handful
    of movers/pegs/marble, so submission is tens of draws, not thousands). No shadow-map redraw, no tonemap, no
    scene captures inside the probe. Movers/spinner use the same interpolated transforms as the main view.
  - Mips for roughness: after the six faces, build the mip chain by blit (the environment cube's mip generation
    is the pattern), so mip m is the box-averaged reflection. Sampling maps perceptual roughness to LOD exactly
    as the specular cube does today (`roughness * (mips - 1)`, lighting.glsl), accepting that box mips are not
    GGX-prefiltered: at steel's 0.06 roughness the sample is near mip 0 anyway; brushed brass (10.2e) is where
    the difference could show, and a specular-style prefilter pass over the probe is a later refinement if it
    does. Record this as a known approximation in A-065.
  - Sampling: new binding 7 in the lit descriptor set (`kLitBindings` 7 → 8 in mesh_draw.cpp; bindings 0–4
    lighting, 5–6 scene inputs, 7 probe cube), pushed for every pass that can reach conductor shading --
    reflective and transparent like the scene inputs, and opaque too (the opaque lit_conductor test material
    reaches `image_based_light_conductor()`) -- and bound to the environment specular cube when the probe is
    disabled or not yet captured, so shaders never see a null descriptor. `lighting.glsl` gains `probe_reflection(position, r, roughness)`:
    box-projected parallax correction against a probe box (centre + half extents in the frame data, below), then
    `textureLod(probe_cube, corrected_r, roughness * (mips - 1))`. In
    `image_based_light_conductor()`, the probe replaces the environment + ground proxy + contents-average
    fallback as the base radiance: SSR still wins where it has a validated hit nearer than anything else along
    the ray (exact local detail), the probe fills the rest. The analytic glass sphere's shading is dropped for
    conductors when the probe is enabled: under the old nearest-hit rule its radiance wins exactly where the
    marble is nearest, and it renders tint + glint (plus PR #66's flat contents average), never the swirl --
    so the closest, most-read marble reflection would stay a flat blob by design. Its intersection test is
    kept, for distance arbitration only: the marble is not in the SSR copy (transparent pass, drawn after the
    reflective capture), so without the test an SSR floor hit behind the marble would outrank the probe image
    and reflect floor through it. A sphere hit nearer than the SSR hit (or any sphere hit with no SSR hit,
    validated or bottom-exit fallback alike) therefore keeps the probe radiance -- which is the marble with
    its swirl (anchor offset below puts it in frame), sun glint included from the marble's own shading in the
    capture. The lookup for that case is defined from the capture anchor, not box-projected from the surface
    point: direction = normalize(sphere_hit_point - probe_position.xyz), sampled plain (no parallax
    correction), which is the direction the capture saw the marble along -- but only while the marble has
    not moved since that capture. Staleness policy: the game records the marble centre sampled at the first
    face of a capture (the recorded centre, carried in frame data below) and the capture's travel -- the
    largest distance the centre moves from that sample while the capture is in flight (for an amortised
    capture at 2 m/s and 60 fps, about 0.17 m first-to-last face). By the triangle inequality every face's
    marble sits within (travel + current displacement from the recorded centre) of the recorded centre, so
    that sum is the freshness measure for the whole cube: sphere hits are trusted only while it stays within
    0.10 m (about 3 degrees at the 1.8 m anchor distance); an amortised capture of a fast-rolling marble is
    stale on completion, as it should be. Beyond the limit, the stale flag (frame data, below) makes sphere hits
    return the analytic contents-average proxy. The global limit does not protect rim hits: any lateral move
    shifts the captured disc, so at 0.05 m the far rim of the current sphere already lies outside it (17.3
    degrees from the capture axis against the disc's 16.1 degree radius) and would sample background while
    still outranking SSR. The sphere-hit lookup therefore also gets a per-hit rim guard: the hit direction
    from the capture anchor must fall inside the recorded disc shrunk by the capture's travel -- angle to
    the recorded centre at most `asin(max(radius - travel, 0) / distance(anchor, recorded_centre))` -- or
    that hit alone falls back to the analytic contents proxy. The shrink covers faces captured after the
    first: each face's disc is displaced by at most the travel from the recorded centre (the marble may
    move between faces and return, ending with zero displacement), so a direction inside the shrunk disc
    is inside every face's captured disc. Non-sphere probe fill is unaffected: box projection does not depend on the marble's
    captured position. Box projection from the
    reflecting point is only for the non-sphere probe fill, and can aim far from the marble at contact (the
    accepted trade-off below is approximate position, not a missing marble). Trade-off accepted: probe
    parallax at contact distance is worse than the analytic sphere's exact geometry (its intersection
    distance, used for arbitration, stays exact; the sphere-hit lookup above is exact while the capture is
    fresh, within the 0.10 m limit, and falls back to the analytic contents proxy beyond it), mitigated by
    the anchor sitting near the marble and box projection; judge from screenshots,
    and only revisit (e.g. analytic
    glint blended over the probe marble image) if contact reflections read wrong. Analytic sphere shading,
    ground proxy and contents average retire to the probe-disabled path (and, for sphere hits, the
    stale-marble flag) only, unchanged. Dielectric/wood clear
    coat keep the environment specular cube in this step; switching them to the probe is a follow-up decision
    once the metal look is judged (their reflections are weaker and the environment already reads fine).
  - Frame data: `FrameData` gains `vec4 probe_position` (xyz = capture anchor, below; w = flags, not a mode
    enum: 1 enabled (0 = probe disabled), 2 capturing (no-scene-input path), 4 marble stale per the 0.10 m
    policy above -- set by the game per frame from displacement + capture travel since the recorded centre.
    Flags combine: a reflective draw inside a capture whose previous cube is already stale carries 1|2|4, so
    it takes the no-scene path and the stale sphere-hit proxy at once),
    `vec4 probe_marble` (xyz = recorded marble centre, w = marble radius at capture; the rim guard's disc),
    `vec4 probe_box_centre` (xyz = fixed parallax-box centre; w = roughness LOD
    scale) and `vec4 probe_box_half_extents` (xyz = per-axis half extents; w = capture travel, the rim
    guard's shrink), mirrored in
    frame_data.glsl, static_assert updated. No push-constant change. The box is fixed per level, not derived
    from the moving anchor: centre and half extents come from `geometry.bounds` in taw_game.cpp
    (centre = (min + max) / 2, half extents = (max - min) / 2 -- the same bounds `shadow_bounds_` already
    reads at taw_game.cpp:295-296, but shadow_bounds_ keeps only centre + radius, which is not enough for
    per-axis box projection); the test scene supplies constants like its shadow bounds. `probe_position`
    remains the capture anchor only.
  - Synchronisation: capture writes cube B (COLOR_ATTACHMENT) while the main view samples cube A
    (SHADER_READ_ONLY); after capture + mip blits, barrier B to SHADER_READ_ONLY for the reflective pass, and A
    becomes next capture's target. Frames in flight are already serialised on the queue by begin_frame()'s
    barriers (renderer.hpp), and the probe cubes join that contract like the scene copies: one pair shared by
    all frames in flight. Validation layers are the check; the self test runs with them on lavapipe.
  - Pass order per frame becomes:
    `draw_shadows → capture_reflection_probe (6 faces + mips, when due) → begin_scene → draw_sky → opaque →
    capture → reflective (SSR + probe) → capture → transparent → end_scene`. GPU timestamps gain a fifth pass
    name, "probe" (`kGpuPassNames` 4 → 5, `GpuFrameTimes::passes` likewise), so probe cost is measured
    separately from scene/transparent and 10.2f's SSR cost stays attributable.
- **Probe placement and cadence** (defaults, tunable after screenshots):
  - Anchor: offset from the marble, never at its centre -- a capture at the marble centre is inside the marble
    mesh, whose outward faces are back-face culled from inside, so the marble and its swirl would be absent
    from its own probe. Anchor = marble centre + 1.6 m horizontally toward the camera (against the level's
    fixed camera forward, so the direction is stable per level) + 0.8 m up: ~1.8 m from the marble centre,
    so the 1 m marble subtends roughly 32 degrees and reads clearly in the probe, while the anchor stays
    within ~2 m of the pegs the marble is actually beside, keeping their parallax error small under box
    projection. The offset anchor is smoothed with the same critically damped spring style as the follow
    camera so reflections don't swim as the marble rolls; on respawn/teleport the spring snaps (forced
    recapture below). The probe box is the fixed level bounds (frame data, above). Camera anchor was
    rejected: reflections would move with the camera, not the pegs, and anchor-to-peg distance varies with
    framing. Level-centre anchor was rejected: courses are ~50-65 m, parallax error at the ends would put
    the floor reflection in the wrong place, and the marble would be a few pixels. Fixed height above the
    marble alone was rejected: the marble would sit at the probe's nadir, distorted across the -Y face seam,
    exactly where peg-side reflections sample.
  - Cadence: every frame at 256² first, measured; if over budget, amortise one face per frame (full refresh
    every 6 frames, mip rebuild only after the last face — reflections lag up to ~100 ms at 60 fps, invisible
    for slow movers, possibly visible on the spinner), or recapture only when the marble has moved > 0.10 m
    from the recorded centre (first-face sample; the staleness limit above also counts the capture's travel,
    and the stale flag covers sphere hits while a capture is in flight) or a mover/spinner is active. At a rolling 2 m/s that threshold is reached every 50 ms, so
    movement-triggered cadence saves little while the marble rolls; it mainly avoids capturing a settled
    scene every frame. Forced recapture on level load, marble respawn/teleport, and
    marble look change (N key). The cadence is a `ReflectionProbeDesc` field, not a shader constant, so the
    playtest can compare without recompiling shaders.
- **Cost and measurement:** separate budget from 10.2f's SSR target (< 0.3 ms at 1080p on the 780M, still to be
  measured). Probe target: under 0.5 ms/frame amortised at 256² faces on the 780M (6 × 256² = 0.39 Mpx, about
  a fifth of a 1080p frame, but with full scene shading per pixel and no tonemap; the merged level mesh means
  vertex cost is the risk, not fragments). 128² (0.1 Mpx) is the fallback if 256² misses; below 128² plank
  grain in reflections turns to mush and the step has failed its goal. Measured with the new "probe" GPU
  timestamp in the playground peg station and level 3, reported in HANDBOOK with the face size and cadence that
  met budget. CPU cost: 6× draw recording of a tens-of-draws list; no steady-state allocation (frame arena).
  Lavapipe CI cost: self tests capture at 64², one frame, so CI time stays bounded.
- **Self tests** (`kiln/src/render/self_test.cpp`, production recording path as with SSR):
  - `test_reflection_probe`: a reflective mirror box facing a red opaque box, probe captured from a known
    position; centre pixel reads red-dominant through the probe with SSR confidence forced to miss (ray leaving
    the screen), proving the probe path, not the march. Same scene with probe disabled reads the environment
    fallback (the #64 assertion, unchanged).
  - Marble colour: a steel face beside the marble (or a swirl-textured sphere stand-in); with the probe
    enabled the reflected centre pixel carries the swirl colour (green/blue dominant per palette) through the
    probe, proving the analytic sphere's shading no longer supplies the colour at contact distance; with the
    probe disabled the contents-average path is unchanged. Marble occludes SSR: the marble sits on the steel
    face's reflection ray with a floor hit in the copy behind it -- SSR alone would return the floor colour,
    but the sphere-distance test keeps the probe marble; with the marble removed the SSR floor hit comes
    through, proving the arbitration test is live. Stale marble: same scene captured, then the marble moved
    0.30 m without recapture -- the sphere-hit centre pixel reads the analytic contents proxy (stale flag), not
    the probe background behind where the marble was; moved only 0.05 m it still reads the probe marble. Rim
    hit: at that same 0.05 m move, a ray grazing the far rim (outside the recorded disc) reads the contents
    proxy through the rim guard while the centre pixel still reads the probe marble. Per-face disc: the
    marble moves 0.05 m between faces and returns (travel 0.05, displacement 0, stale flag off) -- a
    rim-edge direction inside the unshrunk recorded disc but outside the travel-shrunk disc reads the proxy.
  - Parallax: probe box correction unit-checked on CPU against the shader formula for a floor point.
  - Capture determinism: two captures of a static scene give identical centre pixels; reflective-in-probe uses
    the previous capture (first frame environment, second frame the other peg's colour).
- **Files:** `kiln/include/kiln/render/reflection_probe.hpp` (new), `kiln/src/render/reflection_probe.cpp`
  (new), `kiln/render/renderer.{hpp,cpp}` (capture entry point, pass order, timestamps, ping-pong cubes),
  `kiln/render/mesh_draw.{hpp,cpp}` (binding 7, `kLitBindings`), `kiln/render/camera.hpp` +
  `kiln/shaders/frame_data.glsl` (probe position/box), `kiln/shaders/lighting.glsl` (probe sampling, conductor
  fallback order), `kiln/shaders/screen_reflection.glsl` (unchanged march; confidence blending target changes),
  `kiln/shaders/scene_inputs.glsl` (capture-mode helper), `game/shaders/glass.frag` (no-scene trace branch),
  `game/shaders/metal.frag` (probe path, ground proxy only when probe disabled), `game/src/metal.hpp`,
  `game/src/taw_game.cpp` (anchor smoothing, cadence, forced recapture), `kiln/src/render/self_test.cpp`,
  `kiln/CMakeLists.txt` (new sources/shaders if any), README, GAME_DESIGN, HANDBOOK A-065.
- **Slices** (small, verifiable PRs; each CI-green and playtestable):
  1. Probe capture only: ✅ done (2026-12-13, merged #75, A-070). `reflection_probe.{hpp,cpp}`, renderer entry point, timestamps, no-scene-input path
     (dummy copies + capture-mode flag), self test capturing a coloured-box scene with reflective and
     transparent draws present and reading pixels back; nothing samples it in the game yet. Done when the test
     reads the box colour from the right face, the reflective/transparent draws appear in the faces, and
     validation is clean.
  2. Conductor sampling: ✅ done (2026-12-13, merged #78, A-071). Binding 7, frame data, `probe_reflection()`,
     metal.frag fallback order, probe-disabled path identical to today; self tests above.
  3. Game integration and tuning: 🚧 implemented, pending playtest (A-075). Marble anchor + spring (16/8
     stiffness, stiffer than the follow camera's 10/4 so the anchor-to-marble distance holds at speed),
     cadence every frame at 256² (`ReflectionProbeDesc::capture_interval_frames`), forced recaptures on
     level load/respawn/look change, frame data from the game (level-bounds parallax box, test-scene
     constants). Still owed: playground/test-scene screenshots from low and high cameras, swimming judged
     in motion, GPU cost measurement on the 780M. Done when the user has looked at it and the cost is
     recorded -- not before.
- **Risks:** vertex cost of redrawing the merged level mesh six times (mitigation: 128² faces don't help
  vertex cost; per-face frustum culling needs mesh bounds, or accept and measure); reflection swimming from a
  moving anchor (spring + box projection; judge in motion, not stills); one-frame-old peg-in-peg reflections
  (accepted, A-062 already accepted none); marble in probe without scene copy may read wrong (opaque proxy
  material fallback, above); marble moved since capture (displacement + capture travel within 0.10 m trusts
  the probe marble, beyond it sphere hits fall back to the flat contents proxy until the next completed
  capture, and hits outside the recorded disc fall back per-hit even within the limit -- a fast-rolling
  marble's reflection reads flat between captures and its rim band reads flat while rolling slowly;
  accepted, measured in slice 3);
  box-mip roughness approximation for brushed metal (prefilter refinement later);
  descriptor/binding change touches every lit material's pipeline layout (all materials recreate; self tests
  cover); cube rendering + barrier validation differences: CI now runs lavapipe runtime on both OSes
  (Track X.5, A-063), but lavapipe is a software driver, so the Windows probe run (validation layers, real
  GPU) is still manual on the user's machine per AGENTS.md, in slice 3 before the step is called done.
- **Alternatives considered:** planar reflection across the floor plane (exact floor, cheaper: one extra render;
  rejected: pegs would not mirror blocks, movers, other pegs or the marble correctly, and courses have multiple
  floor heights, ramps and drops, so no single plane); SSR only with more tuning (rejected by G-037 to G-039:
  off-screen rays have no image to sample); static probe baked per level at load (cheap, rejected: movers,
  spinner and marble would be absent or frozen in reflections, and the marble beside a peg is the reflection
  that matters most); per-peg probes (rejected: capture cost × pegs, no benefit at peg spacing ≥ 1.4 m).
- **Open questions for the user:** face size/cadence default (256² every frame vs amortised) once measured;
  anchor spring stiffness; keep SSR layered on top (decided yes for downward rays, A-076/G-044: the probe's floor image is
  self-occluded by the reflecting peg, so dropping the march re-opens the pale band; the 0.3 ms SSR
  budget and second scene copy stand); merge order for PR #66 (plan: this plan
  merges first, #66 follows as the interim look with its entries renumbered to A-066/A-067/F-042 -- decided
  in the plan text above) and the stale-marble 0.10 m trust limit (plan: as specified above, tuned from the
  slice 3 measurement); dielectric clear coat onto the probe in the same step or later (plan says later).
- **Done when:** self tests above pass with no validation errors; pegs in the playground and level 3 mirror
  planks, sky, blocks, other pegs and the marble's swirl from low and high cameras, without tan, black or pale
  bands; GPU cost recorded against the 0.5 ms budget with the face size/cadence that met it; `tools/verify.sh`
  passes; the user has looked at it.

**10.2h Blue sky and clouds (visible sky)** · 🚧 in progress (implemented 2026-12-14, merged #79;
revised to a cloud sea by user decision, G-042; developed in parallel with 10.2g slice 2 and rebased onto it
after #78 merged)
- **Revision 2026-12-14 (user decision, G-042; supersedes the gradient-below and clouds-above bullets of the
  approach below, A-074):** the player is up among the clouds. A cloud deck fills the view below the horizon
  (sunlit tops, gaps into deep blue haze), a thin layer of scattered clouds drifts overhead, and both merge
  into a bright haze band at the horizon, all with a blue tint. Each layer is a plane one unit from the viewer
  along y, at infinity: the view direction is projected onto it (`dir.xz / |dir.y|`), so cells shrink toward the
  horizon; detail fades into the haze with distance and the noise is skipped once invisible (the horizon band
  costs no fbm). Clouds live in `kiln/shaders/sky_clouds.glsl` (only `sky.frag` includes it), on
  `kiln/shaders/lattice_noise.glsl` (`lattice_` names: Taw's game shaders include `sky.glsl` through
  `lighting.glsl` and have their own `value_noise`). **3 octaves** (user decision after measuring 4, F-044).
  The test-only `environment_sample_test.frag` keeps the check that the environment cube's faces are oriented
  as the hardware samples them, which `test_sky` made while the sky sampled the cube. Final constants are in
  `sky_clouds.glsl`.
- **Result (2026-12-14):** self tests pass (`test_sky`: CPU mirror within ~2e-4 relative, horizon haze at the
  level centre, deck with sunlit tops and gaps looking down, 16–40% cloudy pixels looking up, drift over 60 s
  in both layers, the sun disk clear at 0 s and dimmed by its coverage under a cloud at 120 s; `test_environment_sampling`; 10.2g probe capture and sampling
  tests green on the combined code after rebasing onto #78). Scene pass at 1280×720, level 1 start view, Debug: 0.520 → 0.737 ms (+0.217; 4 octaves were
  +0.32); 1920×1142 not measured, ≈ 0.51 ms by pixel scaling — about at the 0.5 ms target (F-044, PERF.md). The
  user accepted the look from low, side and up views; drift speed still to be checked in motion.
- **Goal:** the visible background is a simple blue sky with slow drifting clouds. Today `sky.frag` samples the
  environment cubemap, so the sky shows the three bright workshop panels and the dark ground hemisphere that
  exist for reflections — floating rectangles in the sky and a dark void when looking down past the course.
- **Approach (original spec, visible sky only; user decision 2026-12-13 — the gradient-below, clouds and file
  bullets are superseded by the revision above; the sun disk, unchanged environment and pipeline cleanup
  stand):** `sky.frag` computes everything analytically:
  - **Gradient** (`sky_background_radiance()` in `sky.glsl`): existing `kHorizon`/`kZenith`, horizon → zenith
    by `sqrt(max(dir.y, 0))`, so below the horizon stays at the pale horizon colour.
  - **Clouds** in `sky.glsl` (+ a new `kiln/shaders/noise.glsl`: 3D value noise + fbm on an integer-hash
    lattice, so the self test can mirror it on the CPU): `coverage(dir, time)` samples fbm at
    `dir * kCloudScale + wind * time` (4 octaves), shapes it with a `smoothstep` coverage band, fades it out
    at the horizon (`smoothstep(0.0, 0.08, dir.y)`, so looking down never evaluates or shows clouds), and
    colours it from shadow to sunlit by density. `FrameData.time.x` drives the drift; wind is in dir-space
    units/s. Early-outs keep the cost down: no fbm at or below the horizon, and the sun disk's cloud
    attenuation (coverage sampled toward the sun direction) is evaluated only inside a cone around the sun.
  - The **sun disk** stays analytic, multiplied by `(1 - coverage toward the sun)`.
  - The environment cubemap is **unchanged**: `sky_radiance()` with its dark ground and the workshop panels
    in `environment.glsl` still feeds IBL, the glass shader's environment fallback and the conductor
    environment fallback, where the ground/panel contrast is what reflections need (G-037–G-040, A-067).
    Consequences accepted for v1: 10.2g probe captures draw this visible sky, so clouds appear in peg
    reflections (frozen at capture time — right, they are the sky); the glass env fallback stays cloudless.
  - **Pipeline cleanup:** the sky pipeline drops its cube binding (no descriptor set; `record_sky(cmd, sky,
    frame_data)` loses the `Environment` parameter — callers: `Renderer::draw_sky`, the 10.2g probe capture,
    `test_sky`), so background pixels are ALU, not a cube sample plus fbm.
- **Starting constants (original spec, superseded: final values in `sky_clouds.glsl`, G-042):** cloud scale 3.0, 4 octaves,
  coverage band 0.52–0.68, wind (0.008, 0, 0.003)/s, horizon fade height 0.08, cloud shadow colour
  (0.42, 0.50, 0.72), lit colour (1.06, 1.03, 0.98) — linear HDR, before AgX.
- **Files (original spec; as built: `lattice_noise.glsl` and `sky_clouds.glsl` instead of `noise.glsl`, plus
  `environment_sample_test.frag`, A-074):** `kiln/shaders/noise.glsl` (new), `kiln/shaders/sky.glsl`, `kiln/shaders/sky.frag`,
  `kiln/include/kiln/render/sky_draw.hpp` + `kiln/src/render/sky_draw.cpp`,
  `kiln/include/kiln/render/renderer.hpp` + `kiln/src/render/renderer.cpp` (call + comments),
  `kiln/src/render/reflection_probe.cpp` (call site), `kiln/src/render/self_test.cpp` (`test_sky`: CPU mirror of
  gradient + clouds + sun, centre checks, coverage/drift assertions; probe tests unchanged unless they assert
  sky colours), PLAN, GAME_DESIGN §8, HANDBOOK G-041/A-072, PERF.md rows.
- **Self tests (original spec; superseded below the horizon by the cloud sea: looking down now asserts a deck
  with sunlit tops and gaps that changes over 60 s instead of exactly `kHorizon`; the level centre is the
  horizon haze; a covered-sun view at 120 s checks the disk's attenuation — see Result):** `test_sky` compares
  per pixel against the CPU mirror (tolerances as today: 3%, 12% in the
  horizon band; coverage edges are continuous, so threshold flips stay small). Looking down: centre is exactly
  `kHorizon` (clouds faded out). Looking up: an asserted fraction of pixels is cloud-covered (guards a
  degenerate always/never-cloud result even if both sides mirror wrong together). Drift: the same view at
  t and t+60 differs above the horizon and is identical below it. Fallback if GPU/CPU float divergence makes
  the mirror flaky in practice: exact checks only where clouds fade out (down/level views), statistical
  checks (coverage fraction, mean colour bounds) above the horizon — recorded as an F- entry if it happens.
- **Cost and measurement:** scene pass before/after on the 780M at 1280×720 and 1920×1142 (the F-043 views),
  recorded in PERF.md. Target: clouds add under 0.5 ms at 1080p-class sizes; recorded honestly either way.
- **Risks:** fullscreen fbm cost (mitigated by the early-outs above; if it misses target, drop to 3 octaves
  or a coarser domain scale before touching quality); horizon stretching/shimmer (dir-space noise plus the
  fade band; check in motion, not stills); CPU-mirror divergence (fallback above).
- **Alternatives considered:** billboard cloud sprites (extra draws, transparency sorting against the glass
  pass); clouds baked into the environment cubemap (static, and pollutes IBL); raymarched volumetrics
  (disproportionate for a background).
- **Done when:** self tests above pass; `tools/verify.sh` passes; scene-pass cost before/after recorded in
  PERF.md against the target; the user has looked at low/high views and the sun through clouds and accepts
  coverage and drift speed; 10.2g probe self tests stay green on the combined code.

**10.2i Benchmark scene and `--benchmark` mode** · 🚧 in progress (user request 2026-12-14, plan approved the same
day: "a foundation of consistent and comprehensive performance/visual tests"; programmable views make each run
one-shot and consistent. Slice 1, the runner, merged; slice 2, screenshots (per view, any pose, F12),
implemented 2026-12-15, F12 checked by the user; A-080, A-082)
- **Why:** the 10.2g cost measurement needs pegs in view and the probe near them, which the shipped levels only give
  after rolling the marble there by hand. First numbers (2026-12-14, 780M, Debug, 1280×720, clocks not pinned;
  probe pass, ms): 256² every frame 1.08 playground start / 0.60 level 3 start / 1.25 at the playground's peg field;
  256² every 3rd frame 0.47 / 0.21 / 0.48; 128² every frame 0.64 / 0.26 / 0.70; 128² every 2nd frame 0.36 / 0.13 /
  0.38. These differ by view, so a fixed, repeatable scene and views are needed before 10.2g picks a default, and
  every later rendering change (10.2e's brass strip, Later's AO/bloom) gets the same before/after.
- **Scene: `game/levels/benchmark.toml`**, a shipped level built only from real pieces (so it renders and costs what
  the courses do, and new pieces join it as they are added): a compact 16 × 16 m plank floor; a steel peg field
  (slalom, staggered, a big peg); blocks, a ramp to a raised pad; a shuttle and a lift (moving on tick time and
  restarted per view, so deterministic); a spinner; the goal pad. Dense enough that most views show
  several metal surfaces, the marble and open sky.
- **Views:** `[[view]]` tables in the level (`name`, `camera`, `target` = the point looked at, `marble` = where the
  marble rests for that view; amended in implementation from yaw/pitch angles, which are harder to write and
  check), parsed like the other pieces and ignored outside benchmark mode. Six: `overview` (wide, high), `pegs-low`
  (low camera at the peg field: peg-side reflections, the A-076/A-077 band/wedge), `marble-pegs` (close-up of the
  marble beside steel: marble in reflections), `movers` (the shuttle crossing to the goal pad), `spinner-ramp`,
  `horizon` (grazing, mostly sky and cloud sea). Level pegs are steel only; brass stays in `--test-scene`.
- **Mode: `taw --benchmark [--level <file>]`** (default level `benchmark.toml`): no input; for each view, place the
  marble (at rest) and the fly camera, hold it for 4 s, discard the first 1 s (clocks ramp, probe settles), then
  average the frame stats; uncapped unless `--max-fps` is given. At the end it prints one table (view × fps, GPU
  total, per pass) in the PERF.md row format and exits 0. Validation, sanitizers and the leak checks run as in any
  run, so `--benchmark` on Debug is also a visual-path smoke test.
- **Probe flags:** `--probe-size <64..512>` and `--probe-interval <n>` set `ReflectionProbeDesc`, so cadence
  comparisons need no rebuild (replaces the local env-var patch used for the numbers above).
- **Slices:** 1. the level's views, `--benchmark`, the probe flags, the table, self tests for view parsing and the
  runner (synthetic frames). 2. **Screenshots per view** (user direction 2026-12-14, "visual tests"): the game
  writes one image per view (the tonemapped swapchain image copied to a readback buffer at the view's midpoint,
  saved by SDL as BMP/PNG under a run directory), so a visual check doesn't depend on desktop screenshot tools,
  window focus or timing (desktop captures during slice 1 caught the wrong window and drifted between views).
  Later, possibly: comparing images against references with a tolerance.
- **Slice 2 plan** (refined 2026-12-14, revised 2026-12-15 with the user; approved and implemented 2026-12-15, A-082):
  - **When:** one extra, unmeasured *capture frame* at the end of each view (after its 4 s hold), not at the
    midpoint: the copy, the wait for it and the PNG write would otherwise land inside the measured window. Pieces
    that move show their pose at about 4 s into the view (tick-driven, so the same pose to within a frame or two).
  - **Kiln, render:** `Renderer::request_capture()` makes the next `end_frame()` copy the tonemapped swapchain
    image into a host-visible readback buffer (after tonemapping, before presentation; layout transitions
    included). `Renderer::take_capture()` returns it once that frame's fence has signalled (as the GPU timestamps
    are read): `CapturedImage{width, height, bgra, tag, pixels}`, 8-bit sRGB BGRA or RGBA as the swapchain is, with
    the frame's tag (so an image begun before a restart is told apart). The swapchain gains `TRANSFER_SRC` usage
    where the surface supports it; elsewhere `request_capture()` reports that capture is unavailable (a warning
    per view, the benchmark still runs). The buffer is created per capture and
    freed when taken: captures are rare and never in a measured frame, so no steady-state allocation.
  - **Kiln, platform:** `kiln::save_png(path, image)` writes it with SDL 3.4's `SDL_SavePNG` (no new
    dependency), converting byte order through an SDL surface.
  - **Two modes, one runner:** `--benchmark` (timings, then one capture frame per view, as above) and the new
    `--screenshots`, for looking rather than measuring: each view is cut to as in the benchmark, held only until
    the probe and the image have settled (about 1 s), captured and left; no timings, about 1.5 s per view, then
    exit. `--view <name>` (either mode) keeps a single view.
  - **For agents** (user direction 2026-12-15: "allow AI agents to take screenshots, to autonomously review
    visuals"): an agent looks at a change by running `taw --screenshots` (or with `--level`, or a scratch level of
    its own with its own `[[view]]`s outside the repo) and reading the PNGs. No desktop capture tool, no window
    focus, no key presses; the same images on every machine. AGENTS.md gets a short "Looking at the game" section
    with the commands; the `[[view]]` format is already documented with the levels.
  - **Screenshots at any point** (user direction 2026-12-15: "trigger a screenshot at any point, so an agent could
    fly the camera to a certain point, screenshot, and review"):
    - *The player:* F12 in normal play (follow or fly camera) saves the current frame to
      `screenshots/manual/<date-time>.png`. The log line gives the path and the camera pose, as a ready
      `[[view]]` block and as the command-line flags below, so an agent can reshoot that view or turn it into a
      fixed one: the flags (level and marble seed included) restore the level, the seed (so the look), the camera
      and the marble's place, while the block restores only the camera and the marble's place, in the level file it
      is pasted into; neither restores moving pieces or the marble's spin, so the PNG stays the reference for what
      the user saw (a level path containing an apostrophe logs a `--level <the level file below>` placeholder in the
      flags, the path itself on the next log line: substitute it, shell-quoted).
    - *An agent:* `taw --screenshot --camera x,y,z --target x,y,z [--marble x,y,z] [--level ...] [--at <s>]` places the
      fly camera there (the marble too, else at the start), lets the scene run `--at` seconds (default 1: probe
      settled; movers at that time), saves one image to `screenshots/<level>/shot.png`, prints its path and exits:
      about 2 s per shot, so an agent "flies" by changing the pose and running again, reading each image.
    - Not in this slice (Later): driving a running game from outside (a command channel: move, wait, shoot),
      for shots that need live play such as the marble mid-roll.
  - **Where, and no bloat** (user direction 2026-12-15: in the repo, gitignored, not growing over time):
    `screenshots/<level>/latest/<NN>-<view>.png` under the working directory (the repo root when run as
    documented), with `/screenshots/` in `.gitignore`. Each run first moves `latest/` to `previous/` (replacing
    the old `previous/`), so at most two sets per level exist: the current one and the one before, which is what a
    before/after comparison needs. Only files named as the game names them are ever deleted (`NN-<view>.png` in `previous/`,
    `<date-time>.png` in `manual/`); anything else in `previous/`, or a file or a link where a level, `latest/`,
    `previous/` or `manual/` directory is expected, stops a `--screenshots` run before anything is deleted through
    it (an F12
    save into a linked `manual/` is refused outright, and a shot file that is a link is never written through; a
    `--benchmark` whose screenshot directory is refused warns and times without images instead of exiting).
    `--shots <directory>`
    overrides the root (the CTest test writes into the build tree). 0.3-0.7 MB per image at 1280×720 (measured).
    `manual/` keeps the newest 20 images (older ones the game wrote are deleted on the next F12); `shot.png` is
    overwritten.
  - A failed capture or write is a warning; a benchmark's numbers stay valid and its exit status 0, while
    `--screenshots` exits 1 when an image is missing (that run exists only for its images). Paths are logged.
  - **Done when:** `taw --screenshots` and `taw --benchmark` write six PNGs that match what the window showed, on
    Linux (Windows when available); a second run leaves exactly `latest/` and `previous/`; verify and CI green; the
    user has looked at the images.
- **Not in this step:** a CI job that measures timings (lavapipe timings mean nothing). Slice 2's CTest test only
  checks that the capture path works.
- **The hard-coded lighting test scene** (`--test-scene`: material sphere rows, roughness sweep) stays for lighting
  work; it gains a small steel peg field (already written on this branch) so peg shading can be looked at there too.
- **Files:** `game/levels/benchmark.toml` (new), `game/src/level.{hpp,cpp}` (`[[view]]`), `game/src/main.cpp`
  (flags), `game/src/taw_game.{hpp,cpp}` (benchmark runner), `kiln/core/frame_stats.*` if a summary accessor is
  needed, a self test for `[[view]]` parsing, README.md, PERF.md (how to measure: `--benchmark`), HANDBOOK.
- **Done when:** `taw --benchmark` runs the five views and prints the table on Linux (Windows when available);
  repeated runs agree within the noise noted in PERF.md (~10%); the 10.2g probe cost is recorded from it in PERF.md
  and HANDBOOK with the face size and cadence chosen; `tools/verify.sh` and CI are green; the user has looked at
  each view.

**10.2j Grazing-angle filtering for procedural patterns** · ✅ done (2026-12-15; promoted from Later: the
shimmer noted in PR #85 — "at shallow angles the deck's fine plank grooves shimmer into stripes" — seen again by
the user; PLAN Later's ramp-slope moiré item is the same defect)

Goal: at shallow angles the wood fibre/ring pattern and the metal tool marks stop striping and crawling in motion,
without visibly softening close-up grain. One PR; the stages below are screenshot-checked in order.

**Diagnosis (2026-12-15, from `--screenshots` pegs-low / spinner-ramp):** the patterns already fade by
`pattern_contrast(fwidth(...))` (G-006; full contrast below 0.25 cycles/px, gone above 0.6, `noise.glsl`), yet at
grazing angles the deck shows fine corduroy striping and the ramp's side face stripes. Residual causes, in likely
order:
1. The 0.25–0.6 transition band is the moiré band itself: features of 2–4 px, point-sampled, beat against the pixel
   grid and crawl as the camera moves. The fade also modulates with a noisy derivative (`fwidth(rings)` includes the
   fbm distortion term), so contrast itself flickers per pixel.
2. The rate is isotropic (`fwidth` is an L1 sum; fibres use `length(fwidth(across))`). At grazing angles the pixel
   footprint is a long ellipse: the pattern's variation along its major axis is what aliases, and the across-grain
   rate mixes both screen axes instead of measuring that major axis.
3. The pore fade is not mean-preserving: `smoothstep(0.55, 0.85, noise)` has a nonzero mean, so fading its amplitude
   shifts the average albedo with distance — visible as banding/popping where the fade engages. (The fibre term
   multiplies zero-mean noise and the ring term mixes to a constant, so those two are mean-safe.)
Out of scope: MSAA/TAA (Later) — bevel-edge aliasing is a separate defect and the screenshots show pattern
striping, not edge crawl; the environment/probe samplers already mip and anisotropically filter (probe 8×, G-047).

**Approach:**
1. *Baseline shots:* before-poses first — pegs-low and spinner-ramp views plus a `--screenshot` pair ~2 cm apart
   over the deck and beside the ramp (the pair is the crawl check a still cannot show); record the scene-pass times
   from a `--benchmark` run for the cost comparison.
2. *Fade curve:* widen and start earlier in `pattern_contrast` (shared by wood and metal), tuned on the baseline
   poses at the window sizes available. The rate is cycles/pixel, so one curve serves all resolutions; the risk is
   near grain washing out sooner — the poses at several distances are the gate.
3. *Anisotropic rate:* measure the footprint's major axis from the 2×2 Jacobian of the pattern coordinates
   (`dFdx`/`dFdy` of `across` in wood; of the profile point in metal) via its largest singular value (closed form
   for 2×2), and feed that rate to the fade for fibres, pores and rings alike.
4. *Mean-preserving pores:* fade the pore term around its mean so distance changes contrast, not brightness.
5. *Re-shoot and measure:* same poses plus the close-up views (overview, marble-pegs) to confirm near grain is
   intact, the pose pair to confirm no crawl, pegs close for the metal marks; a PERF.md row for the scene pass.

**Files:** `game/shaders/noise.glsl` (`pattern_contrast`), `game/shaders/wood.frag`, `game/shaders/metal.frag`,
possibly a permanent deck-grazing `[[view]]` in `game/levels/benchmark.toml` (decision below), HANDBOOK entry,
PERF.md row. No CPU mirror exists for the pattern fade today — the screenshots are the check, as with other
material work.

**Done when:** the grazing poses show no striping and the pose pair shows no crawling; close-up grain and peg tool
marks still read; `tools/verify.sh` and CI green; cost recorded; the user has looked at the before/after images.

**Open decisions (for the user at plan review):**
- A permanent `deck-grazing` benchmark view makes the before/after repeatable but breaks PERF comparability with
  earlier rows (the views must stay fixed; saying so in PERF.md is the accepted cost) — or keep to ad-hoc
  `--screenshot` poses and no benchmark change.
- How much near-field softness is acceptable if the wider fade needs it: stripes gone at every angle, even if grain
  gives up a little sooner with distance.

**Result (2026-12-15):** rings are footprint-averaged (8 profile taps along the ring normal + sinc envelope to the
profile mean — the procedural equivalent of mip/anisotropic texture filtering; hardware AF itself does nothing
without textures), while fibres/pores/metal marks fade to zero by ~3 m under `pattern_contrast(0.08–0.35)` with
Jacobian rates (the pore *contrast* fades to zero, but the pore term itself settles at its measured mean, 0.028,
preserving average brightness — future tuning must not treat the far pore contribution as zero). Two point-sample fade curves for everything were tried and rejected in playtest (grain erased at
follow distance, then shimmering there). User playtest: shimmer acceptable at follow distance and beyond, ring
lines persist; remaining jagged edges are geometric aliasing — MSAA/TAA stays a separate Later step. Scene pass
on pegs-low 1.618 → 1.679 ms (clocks unpinned). HANDBOOK G-050.

**10.2e Rail and banked platform** · ⏳ planned (split from 10.2d)
- **Rail** `[[rail]]` (`position`, `length`, `height` (default 0.15 m), `direction`): a low walnut lip,
  bevelled box mesh + box collision; catches a slow marble, a fast one can hop it.
- **Banked platform**, pulled forward from 10.4 because it is cheap: `bank` (degrees, tilt about the
  platform's long axis) on `[[platform]]`. Rotated box in both mesh and collision (physics already supports
  rotated boxes).
- The movers' brass edge strip (10.2b) on the same metal material, with a brushed mode along an object axis.
- Playground extended with a railed bridge and a banked turn.

**Done when** (whole step): the playground with shuttle, lift, spinner, pegs, rails and a banked turn is
playable start to finish; a marble rides a mover without slipping or jitter; mover motion is identical across
frame rates (tick-time driven); every piece's mesh and collision agree (self tests); `tools/verify.sh` passes;
the user has playtested each PR's pieces. Level 4 (10.4) is then built from these pieces.

#### 10.3 Checkpoints and level progression · ⏳ planned
- A checkpoint pad in the level file: falling respawns at the last checkpoint reached, falls still counted,
  the clock still running. Without this, longer and harder levels punish a late fall with a full restart.
- Progression: finishing a level offers the next shipped level (no command-line flag needed for levels 2
  and 3), with the level list in one place in game code.
- Persistence and course select basics: unlocked levels and the best time/falls per level are saved
  locally and shown when choosing a course (GAME_DESIGN.md §9).
- **Done when:** a fall after a checkpoint respawns there, finishing level 1 leads to level 2, a best
  time/falls survives a restart and is shown in course select, and the run state machine's self tests
  cover the checkpoint and progression behaviour.

#### 10.4 Banked platforms and a level that uses movers and obstacles · ⏳ planned
- The banked platform moved to 10.2e (cheap, and the playground wants it); this step is level 4.
- Level 4 built from movers, a spinner, pegs, rails, a checkpoint and a banked turn, tuned by playtest
  like 10.1. This is the first course that cannot be crawled: timing is part of it.
- **Done when:** the banked piece renders and collides from the same numbers, level 4 is playable start to
  finish, and `tools/verify.sh` passes.
- Later, if playtests want them: curved channel turns, a funnel/bowl, a seesaw (a dynamic or
  torque-driven kinematic piece), and surface types (felt that slows the marble, polished varnish
  that lets it slide).

### Track C: Continuous integration · ✅ done (2026-12-10)
Runs alongside the main steps, one PR per sub-step. Goal: every PR to `main` is built, statically analyzed and
(from C.3) leak-tested automatically, so problems surface in review instead of later.

**Runner choice:** GitHub's Ubuntu images ship an older clang and libraries than our C++23/clang 23 toolchain, so
jobs run in an **`archlinux:latest` container** on `ubuntu-latest`. That matches the development machine
(F-001) and gets current clang, CMake, Ninja, glslc and Vulkan headers from pacman. Builds use `ccache`,
cached with `actions/cache` per compiler and preset. Each job builds one configuration into `build/ci`, and
its FetchContent sources (`build/ci/_deps/*-src` with the population stamps in `build/ci/CMakeFiles/fc-stamp` and `fc-tmp`) are cached with a key on
`cmake/KilnDependencies.cmake`. Actions are pinned to full commit SHAs, and the
workflow gets read-only `permissions` except where a job needs more (CodeQL: `security-events: write`).
Concurrency group per PR cancels outdated runs.

#### C.1 Build workflow · ✅ done (2026-12-10)
- `.github/workflows/ci.yml`, triggered on `pull_request` to `main` and `push` to `main`.
- Job `build` with a matrix: `clang debug`, `clang release`, `gcc release` (GCC 16 keeps the code portable across
  compilers). Configure with the presets into `build/ci`, forcing `KILN_WARNINGS_AS_ERRORS=ON` and
  `KILN_SANITIZE=ON`; warnings are errors, so a warning fails CI. Each job caches its FetchContent sources
  (key: `cmake/KilnDependencies.cmake`) and its ccache directory, set up to cache precompiled-header compiles
  (F-013). C.2 generates its own compile database.
- **Done when:** a PR shows green `build (clang debug)`, `build (clang release)` and `build (gcc release)`
  checks; a deliberately introduced warning turns them red; warm-cache builds finish in a few minutes.
- Docs-only PRs (only `*.md`/`docs/` changed) skip the build, tidy, runtime and CodeQL jobs via a
  `changes` job in each workflow (2026-12-13, A-060); pushes and the weekly CodeQL run always run all.

#### C.2 Static analysis: clang-tidy and CodeQL · ✅ done (2026-12-10)
- **`.clang-tidy`** at the repo root, used locally and in CI: `clang-analyzer-*` (Clang Static Analyzer: leaks,
  use-after-free, use-after-move, null dereference, uninitialized values), `bugprone-*`, `concurrency-*`,
  `misc-*`, `modernize-*`, `performance-*`, selected `cppcoreguidelines-*` (owning memory, special member
  functions, casts, member init, forwarding) and selected `readability-*` checks, plus `readability-identifier-naming`
  enforcing the AGENTS.md naming rules. Disabled checks have a one-line reason in the file. Only `kiln/` and `game/`
  are analyzed. `WarningsAsErrors: '*'`.
- **`tools/tidy.sh`** (`--changed`, `--fix`): runs `run-clang-tidy` on our sources with the Debug compile
  database; needs only a configure, not a build. `tools/verify.sh` runs it.
- `CMAKE_CXX_SCAN_FOR_MODULES OFF`: we don't use modules, and the scan put build-time `.modmap` files into the
  compile database, which broke clang-tidy on an unbuilt tree (also saves a scan step per file).
- CI job `clang-tidy` in `ci.yml` (configure + `tools/tidy.sh`).
- **`codeql.yml`**: CodeQL `security-and-quality` for C/C++, manual build mode, on PRs, pushes to `main` and weekly.
  Dependencies are built before CodeQL starts tracing, then only Kiln and Taw are rebuilt under it, so only our
  code is analyzed.
- AGENTS.md: clang-tidy and CI rules in Verification.
- **Done when:** both jobs are green on `main`; a planted leak (`new` without `delete`) and a planted
  use-after-move are reported by clang-tidy in CI. (Locally: both caught, each by two checks.)

#### C.3 Runtime leak checks in CI (software Vulkan) · ✅ done (2026-12-10)
- **Depends on Step 4.1** (PR #5: `taw --self-test` and the VMA shutdown leak report) and on `tools/verify.sh`
  (PR #6). C.1 and C.2 have no such dependency.
- Install Mesa's software Vulkan driver (**lavapipe**, `vulkan-swrast`) and the validation layers. No virtual
  display: SDL's **offscreen** video driver supports Vulkan surfaces (F-015), so `SDL_VIDEO_DRIVER=offscreen`.
- CI job `runtime` (Debug, ASan + LSan + UBSan): `VK_DRIVER_FILES` pointing at lavapipe, then
  `tools/verify.sh --debug-only --no-tidy 3` (self test and a 3 s game run; exit code, sanitizer reports,
  `GPU memory: no leaked allocations`, zero validation messages). Validation catches undestroyed Vulkan objects.
- Upload the logs as an artifact on failure.
- **Done when:** the job is green; the planted-leak test from F-011 turns it red in CI.

#### C.4 Branch protection · ✅ done (2026-12-10, A-027)
- ✅ **Prerequisite: harden the CodeQL workflow** (done 2026-12-10, A-026) before its results can gate merges. One job ran the PR's own
  build (CMake configure, compilers, any build-time code) with a token that has `security-events: write`, so build
  code in a PR could upload or overwrite code-scanning results (raised by CodeRabbit on PR #11). Split it:
  - `codeql-build` (`contents: read` only): builds dependencies, creates the CodeQL database while building Kiln
    and Taw (`codeql database create` with the CodeQL CLI from the pinned bundle), and uploads the database as a
    short-lived artifact.
  - `codeql-analyze` (`security-events: write`, needs `codeql-build`): runs no repository code. It downloads the
    database, runs `codeql database analyze` with the `security-and-quality` suite, and uploads the SARIF with
    `github/codeql-action/upload-sarif` (pinned).
  - **Done when:** both jobs are green on a PR, the build job's token has no write scopes (check the job's
    "GITHUB_TOKEN Permissions" log section), and results still appear in code scanning.
- ✅ The user made the CI checks required on `main` with a repository ruleset (agents don't change repository
  settings): all CI and CodeQL checks, CodeRabbit excluded; no force pushes or branch deletion.
- ✅ AGENTS.md lists the required checks and the rule for renaming them; README has CI badges.

### Track X: Cross-platform development (Linux + Windows) · ✅ done (2026-12-13)
Goal: developers and agents can work on Arch Linux and Windows interchangeably. The same commands build, test
and verify on both systems, and CI keeps both green. Runs alongside the main steps, one PR per sub-step. The
Windows CI job (X.4) depends on Track C.1 (PR #8).

**State today:** X.1 (CTest verification, `verify.ps1`, LF hygiene), X.2 (Windows presets with clang-cl,
ASan-only Debug), X.3 (working conventions in AGENTS.md), X.4 (Windows build jobs in CI) and X.5
(Windows runtime job in CI, on lavapipe) are implemented. Windows runtime coverage in CI is the
lavapipe job plus the manual `tools\verify.ps1` run for real-GPU behaviour (AGENTS.md
"Cross-platform"). The engine code was already
portable (SDL3, Vulkan through volk, `std::` only; the two documented platform `#if` exceptions outside
`kiln/src/platform/` are `sanitizer_support.cpp`, F-005, and `new_delete.cpp`, A-032).

**Toolchain on Windows (approved by the user 2026-12-10):** **clang-cl** (LLVM, same major version as on Linux) with the MSVC
standard library and Windows SDK from Visual Studio Build Tools, plus **Ninja**, **CMake** and the **Vulkan SDK**
(for `glslc` and the validation layers). One compiler front end on both systems gives the same warnings and
C++23 support. MSVC's own compiler (`cl.exe`) is not a supported target in the first pass.
Linking uses `lld-link`. Runtime checking differs: ASan works with clang-cl, UBSan with clang-cl is untested (Linux
runs provide undefined-behaviour coverage until X.2 shows it works), and LeakSanitizer doesn't exist on Windows: GPU leaks are still
caught there (VMA leak check, validation layers), and host-memory leaks are caught on Linux, locally and in Linux CI (C.3).

#### X.1 Repository hygiene and cross-platform verification · ✅ done (2026-12-12)
- `.gitattributes`: `* text=auto eol=lf` (LF working trees on both systems), binary types marked `binary`.
  `.editorconfig` with the style from AGENTS.md (LF, UTF-8, 4 spaces, final newline).
- Move the checks in `tools/verify.sh` into **CTest** tests registered in CMake, so verification is
  `ctest --preset <preset>` on every OS:
  - `self-test` (`taw --self-test`) and `run` (`taw --run-for <seconds>`) get **the same checks as today, both of
    them**. The run length stays configurable with today's default: a `KILN_VERIFY_RUN_SECONDS` cache variable
    (default 5), and the wrappers keep accepting the seconds as their first argument:
    exit code 0; no sanitizer reports (`ERROR: AddressSanitizer`, `ERROR: LeakSanitizer`, `runtime error:`);
    the required clean summaries present (`GPU memory: no leaked allocations` always,
    `Vulkan validation: no errors or warnings` in Debug).
  - CTest ignores the exit code once `PASS_REGULAR_EXPRESSION` is set, so the tests run through a small driver,
    `cmake/run_check.cmake` (`cmake -P`, works on every OS), which runs the program, captures its output, and
    fails on a non-zero exit code, any forbidden pattern, or a missing required summary.
  - Tests that need a GPU and display get the CTest label `gpu`, so CI can select or skip them.
- `tools/verify.sh` and a new `tools/verify.ps1` become thin wrappers with the same steps: configure and build
  Debug and Release, then run `ctest`.
- **Done when:** `tools/verify.sh` reports the same results as today, through CTest; the planted-leak test
  (F-011) still fails it.

#### X.2 Windows build configuration · ✅ done (2026-12-13)
- `CMakePresets.json`: `windows-debug`, `windows-release`, `windows-profile` configure presets (clang-cl, Ninja,
  `condition` on `hostSystemName == Windows`), plus matching build and test presets. Linux presets unchanged.
- `cmake/KilnOptions.cmake`: tell the **compiler** (`CMAKE_CXX_COMPILER_ID`: `Clang` vs `MSVC`) apart from its
  **front end** (`CMAKE_CXX_COMPILER_FRONTEND_VARIANT`: `GNU` vs `MSVC`). clang-cl gets `/W4 /permissive- /utf-8`
  plus our clang warnings (clang-cl accepts `-W...` flags), `/WX`, `lld-link`, and `-fsanitize=address` in Debug.
  Record in HANDBOOK which sanitizers work on Windows.
- Check that nothing outside `sanitizer_support.cpp` assumes POSIX.
- README: Windows setup (Visual Studio Build Tools with "Desktop development with C++", LLVM, Ninja, CMake,
  Vulkan SDK, Git, `gh`, CodeRabbit CLI; which developer shell to use) and build/run commands for both systems.
- **Done when:** on the Windows PC, the Windows presets build Debug and Release with zero warnings, the game runs,
  and `tools/verify.ps1` passes (self test, run, validation clean, no GPU leaks). This needs the user's Windows
  machine; from Linux, agents can only check the build through CI (X.4).

#### X.3 Conventions for working on both systems · ✅ done (2026-12-13)
AGENTS.md gets a "Cross-platform" section:
- Code: no platform APIs outside `kiln/src/platform/` (SDL covers windowing, input, user paths and timing);
  `std::filesystem` for paths; no platform `#if` elsewhere without a HANDBOOK entry.
- Build and tooling: everything goes through CMake presets and CTest. Project scripts come in pairs (`.sh` and
  `.ps1`) with the same behaviour, or are CMake scripts (`cmake -P`). Prefer `cmake -E` over shell utilities in
  CMake. No hard-coded path separators, no file names that differ only in case.
- Line endings are LF in the repository.
- Verification lists the commands for both shells. A change is done when it passes verification on the OS used
  and CI is green. Windows CI coverage is phased (none until X.4, build-only until X.5): until X.5, changes to
  rendering, platform or startup code that were made on Linux must also be run on the Windows PC (and vice versa
  — CI's lavapipe job covers the Linux runtime, leak and validation checks on a software driver, but not
  hardware-specific rendering behaviour) before claiming they work there; say which systems a change was
  actually run on.
- Toolchain: the same major LLVM version on both systems; the Toolchain section of PLAN.md records Windows
  versions too.
- **Result** (HANDBOOK A-059): AGENTS.md has the "Cross-platform" section, and its Verification section
  (plus the memory-safety rules, `GAME_DESIGN.md` and README pointers) now lists both shells' commands.
  The audit behind it found the code already compliant: no POSIX/Win32 headers outside the two documented
  `#if` exceptions, paths through `std::filesystem`, no case-only filename collisions, and the script
  pairs (`verify`, `tidy`) behaviour-matched.

#### X.4 Windows CI job · ✅ done (2026-12-13)
- Add a `windows-latest` job to `.github/workflows/ci.yml`: install a pinned LLVM version (same major version as
  Linux) and a pinned Vulkan SDK, configure with the Windows presets, build Debug and Release. Cache compiler
  output like the Linux jobs (ccache with clang-cl, or sccache; check which works and record it).
- Tests labelled `gpu` are skipped on Windows CI (no GPU); the Linux runtime job (C.3) covers leak checks.
  The Windows jobs carry the same docs-only gate as the Linux jobs (A-060).
- **Done when:** `build (windows debug)` and `build (windows release)` are green on a PR, and a Windows-only
  compile error turns them red.
- **Result** (HANDBOOK A-061, F-039): `build-windows` matrix job on `windows-latest` (Server 2025 + VS2026
  for the MSVC STL/SDK), pinned SHA256-verified LLVM 23.1.7 / CMake 4.4.4 / Ninja 1.13.2 / sccache 0.21.0 /
  Vulkan SDK 1.4.363.0, sccache with PCH off (ccache cannot cache clang-cl builds, F-039). First green runs
  (2026-12-13, cold caches): debug 5m25s, release 5m39s. The two job names are to be added to `main`'s
  required checks by the maintainer (flagged in the PR).

#### X.5 Windows runtime checks in CI · ✅ done (2026-12-13)
- Run the `gpu` tests on Windows CI with a software Vulkan driver (Mesa's lavapipe builds for Windows, e.g. from
  mesa-dist-win, pinned and checksummed) so Windows rendering and startup failures turn CI red. Windows has no
  LeakSanitizer; these runs check exit code, ASan, the VMA leak check and validation messages.
- If no reliable software driver works on the runners, record that in HANDBOOK and keep the manual Windows run
  from X.3 as the rule.
- **Probe (2026-12-13, HANDBOOK F-041):** Windows lavapipe has no headless surface (both downloadable
  builds), dozen is Vulkan 1.2, SwiftShader lacks push descriptors - but lavapipe + SDL's windows driver
  (Win32 surface) passes the full Debug ctest suite locally. The `runtime (windows, lavapipe)` job
  implements that path; its first CI run answers whether hidden windows work on the runners.
- **Result** (HANDBOOK A-063, F-041): the job is green on the runners, hidden windows included. Two
  hurdles, both recorded in F-041: no headless surface on Windows Mesa builds (Win32 surface instead),
  and the loader ignoring `VK_DRIVER_FILES` under the runner's elevated steps (fixed by registering
  the ICD in `HKLM\SOFTWARE\Khronos\Vulkan\Drivers`).

### Track A: Audio · 🚧 in progress

Sound effects, starting with the marble rolling on wood (GAME_DESIGN §audio, open question 6). Prototyped offline
on 2026-12-14 and judged by ear by the user (HANDBOOK G-047): physical modal synthesis sounded
metallic ("laser"), a noise-and-grain model fitted to a reference recording sounded like a firecracker even with
its spectrum within 2 dB, and a loop with pitch, brightness and random read-head jumps sounded worse than the plain
clip. The chosen design is the simplest one: **a recorded/generated clip as a seamless loop, its volume and
playback rate following the marble's speed** (rate added after the first in-game playtest, G-048). Later sounds (peg and block impacts, goal chime, mover creaks) follow the same
pattern: a clip with minimal live manipulation, compared as 2–3 rendered variants by ear before coding.

#### A.1 Audio module and the rolling sound · 🚧 in progress (plan approved 2026-12-14; A-078)
- **Goal:** the marble makes the chosen rolling sound in the game, on Linux and Windows, with no allocation or
  lock on the audio thread and no effect on the frame loop.
- **Engine, `kiln/audio` (new module; SDL3 only, no new dependency):**
  - `kiln::AudioDevice`: RAII owner of an SDL3 audio stream (`SDL_OpenAudioDeviceStream`, 48 kHz float, with a
    callback). `SDL_INIT_AUDIO` is initialised separately from video, so a missing device doesn't stop the game.
  - `kiln::Sound`: a mono float clip, loaded with `SDL_LoadWAV` and converted with `SDL_ConvertAudioSamples`;
    loading returns `std::expected`.
  - `kiln::LoopVoice`: plays a `Sound` as a seamless loop. At load the clip's last 200 ms is blended (equal power)
    into its start; samples beyond a limit (5× the clip's RMS by default; the game's clip uses 12×, G-048) are
    soft-clipped. Its gain and playback rate targets are `std::atomic<float>`s the game writes once per tick; the
    callback smooths them per sample (≈ 15 ms), so 240 Hz updates don't zipper.
- **Fails soft:** with no audio device (CI, headless) the game logs one line and runs silent. The self test forces
  SDL's `dummy` backend with an override hint, so the device and the mixing callback run under sanitizers and on
  Windows CI without any CI change (amended in implementation: no `SDL_AUDIO_DRIVER` env var needed).
- **Game:** gain = 0.5 × (speed / 7 m/s)² and rate from 0.85× at rest to 1.1× at 7 m/s (G-049, after two in-game
  playtests: first min(1.6, speed / 3 m/s) with no rate, then a steeper gain and 0.5–1.6× rate, G-048: "too soon,
  too loud, too much pitch, sounds faster than the marble"), the gain times a fade to silence below
  0.3 m/s; 0 while airborne
  (`ground_contact()`), speed relative to the surface under the marble (a mover it rides doesn't count). The game has
  no pause yet; muting on pause comes with it. The clip is `game/assets/audio/rolling.wav` (48 kHz mono 16-bit,
  ≈ 0.9 MB), copied next to the executable by CMake the way level files are.
- **Licence:** the clip is generated with ElevenLabs on the free plan: non-commercial, attribution required. A
  placeholder: credit it in README.md, record it in HANDBOOK.md, and replace it (paid-plan regeneration or our own
  recording) before any release.
- **Tests:** self tests for the loop seam (no discontinuity across the wrap), the gain mapping (still, rolling,
  airborne) and the no-device path, none needing a device.
- **Files:** `kiln/include/kiln/audio/{audio,self_test}.hpp`, `kiln/src/audio/{audio,self_test}.cpp`, Kiln's CMake,
  `game/src/{sounds.hpp,taw_game.*,main.cpp,self_test.cpp}`, `game/CMakeLists.txt`, `game/assets/audio/rolling.wav`,
  `.gitattributes`, README.md, HANDBOOK.md, GAME_DESIGN.md (open question 6).
- **Done when:** `tools/verify.sh` and CI are green; the user hears the rolling sound in the game on Linux; it runs on
  the Windows machine with real audio output; no sanitizer, leak or validation reports.

#### A.2 Impact sounds · 🚧 in progress (plan approved 2026-12-14; A-079)
- **Goal:** a knock when the marble hits something hard enough: a block, a peg, a spinner, or the floor after a
  jump. Above a minimum impact speed it plays, louder for harder impacts. Two clips from the user (ElevenLabs free
  plan): "Deep heavy wood" for wood (1.0 s) and "Short dry heavy..." for the steel pegs (0.4 s; added during the
  step), their leading silence (0.19 s and 0.07 s) trimmed in the assets so the knock starts at once, and leveled to
  the same peak so the impact speed alone sets the volume.
- **Detecting impacts in the game, from the marble's velocity** (no Kiln physics change): each tick, the change of
  the marble's velocity over the step, less what gravity and the player's push account for. Rolling, flying and
  riding a mover change it by a few cm/s per tick; an impact changes it at once by (1 + restitution) × the closing
  speed (a 2 m/s bump into a block ≈ 2.6 m/s, landing from a 0.3 m drop ≈ 3 m/s). Above kImpactMinDelta (≈ 0.8 m/s,
  tuned by ear) it triggers, at most once per ≈ 80 ms (Jolt may spread one impact over two steps). It covers every
  surface and moving pieces alike. **Which surface:** at the impact the game checks whether the marble is against
  a peg (its centre within 5 cm of touching a peg's side, between its base and top): steel if so, else wood. The
  physics' deepest contact would often be the floor the marble rolls on as it hits a peg, so geometry decides; a
  contact listener in Kiln (material per contact) waits until more materials need it. Rolling fast over a ramp's edge also changes the velocity at once; if that
  knocks too often, the threshold or a check against the ground normal handles it.
- **Volume** rises with the impact speed from the threshold to a maximum at a hard hit (≈ 6 m/s); the pitch stays
  as recorded (pitch changes sounded synthetic, G-049).
- **Engine:** `AudioDevice::add_sound()` registers a clip before start(); `play(id, gain)` from the game thread
  pushes a trigger into a fixed-size lock-free single-producer queue the callback drains into a small pool of
  one-shot voices (4; the oldest is cut short, with a 5 ms fade, when all are busy). No locks or allocations on
  either side.
- **Tests:** the queue (order, full queue drops), a one-shot plays once and goes silent, the pool's voice stealing,
  and the game's impact detection on synthetic velocities (rolling, flying, a bump, a landing, a double step).

### Later (not in the first pass)
- Bloom, SSAO or baked AO, fake caustics under the marble, MSAA or TAA.
- Metal reflecting metal (HANDBOOK A-062): pegs draw after the scene capture they sample, so a peg never mirrors
  another peg. Would need a second reflective pass or capture; only worth it if dense peg fields look wrong.
- Per-occluder sun transmittance (array layers, one per SunOccluder): the shared map lets glass spheres that overlap as
  seen from the sun filter each other's light (HANDBOOK A-044). Only matters with several marbles.
- On-screen HUD (timer), Dear ImGui debug panel (physics params, seeds, lighting params).
- Wood grain aliasing at grazing angles: promoted to Step 10.2j (2026-12-15). The `fwidth` fade exists (G-006)
  but residual moiré remains at shallow angles.
- Cheaper wood grain (HANDBOOK G-006): the procedural pattern roughly doubles the scene pass at 720p. Options: fewer
  noise octaves where the pattern is faded anyway, a baked 3D grain texture, or deriving the fibres from the rings'
  noise. Measure with a pinned GPU clock first.
- Seeded level generation (a generator producing level pieces) and level hot reload. (Multiple levels,
  checkpoints and rails moved to Step 10.)
- Gamepad, mouse camera (audio moved to Track A); a follow camera that turns with the course
  (auto-yaw, Step 9 keeps the yaw fixed per level).
- macOS via MoltenVK (Windows is Track X).
- Fullscreen window (`F11` / `Alt+Enter` toggle, `--fullscreen` start; borderless via SDL, A-069): ✅ done
  (2026-12-13). Exclusive mode-setting fullscreen is not used; if tearing or presentation behaviour ever
  demands it, `SDL_SetWindowFullscreenMode` is the place.

## Toolchain (checked 2026-12-10)

All current: GCC 16.2, clang/lld 23.1, CMake 4.5, Ninja 1.13, shaderc/glslc 2026.4, SPIRV-Tools 1.4.363,
Vulkan loader/headers/validation layers 1.4.363, Mesa RADV 26.3, SDL3 3.4.22, gdb 18.1, RenderDoc 1.46, ccache 4.14.

On Windows (checked 2026-12-13): clang-cl/lld-link/clang-tidy 23.1.7 (LLVM), Ninja 1.13.2, CMake 4.4.4,
Vulkan SDK 1.4.363.0 (glslc shaderc 2026.4, validation layers 1.4.363), Visual Studio 2026 with MSVC
14.52.37025 STL and Windows SDK (for clang-cl), Git + GitHub CLI 2.106. The LLVM installer does not add
`C:\Program Files\LLVM\bin` to `PATH`; the Vulkan SDK installer sets `VULKAN_SDK` (machine).
