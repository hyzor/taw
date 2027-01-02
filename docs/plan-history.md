# Taw — Plan history (completed steps)

Steps and tracks that are done, moved verbatim out of [PLAN.md](PLAN.md) (first on 2026-12-15, A-083; Step 10's
done sub-steps and Tracks C.5–C.7 on 2026-12-19; Steps 11 to 14, 16.1 and Track A's by 2026-12-24) so the live plan stays short enough to read at the start of a
session. Read it only when you need a done step's spec. Nothing
here changes any more except corrections; decisions and findings behind these steps are
in [HANDBOOK.md](HANDBOOK.md).

## Completed steps and tracks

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

### Step 10: More levels and new pieces (completed sub-steps)
Moved verbatim out of PLAN.md on 2026-12-19. Step 10 itself is still open in PLAN.md; 10.3 is kept here as
specified and built, though its Windows real-GPU runs (10.3b–d) are still open there.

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

#### 10.2 Moving platforms and obstacles · ✅ done (2026-12-18; plan reviewed 2026-12-12, PR #48; last piece 10.2e, PR #97)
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

**10.2g Dynamic reflection probe for metal** · ✅ done (2026-12-16; slices 1-3 merged #75/#78/#81; playtested
G-043 to G-048, the later fixes accepted with the look on 2026-12-16; default 256² every 3rd frame, 0.43–0.50 ms
in Release against the 0.5 ms budget, F-052; the Windows real-GPU run is still to do, as for 10.2k; plan reviewed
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
  3. Game integration and tuning: ✅ done (2026-12-16, merged #81, A-075, F-052). Marble anchor + spring (16/8
     stiffness, stiffer than the follow camera's 10/4 so the anchor-to-marble distance holds at speed),
     cadence every 3rd frame at 256² (Taw's `ReflectionProbeDesc::capture_interval_frames`, F-052; every frame
     until then), forced recaptures on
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
- **Open questions for the user:** face size/cadence default (decided 2026-12-16: 256² every 3rd frame, F-052);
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

**10.2h Blue sky and clouds (visible sky)** · ✅ done (2026-12-16: drift accepted in motion by the user; implemented 2026-12-14, merged #79;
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
  user accepted the look from low, side and up views; drift speed accepted in motion on 2026-12-16.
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

**10.2i Benchmark scene and `--benchmark` mode** · ✅ done (2026-12-16; user request 2026-12-14, plan approved the same
day: "a foundation of consistent and comprehensive performance/visual tests"; programmable views make each run
one-shot and consistent. Slice 1, the runner, merged #83; slice 2, screenshots (per view, any pose, F12),
merged #85, F12 checked by the user; A-080, A-082; its screenshot writes counted as one-off allocations, A-088)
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

**10.2k Temporal anti-aliasing (TAA)** · ✅ done (2026-12-16; user request 2026-12-15, pulled ahead of 10.2e; promoted
from Later's "MSAA or TAA"). Slice 1 merged 2026-12-15 (#88, result below); first slice-2 playtest done (G-051);
slice 3 merged 2026-12-16 (#91) and playtested (G-053). Windows real-GPU run still to do (AGENTS.md).

Goal: the jagged, crawling edges — above all the dotted seam lines between planks — stop crawling in motion
and read as continuous edges, without softening the resolved wood grain 10.2j just fixed, and at a measured
cost the 780M budget accepts. One engine slice, then a playtest-tuning round; object-motion velocity is
contingent (below), not committed scope.

**Diagnosis (2026-12-15, zoomed crop of the overview benchmark view):** a plank seam is two 15 mm bevels
(`kPlankBevel`, level.cpp) meeting in a shallow groove. At follow distance the groove is sub-pixel, so a
pixel either catches the bevel or the flat top and the seam renders as a dotted line that crawls as the
camera moves — geometric coverage aliasing, exactly G-050's leftover. The scene has no AA at all: HDR color
and depth are single-sample (`create_targets()`), every pipeline is created with
`VK_SAMPLE_COUNT_1_BIT` (pipeline.cpp), and the tonemapper fetches texels 1:1. MSAA would fix the groove
(static coverage), but in this renderer it also has to resolve through the two mid-frame scene captures
(color + depth copies for SSR/glass, scene_color.cpp) and split the lit pipelines between the main view and
the 1-sample reflection-probe faces. The user chose TAA over MSAA, render-scale SSAA and an SMAA post pass
(2026-12-15): TAA needs no multisample plumbing or device support, also temporally filters specular/SSR
sparkle, and leaves the capture/probe paths untouched. MSAA stays in Later as the fallback if TAA's
ghosting loses the playtest.
Assumption: the `--samples` flag is the temporal sample count, 1..16 (1 = TAA off, the A/B baseline;
default 4, i.e. history weight 0.75 — the strength the user picked, mapped to accumulation length).

**Approach — slice 1, TAA core (Kiln + game wiring, one PR).** The starter as planned; where the implementation
differs, the item says *superseded* and the slice 1 result and HANDBOOK A-085/G-051 give what was built.
1. *Jitter:* `Camera` projection gains a sub-pixel offset (*superseded:* built as a clip-space shear
   `J * P` in `apply_temporal_jitter()`, A-085 — an `m[3]` offset would shrink with distance) and the
   frame data inverts the jittered matrix, so `inverse_view_projection` stays exact. The game (taw_game.cpp)
   advances a Halton (2,3) sequence once per *rendered* frame, resets it with the history (below), and puts the
   previous frame's `view_projection` in a new `FrameData::previous_view_projection` (*superseded:* the previous
   frame's *unjittered* matrix with this frame's jitter applied, so a camera at rest reprojects onto itself,
   A-085) (mirrored in
   `frame_data.glsl`, static_assert updated; default = current VP, so existing callers/tests get zero
   camera motion). Shadows (own matrix) and probe faces (own matrices) are unjittered.
2. *History:* the renderer owns two ping-ponged R16G16B16A16 history images at swapchain size (created with
   the other targets, recreated on resize; only when `taa_samples > 1`). `RendererDesc::taa_samples`
   (default 4, clamped 1..16) selects the history weight `1 - 1/N`; 1 skips the pass entirely and tonemaps
   the HDR target as today. `Renderer::reset_temporal_history()` marks the next resolve history-invalid
   (output = current frame); the game calls it on respawn/teleport, view changes (`show_view`), marble
   look change and level load, and `recreate_swapchain()` resets it too. History validity is renderer
   state, not FrameData: frames in flight share the targets as they already share HDR/depth.
3. *Resolve pass* (new `kiln/render/temporal_resolve.{hpp,cpp}` + `kiln/shaders/taa_resolve.frag`, the
   sky_draw/scene_color sharing pattern so self tests exercise the production path): a fullscreen triangle
   after `end_scene()`, before the tonemap barriers. Inputs by push descriptor: current HDR (`texelFetch`),
   current depth (`texelFetch` on the depth attachment in depth-read-only layout after end_scene), history
   (bilinear). Reprojection is camera-motion only: reconstruct the world point from depth via
   `inverse_view_projection` (sky depth 0 → the ray at the distance cap `view_depth` already uses), project
   with `previous_view_projection`; prev UV off-screen or behind the previous camera → history weight 0.
   The history sample is clipped to the current frame's 3×3 neighborhood (*superseded:* mean ± 1σ inside
   min/max, G-051, instead of min/max expanded by σ), the standard TAA neighborhood clip that rejects disocclusion and object-motion
   ghosts; output = `mix(current, clipped_history, weight)`, written to the other history image. Its cost
   is timed inside the existing `tonemap` pass (no new pass name: PERF rows keep their shape, and the delta
   reads as the resolve cost). The tonemapper then samples the history image just written (binding 0
   switches images; with TAA off it still samples HDR). Screenshots copy the swapchain as today: benchmark
   views are held for seconds before capture (Benchmark::Capture), so the capture is converged — verify
   this in the before/after shots rather than assuming it.
4. *Game CLI:* `--samples <1..16>` parsed in main.cpp into the desc (the `--probe-size` precedent:
   compared without a rebuild), invalid values rejected with the usage line; README updated.

**Slice 2, playtest tuning (user, in motion):** rolling marble at follow distance, the spinner station,
movers, fly camera, and the cloud sea (the sky animates by `time` with no velocity — the neighborhood clip
is its only defence). Tune the weight curve and clip expansion against ghosting vs remaining crawl;
`--samples 1/2/4/8/16` is the comparison set. A tuning-only change is a small follow-up PR; recorded in
HANDBOOK either way.

**Slice 3, object motion vectors** · ✅ done (2026-12-16, #91; playtest G-053; plan reviewed in #89; user
decision 2026-12-15 after G-051: per-object motion vectors, not marble-only; "the problem is fast-moving objects,
so optimize for that"). *As built* (HANDBOOK A-086): the current model is pushed as a full `mat4` (not `mat3x4`
rows) so the pass's depth equals the scene's (`invariant gl_Position` in both vertex shaders, plus a 1-unit
bias); the (b)/(c) footprint counts only texels the bilinear fetch weights; the pass is skipped whenever *this*
frame has no dynamic draw (each image is read only under its own frame's flag); the motion images are passed
to the resolve as pointers, null for a frame that drew none; and the image is cleared to all zeros with identity
0 meaning "no object" instead of a b < 0 sentinel (F-051: the −1 clear cost three times as much). *Cost
(780M, 2026-12-16, PERF.md):* the pass plus the motion-aware resolve add +0.046–0.053 ms per benchmark view
over a same-build baseline with the pass call disabled (the `tonemap`
column), within the ~0.1 ms target; the marble rolling in play is not measured yet.

*Why slice 1 ghosts:* the follow camera moves with the marble, so camera-only reprojection fetches, for each
marble pixel, the wood that was behind it; behind the marble (the trailing edge) it fetches the marble that
used to cover the wood. The glass shows wood through it, so the neighbourhood clip can't tell them apart.
Movers and the spinner arm have the same error, less visible because they are opaque and slower.

*Shape — motion only on dynamic objects:* a small velocity pass after the scene re-draws only the *dynamic*
draws (the ones the game moves: marble, movers, spinner arm; typically 1–10) into a screen-size velocity
image. Everything static keeps the camera reprojection from slice 1. So no change to the lit pipelines,
materials, scene captures, probe faces or shadow pass (the second color attachment an in-scene MRT approach
would need), and a level with no dynamic draws on screen this frame or the last skips the pass and its reads.

1. *Dynamic draws and previous models (Kiln, scene + scene_draws):* `MeshRenderer` and `MeshDraw` gain
   `dynamic` (default false: static geometry, probe, shadow and test draws are unaffected; the game sets it
   on the entities it moves) and `MeshDraw` gains `previous_model` and its source renderer's index
   (`renderer_index`, filled by `append_mesh_draws`; the velocity pass writes it to the alpha channel for
   (c) below). A new `MotionHistory` (scene_draws.hpp)
   keeps the last *rendered* model per mesh-renderer index (interpolated, as drawn; not the tick transform):
   `append_mesh_draws(scene, alpha, draws, &history)` fills `previous_model` from it and stages the new
   models; `history.commit()` makes them the previous ones and is called only after the frame was actually
   submitted (`end_frame()` without `failed()`), so a frame that never rendered can't become "previous".
   `history.reset()` snaps all to current; the game calls it with the existing TAA reset (`taa_reset_`:
   level load, respawn, view change, fly toggle), so teleports never produce a streak. Fixed capacity after
   load (resized in `load()`), no per-frame allocation.
2. *Velocity pass (new `kiln/render/motion_vectors.{hpp,cpp}`, `kiln/shaders/motion.vert` + `motion.frag`,
   the sky_draw/temporal_resolve sharing pattern so self tests run the production recording):
   `Renderer::draw_motion_vectors(frame, draws)` after `end_scene()`, recording every `dynamic` draw, moving
   or not. Target R16G16B16A16_SFLOAT: rg = the motion (below), b = the object's *own* motion in pixels (its motion
   minus the motion the camera alone gives that surface point, both computed in `motion.frag`; 0 for a
   still object under any camera motion, parallax included), cleared to a sentinel (b < 0) meaning "no
   dynamic object here"; a = the draw's `renderer_index` + 1, identifying the object for (c) below (0 when
   cleared; renderer counts are far below FP16's exact-integer range, and indices are stable within a load,
   which resets the history anyway). The scene depth is
   attached with test GREATER_OR_EQUAL *and write*: only the visible part of each dynamic object is written
   (a mover behind a static peg is not), and where two overlap the nearer one wins (the glass marble writes
   no depth in the scene pass, so it passes where it is in front of the floor, exactly where it is visible,
   and then occludes a mover behind it). Nothing after this pass reads the scene depth but the resolve, and
   for these pixels the object motion replaces the depth-based reprojection. Back-face culling with a
   normal/mirrored pipeline pair, as the lit pipelines, so a spinning arm's far side doesn't overwrite its
   near side. Push constants `{frame_data, model rows (mat3x4), previous model rows (mat3x4),
   renderer_index}` — still within the guaranteed 128 (affine transforms; no storage buffer). `motion.vert` passes the vertex's world
   position under the current model and under `previous_model` (two `vec3` varyings, the `mesh_vertex.glsl`
   pattern); `motion.frag` projects per fragment and forms the motion there: rg = this pixel's uv minus its
   previous uv, the previous position projected with `previous_view_projection` (which carries this frame's
   jitter, A-085), and b's camera-only term likewise projects the current-model point. Projecting in the
   fragment shader is load-bearing: interpolating already-projected (NDC) motions between vertices is not the
   motion of the interpolated point when vertex depths differ (perspective division is nonlinear — across a
   triangle spanning very different depths the interpolated motion is pixels away from the projected one at
   interior fragments, and exact at flat depth, so a flat test quad would not catch it). A still object under a
   still camera gives 0, a still one under a moving camera the same motion the slice-1 camera path computes.
   Where the previous projected position is not valid (previous clip w ≤ 0 or nearer than the near plane, as
   slice 1 tests for the camera path; e.g. a surface entering from behind the fly camera), a second sentinel
   "dynamic, no valid history" (another negative b) is written instead of a motion, so the resolve rejects it
   rather than trusting an in-range uv. Two velocity images ping-pong with the history (created with
   the history images, only when TAA is on): the previous frame's image is its *visible* dynamic coverage.
3. *Resolve (taa_resolve.frag):* bindings 3 and 4 = this frame's and the previous frame's velocity.
   (a) Where the pixel shows a dynamic object (velocity not the sentinel), `previous_uv = uv − motion`;
   elsewhere the slice-1 camera reprojection. *No dilation* (taking a neighbour's motion): a background pixel
   ahead of a moving object would borrow the object's motion and fetch the wrong background (a blur ahead of
   it), and behind it a just-exposed pixel would fetch the object; the object's anti-aliased rim is left to
   the neighbourhood clip. (b) *Disocclusion:* a pixel that shows no dynamic object now, but whose
   camera-reprojected history did, was covered by that object last frame and now is not: its history is
   rejected (weight 0). Three details make this exact enough: the coverage lookup is shifted by the jitter
   difference (the previous velocity image was rasterized with the previous frame's jitter; `FrameData` gains
   a `jitter` vec4, this frame's and the previous frame's NDC offsets); it reads the history's whole bilinear
   footprint (one `textureGather` of b over the 2×2 texels the history fetch blends), so a dynamic texel
   can't leak in through filtering; and a previous texel counts only if its object *itself* moved (b above
   about a pixel) or it holds the invalid-projection sentinel (its motion unknown: treated as moving), so the silhouette of a still object, rasterized with a different jitter each frame and
   shifted by parallax when the camera translates, never costs its neighbours their history. *Accepted limits* (judged in the playtest, not designed around): on the
   first frame an object moves, its previous texels carry the still object's motion (≈ the background's),
   so that one frame (one *rendered* frame — about 16.7 ms at a 60 Hz cap, the fallback when the display
   refresh is unknown and less at a higher-refresh cap, more after a stall; 240 Hz is the simulation tick
   rate, not the frame interval) relies on the
   neighbourhood clip; and motion below the threshold is never rejected, a sub-pixel-per-rendered-frame trail
   the clip handles. The threshold (0.5–1 px) trades those
   against the still object's anti-aliased rim and is a slice-2-style tuning value. (c) *Revealed dynamic
   behind dynamic:* (b) cannot see a dynamic object uncovered by another dynamic one — the pixel is dynamic
   now, so it takes path (a), and its `previous_uv` can land on the foreground object's previous texels (a
   mover vacating a still object's pixels, a moving object emerging from behind a still one, two objects
   crossing at equal speed in opposite directions). The dynamic path therefore makes the same jitter-shifted
   previous-velocity reading at `previous_uv` (the (b) gather) and compares identity, not motion: if a
   footprint texel there has a ≠ 0 and ≠ this pixel's a, the history sample is that other object, not this
   surface, and is rejected. Motion cannot decide this — a still foreground has b = 0, and equal speeds in
   opposite directions share one b — which is why the velocity pass writes the renderer identity into a. The
   same object passes whatever its motion, including its first frame of movement and a previous texel holding
   its own invalid-projection sentinel. A footprint texel with a = 0 (background, or a static occluder, which
   writes no velocity) does not reject: that is the accepted limit in *Out of scope* below, left to the
   clip. The trail behind the marble resolves to the current frame instead of the marble. Because still dynamic objects are drawn too, the
   coverage exists from the frame after a motion starts (the first frame is the limit above); because the coverage is depth-tested, a static peg
   in front of a moving object keeps its history. Push constants gain flags "dynamic draws this frame / last
   frame", and each velocity read is gated by its own flag: this frame's velocity only under the first, the
   previous-frame reads above (the (b) gather, (c)'s mismatch test) only under the second. The per-flag
   gating matters: when neither frame has dynamic draws `draw_motion_vectors` records nothing, so the
   previous image still holds coverage from two or more frames earlier — gated off, that stale image is never
   consulted, and motion resuming after skipped frames cannot reject or mismatch history with it. With
   neither set the resolve equals slice 1.
4. *Game:* `dynamic = true` on the marble, mover and spinner renderers; `MotionHistory` member;
   `append_mesh_draws(..., &motion_history_)`; `draw_motion_vectors()` between `end_scene()` and
   `end_frame()`; `motion_history_.commit()` after a successful `end_frame()`; reset with the TAA reset.

*Out of scope (noted, not fixed here):* the refraction *inside* the marble shows the floor moving at the
floor's speed while the marble's surface moves at the marble's; the surface motion is used (it tracks the
swirl, which rotates with the ball), and the neighbourhood clip handles the refracted floor. Reflections of the
moving marble in the pegs (SSR/probe) also stay on camera reprojection (the peg is static). A moving object
coming out from behind a static one (the marble passing behind a peg) fetches the occluder's history for its
newly visible pixels: with no previous depth to test, only the neighbourhood clip rejects it (playtest item).
The object's rim (no dilation) likewise relies on the clip; dilation is the follow-up if rims smear.

*Self tests (production recording, tolerance readback):* the velocity pass on a dynamic quad translated one
texel gives that motion inside it and the sentinel outside; a still dynamic quad under a still camera gives
0; a triangle whose vertices are at very different depths under a translating camera writes, at interior
fragments, the projection of the interpolated point (the vertices' interpolated motions are pixels away
there, so readback at such a fragment distinguishes them); a dynamic quad behind a static occluder is written
only where visible; where two overlap, the nearer
one's motion is written; a rotated mirrored model is drawn (not culled). The resolve with an object moving one
texel reads the history at the object's previous place: the shifted history holds values different from the
current frame but inside its clip box, and the output must be their exact blend (so a resolve that skipped
the history on dynamic pixels fails, and moving objects are shown to keep accumulating), static pixels still use camera reprojection, a pixel the object covered last frame and
uncovers now rejects the history (output = current) while the pixel just ahead of it keeps its own (camera)
history, the frame after a motion starts rejects the same way (the first frame is an accepted limit), and a static
occluder's pixels in front of a moving object keep their history; a still dynamic object uncovered by a
moving dynamic object vacating its pixels rejects at those pixels (output = current) while the moving
object's own pixels still accumulate, a moving dynamic object emerging from behind a stationary dynamic
object rejects likewise, and where foreground and revealed objects move at equal speed in opposite
directions the revealed pixels reject (identity in a, not b, decides); a dynamic pixel with an invalid previous
projection (behind the previous camera) rejects; a static pixel whose history footprint touches a moving
object's previous texel only through bilinear filtering rejects; around a *still* dynamic object, under
alternating jitter and under a translating camera (parallax against a distant background), the background
keeps its history; with only the this-frame flag set and stale moving coverage planted in the previous
image (as a skipped pass leaves it), neither (b) nor (c) fires; with both flags clear, the resolve output
is identical to slice 1. CPU: `MotionHistory` gives `previous_model == model` on the first frame and after
`reset()`, the last committed frame's matrix after a move, and an uncommitted (failed) frame leaves the
previous models unchanged.

*Cost (780M, `--benchmark`, same rows as slice 1):* the marble is a dynamic draw in every view, so every
row now includes the pass (the at-rest marble too: it is drawn so the first frame of a roll has coverage);
the delta to slice 1's rows is its cost at rest, and `movers`/`spinner-ramp` add moving pieces; the marble
rolling is measured from the frame stats in play. Target: the velocity clear and draws plus the two extra
resolve fetches (velocity, one gather) within ~0.1 ms at 720p over slice 1. If it is over: clear only a scissor covering the union of the
dynamic draws' screen bounds in this frame and the bounds last written *into the image being reused* (two
frames ago, kept per velocity image), so all of its old coverage returns to the sentinel, instead of a full
clear.

*Playtest (user):* fast sideways roll at follow distance (the G-051 case), movers, spinner arm, with
`--samples 4` and `8`. Done when the trail behind the marble is gone or acceptable, nothing new ghosts, the
benchmark rows are within the cost target over slice 1, verify.sh and the GCC build pass, and the cost is in PERF.md.

*Files:* `kiln/include/kiln/render/camera.hpp` + `kiln/shaders/frame_data.glsl` (`jitter`),
`kiln/include/kiln/render/mesh_draw.hpp`, `kiln/include/kiln/scene/scene.hpp` (MeshRenderer),
`scene_draws.{hpp,cpp}`, new
`motion_vectors.{hpp,cpp}` + `kiln/shaders/motion.vert`, `motion.frag`, `temporal_resolve.{hpp,cpp}`,
`taa_resolve.frag`, `renderer.{hpp,cpp}`, `kiln/CMakeLists.txt`, `self_test.cpp`, `game/src/taw_game.{hpp,cpp}`,
PLAN, HANDBOOK (A- entry for the design), PERF.md. *Branch/PR:* `step-10.2k-motion-vectors`, one PR.

**Self tests:** a `test_temporal_resolve` in kiln/src/render/self_test.cpp on the production recording
function: a hard edge rendered with a half-texel jitter between frames resolves to a blend between the two
frames' edge values (and exactly the current frame where history is invalid/off-screen); camera tests check
the jittered projection shifts a projected point by the requested texels and that the default
previous-view-projection is the identity motion. No CPU mirror of the resolve (tolerance readback, as with
other GPU tests).

**Cost and measurement:** baseline first (`--benchmark`, overview + pegs-low scene/tonemap rows), then the
same rows with TAA on; target: resolve inside ~0.5 ms at 1080p on the 780M (one fullscreen pass reading
current + depth + history, writing one image; the 780M's budget in F-043/F-047 frames is whole-frame
~4 ms, so this must stay a small slice of it). PERF.md rows for `--samples 1` (unchanged path) and default,
plus screenshots (overview, pegs-low) before/after at the same poses and a pose pair ~2 cm apart for crawl,
as in 10.2j.

**Files:** `kiln/include/kiln/render/camera.hpp`, `kiln/src/render/camera.cpp`,
`kiln/shaders/frame_data.glsl` (previous VP), new `kiln/include/kiln/render/temporal_resolve.hpp` +
`kiln/src/render/temporal_resolve.cpp` + `kiln/shaders/taa_resolve.frag`, `kiln/CMakeLists.txt` (sources +
shader), `kiln/include/kiln/render/renderer.hpp` + `kiln/src/render/renderer.cpp` (desc, history targets,
resolve recording, reset, tonemap source), `kiln/src/render/self_test.cpp`, `game/src/main.cpp`
(`--samples`), `game/src/taw_game.{hpp,cpp}` (jitter sequence, previous VP, resets), README, PLAN result,
HANDBOOK (A- entry), PERF.md.

**Done when:** the self test passes and `tools/verify.sh` passes; before/after screenshots show continuous
plank seams (no dotted groove) with close-up grain intact; the pose pair shows no crawl; the user has
playtested rolling marble, spinner and movers in motion and accepted the ghosting level (slice 2 tuning
recorded); cost recorded in PERF.md; Windows run noted per AGENTS.md (lavapipe CI exercises the pass, but
the real-GPU run is the user's machine).

**Handoff notes for the implementing agent (2026-12-15):**
- *Baseline first, from the repo root, before any code:* `./build/debug/taw --benchmark` (record the
  per-pass rows) and `./build/debug/taw --screenshots --level game/levels/benchmark.toml` (all views into
  `screenshots/benchmark/latest/`; the previous run rotates to `previous/`). Inspect the overview crop at
  4× nearest-neighbour (ImageMagick `magick` is installed) — the dotted groove is there. Rebuild after
  every code change before re-shooting; one view-run per level/root at a time (AGENTS.md).
- *Branch/PR:* `step-10.2k-temporal-aa` off current `main`, one PR for slice 1 (+ tuning fixes from slice 2
  playtest as follow-up commits under AGENTS.md's local-review rule: self-review the touched paths, GCC
  build, `coderabbit review --base main --deep --agent -c AGENTS.md` before each push; `git add` new files
  first or the review skips them). Never commit `build/` or `screenshots/`.
- *Barrier sequence for the resolve* (validate, don't guess — sync validation is on in debug): after
  `end_scene()` HDR is COLOR_ATTACHMENT_OPTIMAL and depth DEPTH_ATTACHMENT_OPTIMAL. Transition HDR →
  SHADER_READ_ONLY (attachment-output write → fragment sampled read), depth → DEPTH_STENCIL_READ_ONLY_OPTIMAL
  (late fragment tests write → fragment read), history-write → COLOR_ATTACHMENT_OPTIMAL (previous frame's
  fragment reads → attachment write); history-read stays SHADER_READ_ONLY. Create the history images
  already transitioned to SHADER_READ_ONLY (one-shot in `create_targets()`, the reflection probe's
  creation does the same) so the sampled descriptor is layout-valid even on the history-invalid first
  frame. (*Superseded:* no initialisation; on a history-invalid frame the HDR image, already readable, is
  bound as the history and not read, and the output is taken from UNDEFINED every frame, A-085.) Render the fullscreen resolve into history-write (loadOp DONT_CARE), then let `record_tonemap`
  transition that image COLOR_ATTACHMENT → SHADER_READ_ONLY exactly as it does HDR today — parameterize
  the tonemap source image instead of branching barriers. Next frame's `begin_frame()` transitions HDR and
  depth from UNDEFINED as today (contents discarded; their actual leftover layouts are don't-care there).
  Ping-pong: `history_read = history[write ^ 1]` flips per *recorded* resolve; resize (target recreation)
  and every reset restart it at index 0 with history invalid.
- *Shader starter* (tune in slice 2, don't redesign): combined `sampler2D` bindings (current: NEAREST
  sampler, read by texelFetch; depth: NEAREST; history: LINEAR/CLAMP) pushed as one push-descriptor set, and
  push constants `{uint64 frame_data, float weight, float valid}` (16 bytes, mirrors sky_draw's
  frame-data push). `px = ivec2(gl_FragCoord.xy)` (the tonemapper's convention); `uv = gl_FragCoord.xy /
  extent` (extent from a push-constant vec2 or `textureSize`). World: `h = inverse_view_projection *
  vec4(ndc, depth, 1)`; if depth > 0, `world = h.xyz / h.w`; for sky (depth 0) project the direction
  instead — `prevVP * vec4(normalize((inverse_view_projection * vec4(ndc, 0, 0)).xyz), 0)` (*superseded:*
  `(ndc, 0, 1)`, whose w is 0, A-085) — so no
  divide-by-infinity. `valid` also requires `prev_clip.w > 0` and prev UV inside [0,1]`. Neighborhood:
  3×3 texelFetch of current (clamped), per-channel min/max/mean/variance; clip box = `[min − σ, max + σ]`
  with σ the neighborhood standard deviation (*superseded:* mean ± 1σ clamped into [min, max], G-051); `out = mix(current, clamp(history, box), weight · valid)`.
  Alpha out = current alpha. `frame_data.glsl`'s existing `view_depth()` helper is in
  `scene_inputs.glsl`, not visible to a standalone frag — inline the `projection[3][2] / depth` form if
  needed rather than including `scene_inputs.glsl` (that would also declare bindings 5/6).
- *Jitter plumbing traps:* (1) the game calls `set_frame_data()` twice on the probe-capture-failure path
  (taw_game.cpp) — assign `previous_view_projection` and advance the jitter index once per rendered frame,
  not per `set_frame_data()` call, or a failed capture shifts the sequence. (2) `make_frame_data()` must
  apply jitter *before* computing `inverse_view_projection` (camera.cpp) or reconstruction lands half a
  texel off — the CPU jitter test exists to catch exactly this. (3) `Renderer::capture_reflection_probe`
  rewrites its own copy of FrameData (probe anchor); the new field rides along untouched in that buffer —
  the probe capture's face data overrides camera matrices per face and must leave
  `previous_view_projection` alone (nothing in a face reads it). (4) Benchmark/screenshot view changes go
  through `show_view()` — reset there or the first captured frames ghost (they're seconds-long holds, but
  the measurement frames right after a restart are the PERF rows).
- *Reset sites* (call `reset_temporal_history()` where `probe_force_capture_ = true` is set today):
  level load, `respawn()`, marble look change, `show_view()`. Resize resets inside the renderer.
- *CLI:* mirror `--probe-size` in main.cpp (parse, range-check 1..16, usage error) and add the field to
  the `RendererDesc` designated initializer at main.cpp — designated initializers must follow declaration
  order, so declare `taa_samples` where the initializer can keep order or reorder the initializer.
- *What not to touch:* pipelines stay 1-sample; probe faces, shadow maps and the scene captures are
  unchanged (the captures run *before* the resolve, on the jittered frame, consistently); `tonemap.frag`
  is unchanged apart from which image it is bound to.

**Slice 1 result (2026-12-15):** implemented as planned with five deliberate changes to the starter (HANDBOOK
A-085): jitter is a clip-space shear (the starter's `m[3]` offset would shrink with distance), the previous
view-projection carries this frame's jitter (a static camera reprojects onto itself), sky reprojection uses
`(ndc, 0, 1)` → direction with w 0, the blend runs on Karis-compressed colour, and no history image is
pre-initialised (the HDR image stands in when the history is invalid). Self tests cover the jitter maths and
the resolve (no history, at rest, reprojected surface and sky, clip, behind the camera); `tools/verify.sh` and
the GCC release build pass. Cost 0.17–0.20 ms at 720p (≈ 0.37–0.46 ms at 1080p, estimated), F-049; overview
crops and a 2 cm pose pair show continuous seams with no crawl and unchanged close-up grain. Next: the
slice 2 playtest in motion (`--samples 1/2/4/8/16`); not yet run on Windows or at 1080p.

**Slice 2 playtest, first round (2026-12-15, G-051):** good overall; the marble ghosts at speed, worst rolling
sideways to the camera. The clip box was tightened to the variance clip (mean ± 1σ inside min/max) and the user
accepts the result for now. Slice 3 (marble motion) is now wanted, scope to be planned: analytic sphere motion
for the marble (exact, cheap, no new target) or per-object motion vectors (also movers and the spinner).

**10.2l FIFO presentation without blocking input** · ✅ done (2026-12-19; implemented 2026-12-16, PR #94, A-090;
plan approved the same day, user decision; FIFO default, A-089): input gap under FIFO 4.20–4.26 ms in Release, as
mailbox; playtested by the user on Linux
- **Why:** A-089 makes FIFO the default to fix mailbox judder. Under FIFO, `Renderer::begin_frame()` blocks the loop
  thread: `vkWaitForFences` when the slot's last frame is still on the GPU, `vkAcquireNextImageKHR` (infinite
  timeout) when every swapchain image is queued for a vblank. The loop pumps events only before each tick, so during
  that block (up to ≈ 16.7 ms) no input is read and no tick runs; afterwards the due ticks run in a burst on the
  same input. That breaks the input rule (input sampled right before each 240 Hz tick, never delayed by pacing), and
  the frame is recorded from state ticked before the wait (found by the local CodeRabbit review of the FIFO branch).
- **Approach:** the industry pattern is "wait until the swapchain can take a frame, then read input, simulate and
  render" (DXGI's waitable swapchain, `VK_KHR_present_wait`). The portable form here: under FIFO, never block; ask
  whether a frame can start, and keep ticking until it can.
  1. **Measure first.** A new frame-stats field, the longest gap between two `pump_events()` calls in the interval
     (`input gap max N ms`), shows the problem as a number: expected ≈ 16 ms under FIFO today, ≈ 4.2 ms (one tick)
     under mailbox with cap. The same run records where the loop blocks (fence, acquire, or `vkQueuePresentKHR`, which
     Mesa's Wayland FIFO can also block in) with Tracy zones or timers around each.
  2. **Kiln renderer:** `[[nodiscard]] bool Renderer::frame_ready() noexcept`. Under FIFO only: true when the next
     slot's fence has signalled (`vkGetFenceStatus`) and an image could be acquired with a timeout of 0
     (`VK_NOT_READY`/`VK_TIMEOUT` → false). A successful acquire is kept in the slot (image index, acquire semaphore
     signalled) and `begin_frame()` uses it instead of acquiring again. Mailbox and immediate return true without
     touching anything, so their path is today's. Always true when the window is minimized, zero-sized, failed or the
     swapchain needs rebuilding, so `begin_frame()` keeps handling those as now. **Edge:** an image acquired early
     whose frame then doesn't happen (resize → rebuild, out of date, quit): the acquire semaphore is signalled with
     nothing waiting on it, which validation rejects on reuse; the slot's semaphore is recreated (or waited by an
     empty submit) before the swapchain rebuild, and the held image is released by the rebuild itself.
     If step 1 shows `vkQueuePresentKHR` blocking too, the present moves behind the same check (present only when the
     WSI won't block) or the finding goes back to the user before going further.
  3. **Kiln game loop:** the `Game` concept gains an optional `frame_ready()` (detected like render()'s bool
     return). When a frame is due but not ready, the iteration doesn't render: no `frame_interval`, no frame count, no
     `previous_render` update, so frame stats, alpha and `FrameContext::frame_dt` describe real frames only, and the
     game's `time_` and the benchmark's per-view frames aren't touched. The loop then sleeps until the next tick or a
     short poll (1 ms), whichever is first, and checks again. While waiting it keeps ticking and pumping input on the
     240 Hz schedule.
  4. **Taw:** `TawGame::frame_ready()` forwards to the renderer. `--benchmark` stays on mailbox (A-089), so its
     timing path doesn't change.
- **Tests:** a Kiln render self test drives a FIFO swapchain on its window: `frame_ready()` never blocks (each
  call under 1 ms), a frame started after `frame_ready()` returned true uses the pre-acquired image, a swapchain
  rebuild with an image held early leaves validation clean; the existing runs (`--run-for`, playground, screenshots)
  under FIFO in Debug with validation and sanitizers. Manual (user): F11, minimize/restore while rolling, drag-resize,
  pegs in fullscreen still smooth.
- **Files:** `kiln/include/kiln/render/renderer.hpp`, `kiln/src/render/renderer.cpp`, `kiln/include/kiln/core/game_loop.hpp`,
  `kiln/include/kiln/core/frame_stats.hpp`, `kiln/src/core/frame_stats.cpp`, `kiln/src/render/self_test.cpp`,
  `game/src/taw_game.{hpp,cpp}`, HANDBOOK (decision + the measured gaps), PERF.md if the frame stats show a cost.
- **Done when:** under FIFO the frame stats show `input gap max` at about one tick (≤ 5.5 ms: a tick plus the
  poll) instead of a frame, at 60 fps, with the pegs still smooth for the user; mailbox and the benchmark behave as
  before (same gap, same numbers); self tests, `tools/verify.sh` and CI green; resize, fullscreen toggle and
  minimize/restore exercised.
- **Not in this step (PLAN Later):** `VK_KHR_present_wait` (times the frame start to the actual presentation;
  driver support varies, so the non-blocking path stays as its fallback) and a render thread (main thread: events
  and ticks; render thread: recording and presenting; parallelises CPU frame work with the simulation, but needs a
  lock-free snapshot of all render state and main-thread window queries; only worth it once CPU frame work competes
  with the ticks).
- **Branch:** `fifo-present-default`, on top of A-089's FIFO default (not pushed yet): FIFO shouldn't become the
  default without this.

**10.2e Rail and banked platform** · ✅ done (2026-12-18, PR #97; playtested on Linux: the user likes the rails and
banks as tuned; plan approved the same day, user decisions: rails at any yaw, the brass strip to Later)
- **Rail** `[[rail]]` (`position` = centre of its bottom face, `length`, `height` 0.05–1.0 m (default 0.15), `width`
  0.05–1.0 m (default 0.08), `yaw` degrees (default 0: along Z; positive turns its -Z end towards -X)): one bevelled
  walnut board, box mesh + rotated box collision from the same numbers; knocks as walnut (impact sounds take every
  static walnut shape). Catches a slow marble, a fast one hops it (self tests: 1 m/s stops, 5 m/s hops 0.15 m).
- **Grain at any yaw:** rails merge into the level mesh in level space, so wood.frag's object-space grain would run
  along the level's axes. `paint_wood()` now stores (cos, sin) of the piece's yaw in the vertex uv (unused by wood
  so far), Kiln's `mesh_vertex.glsl` passes uv on (location 4), and wood.frag turns the position back before picking
  the grain axis. Pieces on the axes carry (1, 0): unchanged (HANDBOOK A-092).
- **Banked platform:** `bank` (degrees, ±45) on `[[platform]]`, a tilt about its longer axis through `position`
  (the top face's centre, so the centre line keeps its height); positive raises its +X side (along Z) or +Z side
  (along X). Planks and collision box share the rotation; bounds come from the vertices as before.
- **Playground**, behind right of the hub: a 1.2 m bridge with rails on both edges (beside the bare 1.2 m bridge),
  a yard with two angled rails (0.15 m at 45°, 0.3 m at -45°), and 15° and 25° banked lanes off the yard, low edges
  flush with it.
- **Self tests** (`test_rails_and_banks`): parsing and errors, turned shapes' bounds against their render pieces,
  bank sign and centre line, the rail's turned end and grain, and the marble: caught, hopping, turned aside by the
  angled rail, and rolling down a 20° bank at 5/7 g sin θ.
- **Files:** `game/src/level.{hpp,cpp}`, `game/src/wood.hpp`, `game/shaders/wood.frag`, `kiln/shaders/mesh_vertex.glsl`,
  `game/src/taw_game.{hpp,cpp}`, `game/src/sounds.hpp`, `game/src/self_test.cpp`, `game/levels/playground.toml`.
- **Not in this step:** rails on a banked platform (rails stand upright; tilting them is a later need if level 4
  wants a railed bank). The movers' brushed brass edge strip moved to Later (user decision 2026-12-18).

**Done when** (whole step): the playground with shuttle, lift, spinner, pegs, rails and a banked turn is
playable start to finish; a marble rides a mover without slipping or jitter; mover motion is identical across
frame rates (tick-time driven); every piece's mesh and collision agree (self tests); `tools/verify.sh` passes;
the user has playtested each PR's pieces. Level 4 (10.4) is then built from these pieces.

#### 10.3 Checkpoints, game UI and level progression · 🚧 in progress (plan reviewed 2026-12-18, PR #100)
Goal: longer, harder courses (10.4) don't punish a late fall with a full restart, and the shipped courses play as
a sequence with saved bests, chosen from an in-game menu, without command-line flags. Five PRs, each building,
running and playtested.

The title bar is the only UI today, and it is hidden in fullscreen. So UI comes before course switching (user
decisions 2026-12-18), as **two distinct systems**: a **debug menu** for us (Dear ImGui: tuning values and stats),
and the **game UI** the player sees (our own, small, in Kiln: the HUD and the menus). ImGui is the standard tool for
the first, but its immediate-mode, tool-like look fights the crafted wood-and-slate look GAME_DESIGN §8 asks of the
second; a keyboard-only game needs few widgets, and our own lets panels use the game's materials later. RmlUi
(HTML/CSS-like) was looked at for the game UI and judged heavier than a few menus need. Step 11 styles the game UI;
this step makes it work.

**10.3a Checkpoint pads and flags** · ✅ done (2026-12-19; playtested by the user)
- **Level data:** `[[checkpoint]]` with `position` (centre of the pad's top surface, on the track like `[start]`),
  up to 16 per level, in course order. Parsed with the same strictness as other pieces.
- **Look** (user direction 2026-12-18, after the first try: a cherry square read too much like the goal, and taking
  one showed nothing): goal and checkpoints are flat round pads (6 mm inlays, no collision, 1.5 m across), each with a
  flag on a 1.8 m steel pole in its middle. The goal: a walnut disc and a black-and-white checkered flag; its pole is a
  peg added to the level's pegs before it is built, so it collides, knocks and reflects as steel. A checkpoint: a
  cherry disc and a triangular pennant, **red until taken, green after** (its draw colour; `R` turns them red again);
  its pole has **no collision** (user decision: the marble rolls through it and respawns on the pad's centre), so it is
  only drawn, in steel. The **finish cue:** the goal disc flashes and settles to a steady green glow (green like a
  taken flag, user direction; an emission term in `wood.frag`, the draw's `params.w`). Pads and flags are drawn on
  their own, not merged into the level mesh, so their look can change. Flags face the level's fixed camera heading
  and sway slightly in a wind (a few degrees about the pole only, so the flag's edge stays on it; a slow swing plus a
  flutter, each flag at its own phase; `flag_sway()`, user request). Step 11's look pass may restyle them.
- **Reached** (trigger refined 2026-12-18 on user direction): the goal's test (`on_pad()`, now a sphere–cylinder
  intersection, for both). The trigger volume is the closed vertical cylinder enclosing the pad's circle and the
  flag up to the pole's top: radius kPadRadius (1.5 m diameter), height kFlagPoleHeight (1.8 m), base at the pad's
  surface. The marble triggers whenever any part of its sphere intersects that cylinder — resting on or hopping over
  the pad, touching its rim from beside it, passing through above it, touching the top cap, or hitting the pole
  anywhere (the pole lies inside the cylinder). Reaching checkpoint *i* makes it the
  respawn point only if *i* is later than the current one, so rolling back over an earlier pad doesn't move the
  respawn backwards. A `Run` holds the index; `fell()` keeps it, `restart()` clears it.
- **Respawn:** a fall puts the marble at rest on the last checkpoint reached (or the start), counts a fall, and the
  clock keeps running (as now). Movers and spinners keep moving through it: they run on their own tick counter
  (`mover_ticks_`, from game start, before the first push too), not the run clock, and only `R` resets it. `R` is a
  full restart: start pad, checkpoints cleared, clock and movers reset. The camera cuts and the probe/TAA reset as on
  any respawn.
- **Log:** "Checkpoint 2 of 3" when one is taken.
- **Playground:** a checkpoint station past the jump lanes, so a fall there shows the respawn.
- **Self tests:** parsing and errors; a marble set on a pad takes it; later-only ordering; a fall after a checkpoint
  respawns there with falls +1 and the clock unchanged; `R` clears it; pad discs match the trigger cylinder's radius
  and are not in the level mesh or its collision; `on_pad()` is a sphere–cylinder intersection (inside, side, rim,
  above, top cap and pole contact all trigger; beyond the cylinder doesn't); poles in the pads' middle, only the
  goal's colliding; flag meshes; the sway's bounds; the finish glow.
- **Files:** `game/src/level.{hpp,cpp}`, `game/src/run.{hpp,cpp}`, `game/src/taw_game.{hpp,cpp}`,
  `game/shaders/wood.frag`, `game/src/self_test.cpp`, `game/levels/playground.toml`, README, GAME_DESIGN §6/§8.
- Every level's goal gains a pole and flag, the benchmark scene's too: one more steel draw, so benchmark views that
  see the goal may measure slightly differently from before this change.
- No shipped level gets checkpoints yet: levels 1–3 are 48–63 m, and 10.4's level 4 is the first that wants them.

**10.3b Debug menu (Dear ImGui) and the UI pass** · 🚧 playtested on Linux (2026-12-19); the run on the Windows machine's real GPU is still open
- **Result:** Dear ImGui v1.93.1 (`kiln_imgui`, A-094); `kiln::DebugUi` and `Renderer::end_frame()` overlays; `F1`
  and `--debug-menu` toggle/build `game/src/debug_panel.{hpp,cpp}` (frame stats, marble state, seed, checkpoint,
  live marble/camera/sound tuning, not saved). Self tests cover create/destroy, open/closed overlays and a swapchain
  rebuild with the panel open; the steady-state loop stays allocation-free closed. Overlay GPU time 0.022 ms at
  1280×720 Debug in `PERF.md`.
- **Dependency:** Dear ImGui, pinned release tag, `SYSTEM`, only its core plus the SDL3 and Vulkan backends, built
  with volk (`IMGUI_IMPL_VULKAN_USE_VOLK`) and dynamic rendering. HANDBOOK entry (why, and that it is debug UI only).
- **UI pass in the renderer:** `end_frame()` gains an overlay stage drawn into the swapchain image after tonemapping
  and before present (not tonemapped, TAA-resolved or reprojected), with its own GPU timestamp in the frame stats.
  10.3c's game UI draws in the same stage, the debug menu on top.
- **Kiln `debug_ui` module** (`kiln/include/kiln/debug_ui/`, `kiln/src/debug_ui/`): `kiln::DebugUi`, a RAII owner of
  the ImGui context and both backends (its own descriptor pool, released before the device). The event pump forwards
  SDL events to it while it is open, so mouse and keyboard work in it; while it has focus the game doesn't see the
  keys. Kiln's public header doesn't include imgui.h; the game includes ImGui to build its panel.
- **Taw's panel**, toggled by `F1` (Debug and Release; off by default and when a benchmark or screenshot run starts):
  frame stats (fps, CPU and GPU pass times, input gap), the marble's speed and position, the marble seed, and live
  tuning of values that are plain numbers today (push force, rolling resistance, camera framing, sound gains).
  Changes are not saved: a value worth keeping goes into the code by hand, as now. Its scale follows the window
  height, so it is readable in fullscreen at 4K.
- **Cost:** nothing when closed (no ImGui frame is built or drawn); when open, GPU time recorded once in PERF.md.
  The steady-state frame stays allocation-free with it closed (allocation tracker).
- **Self tests:** DebugUi creates and destroys cleanly (validation, VMA leak check), a frame with the panel open
  draws and presents, a swapchain resize with it open.
- **Files:** `cmake/KilnDependencies.cmake`, `kiln/CMakeLists.txt`, `kiln/{include/kiln,src}/debug_ui/`,
  `kiln/{include/kiln,src}/render/renderer.*` (overlay stage), `kiln/src/platform/events.cpp` (event forwarding),
  `game/src/debug_panel.{hpp,cpp}` (new), `game/src/taw_game.{hpp,cpp}`, `game/CMakeLists.txt`, README (F1),
  HANDBOOK (dependency).

**10.3c Game UI and the HUD (our own)** · 🚧 playtested on Linux (2026-12-19); the run on the Windows machine's real GPU is still open
- **Result:** Kiln `ui` module (`kiln::Ui`) with stb_truetype (pinned, A-095) and the shipped Fira Sans Regular
  (SIL OFL 1.1, `game/assets/fonts/` with its licence). Hud in `game/src/hud.{hpp,cpp}`: top-left panel with the
  course name and the run's time (tenths) and falls, on finish "Finished in … · R to retry"; `H` toggles it for clean
  F12 shots; always hidden in benchmark and screenshot runs. Overlay order is HUD first, debug panel on top. The
  widgets the menus need (panel, label, vertical list) arrive with 10.3d's menu, which is their first user. Self
  tests cover the atlas build and measuring, batch overflow, HUD frame pixels (dark panel and text top-left, centre
  clear) and a swapchain rebuild; overlay GPU time measured in `PERF.md`.
- **Text:** a free (SIL OFL) sans-serif TTF in `game/assets/fonts/` with its licence, rasterised at load into a
  font atlas with **stb_truetype** (single header; ImGui vendors a copy, but Kiln takes it as its own pinned
  dependency rather than reaching into ImGui's tree; HANDBOOK entry). The atlas is rebuilt when the window height
  changes, so text is crisp at any resolution; never per frame.
- **Kiln `ui` module** (`kiln/include/kiln/ui/`, `kiln/src/ui/`): a batch of screen-space quads (solid or atlas
  glyphs, colour and alpha) in a persistently mapped per-frame buffer of fixed capacity, drawn in one pipeline and
  one draw in the overlay stage. API: `text(...)` (with measuring and alignment), `panel(x, y, width, height, colour)`. Positions
  in a resolution-independent unit (1 = 1/1080 of the height), so layout is the same at 720p and 4K.
- **Widgets in the game** (as built: in 10.3d's `game/src/menu.cpp`, their first user, not `game/src/ui/`): what the menus need and no more, a panel, a label and a vertical list
  with a selected row driven by up/down/Enter/Esc. Keyboard only, like the rest of the game; mouse later with the
  menu's look (Step 11).
- **HUD** (top left, small, on a semi-transparent dark panel): course name, time (tenths), falls; on finish
  "Finished in 41.23 s · 1 fall · R to retry". Nothing over the middle of the screen (GAME_DESIGN §8). The title bar
  keeps its text for windowed play and logs.
- **Hidden** in `--benchmark`, `--screenshots` and `--screenshot` runs (images are captured as presented), and
  toggled by `H` for clean F12 shots.
- **Cost:** no heap allocations in the steady-state frame (fixed quad buffer; text formatted into fixed buffers);
  GPU time of the overlay with the HUD in PERF.md; benchmark numbers unchanged with it hidden.
- **Self tests:** atlas build from the shipped font; text measuring (the width of a known string; no wrapping yet);
  quad batch overflow drops quads with one warning instead of writing past the buffer; a frame with HUD text draws,
  presents and survives a resize (validation, VMA leak check); the HUD text formatting (pure function, as
  `format_run_title`). A screenshot of the HUD in fullscreen-sized and 720p windows, looked at.
- **Files:** `cmake/KilnDependencies.cmake` (stb), `kiln/CMakeLists.txt`, `kiln/{include/kiln,src}/ui/`,
  `kiln/shaders/ui.{vert,frag}`, `kiln/src/render/renderer.cpp`, `game/src/ui/` (new), `game/src/hud.{hpp,cpp}`
  (new), `game/src/taw_game.{hpp,cpp}`, `game/CMakeLists.txt`, `game/assets/fonts/`, README (keys, font credit),
  HANDBOOK (dependency).

**10.3d Course menu and switching courses in-process** · 🚧 playtested on Linux (2026-12-19); the run on the Windows machine's real GPU is still open
- **Result:** `game/src/courses.hpp` (the three shipped courses), `game/src/menu.{hpp,cpp}` (centred panel: Resume,
  courses with the current one marked "playing", Restart course, Quit; up/down wraps, Enter chooses, Esc resumes).
  `Esc` opens the menu instead of quitting (view runs still quit on `Esc`); while open the game is paused (no physics,
  movers or clock; rolling muted). Finishing a course offers "Enter: next course" in the HUD and loads it. Switching
  follows the prepare-before-teardown order with restore-on-failure (A-096) through the extracted
  `prepare_course()`/`build_course_scene()`/`rebuild_course()`; `Scene::clear()` added to Kiln with a self test.
  Self tests load every course in turn twice in one process (validation/leak clean), a failed prepare keeps the current
  course, and the open menu pauses clock and movers. Menu screenshot looked at (temporary forced open, reverted).
- **Course list** in one place, `game/src/courses.hpp`: the shipped courses in order (`level1.toml`,
  `level2.toml`, `level3.toml`); names come from the level files. Playground and benchmark are not courses.
- **Menu** (a centred panel of 10.3c's widgets; arrows, Enter and Esc): `Esc` opens it instead of quitting (Quit
  moves into it; benchmark and screenshot runs still quit on `Esc`). Entries: Resume, the course list (current one
  marked), Restart course, Quit. While it is open the game is **paused**: no ticks of physics, movers or clock,
  rolling sound muted (A.1's "muting on pause comes with it"); input to the marble ignored. `Esc` again resumes.
  The game starts with the menu closed on course 1, as today.
- **Finish:** the HUD's finish line adds "Enter: next course"; `Enter` loads the next one (after the last: the menu).
- **Switching** without restarting the process: `TawGame::change_course(i)` waits for the GPU
  (`vkDeviceWaitIdle`), forgets the level's meshes (`MeshPool::reset()` exists for this, then the marble's mesh is
  re-added), clears the scene's entities, recreates the physics world (`physics_` is already an optional), clears
  movers, spinners and pegs, and loads the new level through the same `load_level_scene()` as start-up. Materials,
  pipelines, environment, UI and audio device stay. The probe recaptures and TAA history resets as on a cut;
  one-shot sounds stop. **Order, so a bad level never leaves the game without a course:** the new file is parsed
  and built on the CPU (`load_level()`, `build_level()`) before anything is torn down; a file that fails there logs
  the error, shows it in the menu and keeps the current course untouched. The steps after teardown can still fail
  (mesh upload out of GPU memory, a physics body Jolt rejects); then the previous course, already parsed once, is
  loaded back the same way, and only if that fails too does the game log the error and quit with exit 1.
- **Self tests:** loading every course in turn in one process twice (validation and VMA leak check clean: this is
  the resource path the AGENTS.md rule says must be exercised); a failing level keeps the current one; pause stops
  the clock and movers (a run's time and mover poses unchanged across paused ticks).
- **Files:** `game/src/courses.hpp`, `game/src/menu.{hpp,cpp}` (new), `game/src/taw_game.{hpp,cpp}`,
  `game/src/main.cpp`, `game/src/self_test.cpp`, Kiln only if the scene or physics world lacks a clear/recreate
  path (checked first; then a small engine addition with its own self test), README (keys).

**10.3e Saved progress: bests and unlocks** · ✅ done (2026-12-19; playtested by the user)
- **Result:** `game/src/progress.{hpp,cpp}`: `progress.toml` in the preference directory (beside the pipeline cache),
  written atomically on each finish (the finishing tick) and whenever a shipped course is entered; an unparsable file
  is renamed `.bad` with one warning and play starts fresh. Best is time, then falls. The menu greys locked courses
  (unselectable, selection skips them) and shows each best; the game starts on the last course played when unlocked
  (`--level`/`--playground`/view runs start where they say). The HUD shows "Best …" under the clock, with "New best"
  on the finish that set it. Self tests cover the round trip, best comparisons, unlocks, corrupt-file recovery and a
  missing directory, all in a temp directory.
- **File:** `progress.toml` in the preference directory (`kiln::pref_path("Taw")`, beside the pipeline cache),
  written with toml++ (already a dependency, A-045): per course id (the level file's stem) `finished`, `best_seconds`
  and `best_falls`, plus the last course played. Human-readable on purpose.
- **Best** is time, then falls (GAME_DESIGN §9): a finish replaces the best when its time is lower, or equal and
  with fewer falls. Falls are already in the time (the clock runs through them).
- **Unlocks:** course 1 always; course *n* once course *n−1* is finished. The menu shows locked courses greyed out
  and unselectable, and each course's best time and falls. The game starts on the last course played (course 1 the
  first time); `--level` and `--playground` still start where they say.
- **HUD** shows the course's best under the clock; on a finish that beats it, "New best". (Superseded by 10.3f:
  the best and "New record!" are on the finish card.)
- **Writing:** on each finish, on the tick that finishes, and when a shipped course is entered (so the last course
  played is right even without a finish); a few hundred bytes, never in the steady-state loop. Write
  a temporary file and rename it over the old, so a crash mid-write never loses progress. A file that fails to
  parse is renamed `progress.toml.bad` with one warning, and the game starts fresh. No preference directory: the
  game plays as now and saves nothing. Runs from a `--level` file outside the list, the playground, benchmarks and
  screenshot runs never save.
- **Self tests:** round trip; best-comparison cases (faster, equal time fewer falls, slower); unlock rules; a corrupt
  file; a missing directory; no save from non-course runs. All on a temporary directory, never the user's.
- **Files:** `game/src/progress.{hpp,cpp}` (new: pure data + load/save), `game/src/taw_game.{hpp,cpp}`,
  `game/src/menu.cpp`, `game/src/hud.cpp`, `game/src/main.cpp`, `game/CMakeLists.txt`, `game/src/self_test.cpp`,
  README (where progress is saved).

**10.3f Finish card, quieter HUD and menu sections** · ✅ done (2026-12-19, PR #107; from the user's 10.3 playtest,
playtested by the user)
- **Finish:** the follow camera stops on the finishing tick (no further framing or zoom; drawn at alpha 1), the arrows
  no longer roll the marble, and a fall after the finish doesn't respawn (the marble is parked below the course) until
  R restarts or Enter loads the next course.
- **Finish card** in the middle of the screen instead of the HUD's finish line: "Finish!" in large text, a green
  "New record!" under it on a new best, then the time with the best from before this finish in parentheses to its
  right on the time's baseline ("(Best 39.80 s)", or "(Previous best 42.10 s)" on a new record; none on a
  first finish), the falls, and "R to restart" and "Enter for next course" with
  the keys in amber ("Esc for the menu" after the last course).
- **HUD** while running: only the course name, the clock (medium text, its "s" closer than a space) and the falls
  once there are any; no
  separators and no best line (the card and the menu show the best).
- **Falls only with checkpoints:** on a course without checkpoints a fall goes back to the start, so the HUD, the
  finish card and the menu's best show no falls there (the run still counts them, for the title bar, logs and the
  best's tie-break).
- **Menu:** the course list is set apart from Resume above and Restart/Quit below by padding and a thin line.
- **Kiln UI text sizes:** `Ui::TextSize` Normal / Medium (1.75×) / Large (3.5×), packed into the one atlas
  (Medium and Large ASCII only), so large text is rasterised at its size rather than scaled up; the atlas limit is
  4096² for very tall targets; `ascent()` for a shared baseline across sizes and `pixel()` for hairlines that
  must stay at least one physical pixel.
- **Files:** `kiln/{include,src}/kiln/ui/ui.*`, `game/src/hud.{hpp,cpp}`, `game/src/menu.cpp`,
  `game/src/taw_game.cpp`, `game/src/self_test.cpp` (HUD formatting, finish card pixels).

**10.3g Course revisions: a redesign resets the course's best** · ✅ done (2026-12-19; user request)
- Each course in `game/src/courses.hpp` has a `revision` (default 1). `progress.toml` saves `best_revision` with
  every best; on load, a best from another revision (or none: 1) is dropped, with an info line, and the course stays
  finished, so nothing relocks. Saving also merges a finished course without a best, so a second instance can't
  relock it. Level 3 is revision 2 (the 10.1c rework, PR #109). Medal times (10.5) follow the same revision.
- **Files:** `game/src/courses.hpp`, `game/src/progress.{hpp,cpp}`, `game/src/self_test.cpp`.

**Done when** (whole step): a fall after a checkpoint respawns there in the playground; `F1` opens the debug menu
and its tuning values act live; the HUD shows time and
falls in fullscreen at any resolution; `Esc` pauses into a menu from which any unlocked course can be played without
a restart; finishing level 1 and pressing Enter plays level 2; a best time and falls survive quitting and are shown
in the menu; locked courses can't be picked; self tests cover checkpoints, the UI's lifetime, course switching,
pause and progress; `tools/verify.sh` and CI green; the user has playtested each PR. Run on Linux; the UI pass and
course switching (new rendering and resource paths) also on the Windows machine's real GPU before 10.3b, 10.3c
and 10.3d are called done.

**Not in this step:** the UI's final look (Step 11: wood/slate styling, the finish moment), a settings menu,
gamepad navigation, medals and par times (set from playtests once courses are stable, GAME_DESIGN §9), checkpoints
in levels 1–3, saving the marble seed or settings (with the menu that changes them).

#### 10.7 Ghost of the best run · ✅ done (2026-12-20, PR #115; plan reviewed 2026-12-19, raced by the user on Linux 2026-12-20)
- **Goal:** on a shipped course with a saved best, a ghost marble replays that best run beside the player, on the
  run clock, so the player races their own line instead of a number. First of two replay features; splits (10.8)
  reuse its recording.
- **Recording** (`game/src/ghost.hpp/.cpp`, pure data like `run.hpp`): from the first push to the finish, every
  8th tick (30 Hz) stores the marble's position and rotation (the swirl turns with it), and a *cut* flag on the
  first sample after a respawn so playback jumps rather than gliding through the air. The buffer is reserved at
  course load for 10 minutes (about 18,000 samples, ~0.5 MB); a run longer than that stops recording and saves no
  ghost. No allocation per tick.
- **Which run:** the run that sets the course's best (time, then falls, as `Progress`), so the ghost always
  matches the best shown in the menu and on the finish card. A slower finish keeps the old ghost.
- **Saved** as `ghosts/<course id>.ghost` beside `progress.toml`, written atomically (`kiln::write_file_atomic`)
  at the finish that sets the best. Small versioned binary: magic, format version, course id, course revision,
  sample rate, finish time, sample count, samples (little-endian floats). A wrong magic, version or revision, or
  a truncated file is ignored with one log line (no ghost, the game plays on); a course revision bump (10.3g)
  thus drops old ghosts with the bests. Loaded on course entry. The header leaves room for the checkpoint
  times splits need.
- **Playback:** while Running, the ghost sits at the recording's time = the run clock (position lerp, rotation
  slerp between samples, no blend across a cut); in Ready it waits at its first sample; after its own finish
  time it rests on its last sample. It ignores movers and physics (no body, no sound, no impact), so it can pass
  through a mover that the live run meets in a different phase (movers run from the restart, the clock from the
  first push); that is accepted, not corrected.
- **Look** (user decision 2026-12-19): a transparent copy of the player's marble, same seed and swirl, like a
  ghost. A second draw of the marble mesh with the glass material, its opacity and tint in the draw colour: `glass.frag`
  blends its result with the unrefracted scene behind the pixel (the scene copy it already reads), so the ghost
  fades out while keeping the marble's look, at opacity 0.5 with a cool blue tint (the draw colour's rgb; user
  decision 2026-12-19 after trying 0.35 untinted, too faded). It is drawn
  only in the transparent pass: no sun shadow, not in the reflection probe or SSR, so it never darkens the
  player's landing and adds little cost.
- **Toggle** (user decision 2026-12-19): `G` and a menu entry ("Ghost: on/off"), saved in its own `settings.toml`
  beside `progress.toml` (default on; a setting change never rewrites the records, review of PR #115). No ghost in
  `--playground`, `--test-scene`, benchmark or screenshot runs.
- **Files:** `game/src/ghost.hpp/.cpp` (new), `game/src/taw_game.hpp/.cpp` (record, save, load, draw),
  `game/src/menu.hpp/.cpp` (toggle), `game/shaders/glass.frag` and `marble_look.hpp` (opacity), `game/src/settings.hpp/.cpp` (the setting, new), `game/CMakeLists.txt`,
  `game/src/self_test.cpp`; README (G key), GAME_DESIGN §9, HANDBOOK (a `G-` entry for the decision).
- **Tests:** self tests for sampling and cuts, interpolation and clamping, the 10-minute cap, the file round trip
  and each rejection (magic, version, revision, truncation), only a new best replacing the ghost, and a game run
  that finishes a course and then shows a ghost on the restart. Screenshots of the ghost beside the marble on
  levels 1 and 5, in sun and in shade.
- **Done when:** the verify wrapper passes, the self tests above pass, the screenshots show a ghost that is
  readable and distinct from the marble, and the user has raced a ghost on Linux (Windows run with the other
  10.3 runs).

#### 10.8a Checkpoint lines · ✅ done (2026-12-20, PR #116; plan approved by the user 2026-12-20, playtested by the user on Linux the same day)
- **Goal:** checkpoints become **lines across the course** (user direction 2026-12-20): they span their
  platform's full width, so a run can't miss one, every run takes it at the same place (what 10.8b's splits
  need), and the line reads apart from the goal's round pad at a glance (GAME_DESIGN §5 rule 6).
- **Look:** the round cherry pad goes. A cherry band (15 cm, a 6 mm inlay without collision, as the pad was)
  runs across the platform, perpendicular to the course, with a red pennant on a rod at each end (a gate),
  both turning green when taken, each pointing along the line to its middle. The rods have no collision, so
  they are thin (2.4 cm) and matte (`lit.frag`, not the steel of the goal's pole) (user decision 2026-12-20):
  never mistaken for a peg, and no reflective metal to draw. Step 11 restyles it.
- **The finish too** (user decision 2026-12-20, after the playtest of the checkpoint lines): `[goal]` is a line
  with the same keys and rules, a walnut band with a checkered flag on a rod at each end, pointing inward; the
  band takes the finish glow. Swept like a checkpoint; the round pad, its trigger cylinder (`on_pad()`) and the
  goal's colliding steel pole are gone. All five courses bump their `revision` (the finish moves ~1.25 m).
- **Data:** `[[checkpoint]]` has `position` (on the surface, the respawn point) and `direction` (the
  course's heading there, the ramps' vocabulary: `forward`, `back`, `left`, `right`). The loader finds the
  flat platform under `position`; the line spans its width across `direction`. A checkpoint not on a flat
  platform, or more than 1 cm off its centre across the course, is a load error naming it (centred by
  validation, never silently moved).
- **Trigger:** swept, so it can't be skipped at any speed: the segment between the marble's centre on the
  previous and current tick crosses the line's vertical plane, within the line's half-length plus the
  marble's radius and from just below the surface to the poles' top. Either direction counts; a respawn
  teleport is never a crossing. `on_pad()` stays for the goal.
- **Respawn:** at the line's middle, on the course's centre line (as before, the checkpoint's `position`).
- **Courses:** levels 3–5 get `direction`. Level 3's checkpoint moves from the corner pad's corner to the
  start of the hole platform, centred (x −0.55), so its line spans the 4.1 m; levels 4 and 5 are already
  centred. The trigger moves (pad edge → line), so old checkpoint times don't compare: courses 3–5 bump
  their `revision`, clearing their bests and ghosts.
- **Files:** `game/src/course_line.hpp/.cpp` (new: the line and its crossing test), `game/src/level.hpp/.cpp`
  (parse + validation, band mesh, pole places),
  `game/src/run.hpp/.cpp` (respawn from the struct), `game/src/taw_game.hpp/.cpp` (swept trigger, band and
  two flags), `game/src/courses.hpp` (revisions), `game/levels/level3–5.toml`, `game/src/self_test.cpp`,
  GAME_DESIGN (§5, §6, §11), README.
- **Tests:** a crossing at 30 m/s in one tick, at the platform's edge, on a hop over the line, backwards; none
  beside the platform or on a respawn; load errors for off-platform, banked and off-centre checkpoints; levels
  3–5 load.
- **Done when:** the tests pass, screenshots of each course's checkpoint look right, a playtest confirms the
  lines, and `tools/verify.sh` passes (the Windows real-GPU run noted as open).

#### 10.8b Splits · ✅ done (2026-12-20, PR #117; plan approved by the user 2026-12-20, playtested by the user on Linux the same day)
- Crossing checkpoint *i* when the loaded ghost has a time for it shows, under the clock in the top-left
  panel, the difference to the hundredth ("-1.23 s" green, "+0.45 s" red, "±0.00 s" neutral; ASCII signs: the
  HUD's font atlas has Latin-1, no U+2212) for 4 s. Both times are rounded as shown before subtracting. The
  finish card shows the difference to the previous best beside it, coloured the same way, except on a record:
  its "New record! -0.004 s" line already gives the gain (the split beside it repeated it, user playtest
  2026-12-20). No ghost, or a ghost that never took that checkpoint: no split. Splits show
  whether the ghost is drawn or hidden (`G`), and in tuned runs (they still save nothing).
- **Files:** `game/src/hud.hpp/.cpp` (split line, finish delta, `format_split()`), `game/src/taw_game.hpp/.cpp`
  (split state from the ghost's checkpoint times), `game/src/self_test.cpp`, GAME_DESIGN §9, README.
- **Done when:** formatting and sign/colour are tested, a playtest shows splits at the checkpoint and finish
  against a saved best, and `tools/verify.sh` passes.

#### 10.9 Course revisions live in the level files · ✅ done (2026-12-21, PR #121; plan approved by the user 2026-12-21, A-101, A-102)
- **Goal:** a course redesign changes only `game/levels/*.toml`, so it gets the level-only skips (A-101: no CI
  build jobs, no CodeRabbit, no CodeQL). Today every layout change also bumps `Course::revision` in
  `game/src/courses.hpp`, which is code, so redesign PRs still run everything.
- **Approach:**
  - Levels gain an optional top-level `revision = N` (positive integer, default 1), parsed and range-checked in
    `level.cpp` like `kill_height`. Each course file gets its current value (3, 3, 4, 4, 4); `Course` loses
    `revision`.
  - At startup, `read_course_revisions(levels_dir)` (game/src) reads just that key from each course file (a toml
    parse of five small files, once) into a `CourseRevisions` array indexed like `kCourses`. A course whose file
    can't be read or parsed gets no revision: its saved best and ghost are kept untouched and written back as is
    (as a newer build's record is, A-099), and the course can't be played anyway (its load fails as today).
  - `parse_progress`, `serialize_progress`, `load_progress_file`, `save_progress_file` and the ghost load/save calls
    in `taw_game.cpp` take the revisions instead of reading `kCourses[i].revision`. TawGame owns the array; the
    revision used for a run is the startup one (a level file edited while the game runs takes effect on restart).
  - Ghost files are named by revision (`ghosts/<id>-r<revision>.ghost`; review of PR #120): a build on another
    revision running at the same time on one profile could otherwise remove this revision's ghost through the shared
    name. Pre-10.9 `<id>.ghost` files are simply no longer read (user decision 2026-12-21: no migration code;
    old ones are deleted by hand).
  - The self test checks every shipped course file declares a revision and that the parsed values match
    `read_course_revisions`; its progress and ghost tests use an explicit revisions table.
- **Files:** `game/src/{courses.hpp,level.hpp,level.cpp,progress.hpp,progress.cpp,taw_game.hpp,taw_game.cpp,
  self_test.cpp}`, a small new `game/src/course_revisions.{hpp,cpp}` (or in `courses.hpp` if it stays tiny),
  `game/levels/level{1..5}.toml`, README (level format), AGENTS.md (bump `revision` in the level file), HANDBOOK
  (short entry superseding the `courses.hpp` revisions of 10.3g).
- **Done when:** the revisions moved with the same values (existing saves keep their bests: checked by loading a
  progress file saved before the change; old `<id>.ghost` files are no longer loaded), bumping `revision` in a level file drops that course's best and
  ghost on the next start, a level-only PR's CI skips its build jobs, and `tools/verify.sh` plus the GCC build pass.

#### 10.4 Level 4: the timing course · ✅ done (2026-12-21) (plan approved by the user 2026-12-19)
- Level 4 ("Full Tilt", ~110 m of path, y = 0 → −2 → 0.5) built from the 10.2 pieces and tuned by playtest
  like 10.1: speed sections first (descents, gates, a gap, a gated bridge, a climb), with one shuttle, one
  lift and two fast spinners woven in, and one sparse checkpoint, halfway. This is the first course that
  cannot be crawled: timing and speed are part of it (GAME_DESIGN §4, §7). Pegs, rails and a banked turn
  as a piece of track stay with course 5 ("Roundabout", GAME_DESIGN §7), as the user decided. (v1/v2 were
  shuttle tours on wide decks and read slow in playtest; v4 inverts the balance, G-100 to G-102.)
- Sections, teach → test → twist: a descent (16.7°) into a 1.2 m bridge, a hole and a gate; one short
  shuttle (period 6.5 s) over a 6 m void; a one-arm spinner at 72°/s on a 5×5 m pad; the lift, up 2 m to
  the upper deck; a 18.8° descent to a centred checkpoint pad at the chicane's start, then the two-gate
  chicane (1.1 m gates), a hole with a straight-line
  shortcut over it, and a 1.6 m gap jump; a gated 1.6 m bridge with a bump, then a banked corner turning
  east; a two-arm spinner at 90°/s; a sideways shuttle (3.4 m north, period 7 s) to the final deck; a
  22.6° climb to a small goal pad. Mover phases staggered so a clean run flows; a fall's worst wait is
  under one cycle.
- **Files:** `game/levels/level4.toml` (data; views `overview`, `intro`, `spinner`, `speed`, `bridge`, `finale`),
  `game/src/courses.hpp` (course 4), `game/CMakeLists.txt` (ship it), `game/src/self_test.cpp` (loads
  it), README, GAME_DESIGN (§7, §11).
- **Done when:** level 4 loads in the self test, is playable start to finish (user playtest: the
  timings, phases and the bridge shortcut tuned from it), screenshots checked, and `tools/verify.sh`
  passes. Times for medals (10.5) are set once it is stable.
- Later, if playtests want them: curved channel turns, a funnel/bowl, a seesaw (a dynamic or
  torque-driven kinematic piece), and surface types (felt that slows the marble, polished varnish
  that lets it slide).
- **Final layout** (user playtests 2026-12-21, revision 7; replaces the shuttle rides and lift above): every mover
  on the line can be passed at speed. A shuttle slides 5 m sideways across a 3 m gap (period 6.5 s), the lift and the
  sideways shuttle are gone, both spinners have one arm (72 and 90°/s) on 5×5 m pads, and the climb is 2.2 m wide.
  About 95 m of path, y = 0 → −4 → −1.5.

#### 10.6 Level 5: the downhill course · ✅ done (2026-12-21) (user direction 2026-12-19, G-104, G-105)
- Level 5 ("Halfpipe", ~130 m of track, y = 4 → −5.5, running almost straight along −Z) built from the
  existing pieces, as the user asked: descending ramps, steel pegs, long and fast sections, spinners, one
  checkpoint in the middle, and halfpipes built with ramps. This supersedes the "Roundabout" placeholder
  for course 5 in GAME_DESIGN §7 (spinner + pegs + rails and a banked turn); pegs and spinners stay, the
  rails/banked-turn idea gives way to the ramp troughs. No new engine work.
- Sections, teach → test → twist: an opening 16.7° descent into a wide pad with three steel pegs (the
  peg teach, at descent speed); halfpipe one, a longitudinal trough, 10 m long with a 2.2 m flat and
  30.5° ramp walls; a transverse dip (down ramp, flat, up ramp) crossing the halfpipe idea the short way;
  a one-arm spinner at 63°/s; a long 8.5 m descent onto the single checkpoint pad (centred where the
  descent lands, G-103 style, ~44% of the extended track), then a staggered four-peg field at speed; halfpipe
  two, longer (12 m), narrower (2.0 m flat) and steeper (34.5° walls), entered off the peg field; a
  one-arm spinner at 90°/s (two arms cut in playtest, 2026-12-21); a final 10 m descent onto a run-up, where
  a 21° kicker ramp jumps a 4.2 m gap (was 3.6 m; widened 2026-12-21 so only a full-push launch clears it)
  to a landing 1.8 m below its lip (too slow off the lip falls back to the checkpoint); then a flat
  run-out, a last 5 m descent and the goal pad. The trough walls are ramps rising away from the floor
  (`direction = "left"` / `"right"`): ride one and it turns the marble back, crest a lip at speed and
  it falls to the checkpoint.
- **Files:** `game/levels/level5.toml` (data; views `overview`, `intro`, `halfpipe`, `dip`, `speed`,
  `chute`, `finale`), `game/src/courses.hpp` (course 5), `game/CMakeLists.txt` (ship it),
  `game/src/self_test.cpp` (loads it), README, GAME_DESIGN (§7, §11).
- **Done when:** level 5 loads in the self test, is playable start to finish (user playtest: the peg
  spacing at speed, both trough walls, the dip and the kicker gap tuned from it), screenshots checked, and
  `tools/verify.sh` passes. Times for medals (10.5) are set once it is stable.

#### 10.1c Level 3 rework: flow, length, banks and shortcuts · ✅ done (2026-12-21) (user request 2026-12-19)
- Level 1 stays the easy introduction and level 2 stays as it is; level 3 ("The Gauntlet") is rebuilt for
  flow, length (~85 m, was 63 m) and variety with blocks and banks, one line with small shortcuts (G-099; a
  first version built around a big fork was rejected in playtest): a descent into a varied block field (its
  last cube leaves a tight 1.0 m lane), banked corner walls, a U-channel, a wall-ride on a 1.2 m floor, a hole
  with a 1.1 m ledge beside it, a 1.6 m gap, a gated bridge and a 26.6° climb. One checkpoint, halfway,
  after the wall-ride (kept sparse, user playtest 2026-12-19). No movers, spinners, pegs or rails: those start in level 4.
- **Files:** `game/levels/level3.toml` (data only; views `overview`, `field`, `channel`, `wall-ride`,
  `finale`), GAME_DESIGN §5/§7/§9.
- **Done when:** the user has playtested both routes start to finish and the numbers are tuned from it.

#### 10.5 Medal times · ✅ done (2026-12-21) (user decisions 2026-12-19 and 2026-12-21, G-099)
- **Goal:** every course has a gold, silver and bronze time, and a hidden medal for beating the creator's time.
- **Times** are set by hand per course (a formula didn't fit): gold and silver tight, bronze forgiving. At or under the
  time as shown earns the medal; the hidden one needs a faster run than the creator's.

  | Course | Creator | Gold | Silver | Bronze |
  |---|---|---|---|---|
  | 1 First steps | 8.458 | 9.0 | 10.0 | 16.0 |
  | 2 Switchbacks | 14.649 | 15.5 | 17.0 | 25.0 |
  | 3 The Gauntlet | 20.404 | 21.2 | 23.0 | 32.5 |
  | 4 Full Tilt | 19.229 | 20.5 | 22.5 | 30.5 |
  | 5 Halfpipe | 17.966 | 19.0 | 21.0 | 28.5 |

- **Approach:** a `[medals]` table in the level file. A medal is worked out from the best time when shown, never saved,
  so changed times apply to old bests. The finish card shows the medal earned and the next one's time, the course menu
  each best's medal; nothing mentions the hidden medal until it is earned. A layout change needs new times.
- **Done when:** the self test covers the boundaries and invalid tables, the verify wrapper passes, and the user has
  checked the card and menu in play. Later: a special marble for all hidden medals.

#### 10.10 Difficulty rating · ✅ done (2026-12-21) (user decision 2026-12-21)
- **Goal:** every course shows the user's 1-5 rating: very easy, easy, intermediate, expert, insane (GAME_DESIGN §7).
- **Approach:** an optional `difficulty` key (integer 1-5) in the level file, read at startup for the course menu the
  way `revision` is (10.9); any other value is a load error, a missing key shows as unrated. The course menu shows
  the name beside each course. Changing only the rating doesn't bump `revision`: times stay comparable.
- **Files:** the level loader and course list (`game/src/level.*`, `courses.*`), `game/src/menu.*`, `self_test.cpp`,
  `game/levels/level1-5.toml`, GAME_DESIGN §7.
- **Done when:** the self test covers a valid, a missing and an out-of-range rating, the menu shows the ratings
  (screenshot or user check), and the verify wrapper passes. The ratings come from the user, never guessed.

### Step 11: Look pass (completed sub-steps)

#### 11.1 Materials, HUD, medals and menu look · ✅ done (2026-12-22; plan approved by the user 2026-12-21, looks approved in screenshots 2026-12-22)

`kiln::Ui` gets a plate (rounded slate, bevelled wood frame, soft
shadow), a heading face (Fira Sans SemiBold for Medium and Large text) and fixed-width digits, so a running clock
doesn't shift. The HUD uses them and stays small and quiet. `--ui hud|finish|menu` draws that piece of UI with sample
data in a screenshot run, and `--size <w>x<h>` sets the window size, so agents can look at the UI.
Files: `kiln/{include/kiln,src}/ui/`, `kiln/shaders/ui.*`, `game/src/{hud,ui_preview,main,taw_game,self_test}.*`,
`game/assets/fonts/`.
Medal icons (the user's sheet, 2026-12-22) are here too: `tools/ui_icons.cmake` cuts it into 256x256 PNGs, `kiln::Ui`
holds them in a mipmapped texture array (one layer each), whole medals on the finish card, discs alone in the menu.

**Result:** grew with the user's feedback to take in the finish card and the menu's look (planned as 11.2 and 11.3):
walnut frame over oak; the finish card is "Course complete!", the medal, the time, the record or split, the next medal's
time and the keys; the menu has the carved title, difficulty dots, best time and medal; the HUD lists every split for the
whole run instead of 4 s after a checkpoint; falls left the UI. From the user's own images: the creator's medal, a
stopwatch beside the clock, and flags instead of the split table's words. GPU cost at 1080p (Release, docs/PERF.md): HUD 0.002 →
0.023 ms, finish card 0.011 → 0.109 ms, open menu 0.007 → 0.248 ms.

#### 11.2 Finish moment · ✅ done (2026-12-22; approved by the user in the game on Linux the same day)

(The creator's medal, a green marble under a crown from the user's own image, came
with 11.1.) The card rises in after the line is crossed and
the medal drops into place, under a second in all; `R` and `Enter` work immediately.

**Result:** `finish_motion()` (`game/src/hud.cpp`) gives the card's and the medal's place by the time since the finish: the
card fades in over 0.3 s while rising 48 units, the medal falls from 0.2 to 0.5 s, larger and higher at first, and bounces
once until 0.75 s. `kiln::Ui::set_opacity()` fades everything drawn after it.

#### 11.3 Menu mouse · ✅ done (2026-12-22; approved by the user in the game on Linux the same day)

Mouse hover and click. The menu's look came with 11.1 (user, 2026-12-22): "taw" in
carved wood, the game dimmed behind, difficulty as dots, best time and medal in columns, no falls.

**Result:** `pump_events()` keeps the mouse in `Window::pointer()` (pixels; what the debug UI takes isn't in it).
`CourseMenu` remembers where it last drew its rows and selects the one under the pointer, never a locked course. Only a
moving mouse selects, so one lying still doesn't undo the arrow keys.

#### 11.4 Checkpoint flags · ✅ done (2026-12-22; approved by the user in the game on Linux the same day)

Restyled flags and rods; the red-to-green change when taken stays.

**Direction (user, 2026-12-22):** model them on the HUD's icons, let the cloth ripple in the wind, a checkered finish
line that keeps its colors, a thinner and simpler checkpoint line.

**Result:** wooden poles (4 cm) with a small matte cap; red pennants with darker hems; checkered flags of 5 x 4 black and
cream squares. The cloth ripples in the vertex shader (`MeshRenderer::ripple`, A-104) on top of the sway. The finish line
is three rows of 10 cm squares and no longer glows; a checkpoint's is a plain 5 cm line, red, green with its flags once
taken. The crossing test is unchanged, so records stay. No measurable GPU cost (PERF, benchmark runs).

#### 11.5 Vibrant sky and wood · ✅ done (2026-12-22; approved by the user in the game on Linux the same day)

**Direction (user, 2026-12-22):** a more vibrant game: a deeper blue sky, fluffier and deeper clouds, deeper wood whose
grain doesn't vanish when the sun shines straight on it. After a first look: calmer, less regular clouds below.

**Result (A-105):** a bluer visible sky (the lighting environment is unchanged); a cloud deck marched through a height
field of billowed noise and lit from the sun; a mild contrast and saturation look after AgX; deeper wood colours, growth
bands that still read at a distance, a satin varnish that follows the grain, and a highlight from the fibres. Two reports
from the same playtest: the benchmark's shuttle overlapped the goal pad and z-fought (it now stops 25 cm short, so its
`movers` rows don't compare exactly with older ones), and the finish line blinked at a low angle (the lines are filtered
in `line.frag`, F-054). Cost: 1.2-1.8 ms of GPU time a frame at 1280×720 on the Radeon 780M (PERF, benchmark runs).

#### 11.6 Marble, glass and steel · ✅ done (2026-12-22; approved by the user in the game on Linux the same day)

**Direction (user, 2026-12-22):** sharper, more interesting and complex ribbons; more glass-like glass; a slightly
stronger sun; steel that looks like steel without overdoing it, cheap enough for many pegs and later metal parts.

**Built (G-055, F-055):**
- **Ribbons:** the interior is thin sheets whose crossings with the ray are solved for, not a marched density. 3–6
  folded ribbons of their own widths, two-tone, pinstriped or filigree, round a net, striped or rod core, under up to
  four outer strands. The CPU mirror (`marble_look.hpp`) and the self tests follow; every seed looks different now.
- **Glass:** the far side's inner reflection with the sun's second glint, dispersion (Abbe 60), sunlight focused by
  the ball onto the ribbons, and no sunlit ribbons in shade.
- **Sun:** 3.0 to 3.75.
- **Steel:** a light turned finish (roughness 0.11, anisotropy 0.5, groove flanks in the normal); a 24-step reflection
  march with a clip-space ray, skipped for steep upward rays.
- **Playtest fix:** distant pegs mirrored a huge marble that swept over them as it rolled. The probe now fades to a
  steady sky-and-floor reflection 3.5–8 m from its anchor, and shows the marble only where the ray meets it.

**Measured** (`--benchmark`, Release, 1280×720; PERF.md): faster in all six views, GPU time 7.80 to 5.74 ms in
`marble-pegs` and 7.29 to 4.48 ms in `horizon`.

**Open:** its run on the Windows machine's real GPU.

### Step 12: Depth (completed sub-steps)

#### 12.1 Joints, distant planks and marble contact · ✅ done (2026-12-22; approved by the user in the game on Linux the same day)
`groove.glsl` works out in closed form how much sky, sun and
reflection the neighbouring plank hides from a point on a bevel (the shadow map, centimetres per texel, can't resolve a
3 cm groove), and the bevels take a darker stain. Planks carry which sides have a neighbour in their uv
(`seam_offset()`), with the place on the plank, so outer edges stay light and joints finer than a pixel are drawn as
lines averaged over the pixel's footprint (F-054). Distant planks keep more grain: patterns are averaged along the
footprint (`filtered_noise()`), and wider streaks take over from the fibres. The glass marble, absent from the depth buffer, gets an analytic ambient
contact shadow (`ball_ambient()`). Files: `wood.frag`, `groove.glsl`, `noise.glsl`, `line.frag`, `lighting.glsl`, `wood.hpp`, `level.cpp`.

Cost: 0.2-0.6 ms of GPU time a frame at 1280×720 (PERF.md). Open: its Windows real-GPU run.

#### 12.2 Screen-space ambient occlusion · ✅ done (2026-12-22; approved by the user on Linux the same day)
As planned below, with these changes: the radius is 1 m (at 0.5 m the shade was hard to see, at 2 m it dulled the open
floor); without occlusion the lit set binds the BRDF lookup as a placeholder and `FrameData::shadow.z` keeps shaders from
reading it, instead of a white image; metal's reflections are left alone. `--no-occlusion` compares looks and cost.
Files: `ambient_occlusion.hpp/.cpp/.frag`, `ambient_occlusion_upsample.frag`, `lighting.glsl`, `mesh_draw.*`, `renderer.*`.

Cost: 0.2-0.4 ms for the three passes at 1280×720 (PERF.md). Open: its Windows real-GPU run.

The plan as written:

- 12.2 screen-space ambient occlusion · ⏳ next (user request 2026-12-22: spinners and blocks look like they float):
  grounds blocks, pegs, rails, ramps and spinners where they meet the floor. Refined plan:
  1. **Depth pre-pass:** the opaque and reflective draws' depth, drawn for this alone and cleared again by the scene:
     the scene copy that reflections march through must not hold the reflective pieces themselves. The glass marble stays
     out: `ball_ambient()` covers it.
  2. **AO pass** (new `ambient_occlusion.hpp/.cpp` and shaders): GTAO (Jimenez et al. 2016) at half resolution, normals
     rebuilt from depth, radius in metres (start at 0.5) so contact shadows keep their size at any distance; then a
     depth-aware upsample and blur. The pattern changes per frame, so TAA averages what noise is left. No library: about
     200 lines, and Kiln's renderer is ours by design.
  3. **Use:** a new sampled image in the lit set, read in `image_based_light()`'s callers and multiplied into
     `AmbientVisibility`. It dims ambient light only, never the sun; metal's reflections get the specular part. The probe
     capture and shadow pass bind a white image.
  4. **Moving pieces:** occlusion is computed fresh each frame, without its own history, so nothing trails a spinner.
  Tests: a box on a floor darkens the contact and leaves open floor at 1; the white fallback; resize. A timestamp of its
  own in the frame stats, and a debug-menu toggle to compare. **Cost target:** at most 1 ms at 1280×720, all three
  passes together.

#### 12.3 Grain relief · ✅ done (2026-12-23; approved by the user on Linux the same day)

A normal map's job done from the procedural grain: rings and pores tilt the normal
slightly, faded out by the pixel's footprint so distant planks don't shimmer.
**Added after the user's look:** the ramps' fine grain blurred into smudges (it was filtered twice), and the grain was too
uniform: the rings followed a pith near the mesh's origin, so only boards there had arches. Now each board has its own
arches, ovals, uneven rings and a rare knot, toned down so the floor doesn't distract (G-112).

#### 12.4 Sharper sun shadows near the marble · ✅ done (2026-12-22; approved by the user on Linux the same day)

the shadows of blocks, pegs and spinners start at their feet, equally sharp on every course.
**Why:** one 2048² map covers the whole course (A-040), so its texels grow with the course: about 2.5 cm on course 1,
3.5 cm on course 3, 6.5 cm on course 5 (estimated from the level files). Edges blur over 5 texels (13-33 cm), and the
normal offset that prevents acne (up to 1.5 texels) moves shadows off their casters by up to 4-10 cm: they look afloat.
1. **A second, near view** of the sun: 10 m radius around the marble, 2048², so a texel is 1 cm on every course: edges
   blur over 5 cm, the offset is at most 1.5 cm. Its depth range is the course's, so a caster outside the 10 m still
   shades what is inside. The whole-course map stays for everything further away.
2. **No shimmer:** the near view follows the marble in whole texels, so the edges of still pieces don't crawl as it rolls.
3. **One image, two layers:** the shadow map becomes a two-layer array, both layers drawn in one pass with multiview
   (required by Vulkan 1.1), so there are no extra draw calls or bindings. `FrameData` gains the near matrix and radius.
4. **Use:** `sun_visibility()` reads the near layer inside its radius and blends to the far one over the last metre;
   outside that band a pixel still takes 16 taps. The probe capture and the glass go through the same function.
5. **The marble's coloured shadow** is drawn from the sun transmittance map, over the whole course at half resolution
   (5-13 cm a texel). Moving it to the near view sharpens the ribbons' colours, which changes an approved look:
   a separate commit, shown on its own.
**Rejected:** one 4096² map (four times the memory and fill, still 3.3 cm on course 5); cascades that follow the camera
(they crawl as it turns, and the action is always around the marble); screen-space contact shadows (noisy, and blind to
casters off screen).
**Files:** `shadow.hpp/.cpp`, `camera.hpp/.cpp`, `mesh_draw.cpp`, `shadow.vert`, `sun_mesh.vert`, `frame_data.glsl`,
`lighting.glsl`, `taw_game.cpp` (gives the near centre), both self tests.
**Tests:** a block's shadow starts within 2 cm of its foot; the near and far layers agree across the blend; a caster
outside the near radius still shades inside it; moving the near centre by less than a texel changes nothing; without a
near radius the far layer alone is read. **Checks:** flicker while the marble rolls (`--samples 1`), no acne on banked
planks and ramps, courses 1, 3 and 5 side by side. **Cost target:** at most 0.3 ms at 1280×720 (the shadow pass takes
0.1 ms today), plus 16 MiB of GPU memory.
**Measured:** the shadow pass takes 0.3 ms instead of 0.1; the scene pass doesn't change measurably (PERF.md).

### Step 13: Remove the old metal · ✅ done (2026-12-23, #138)
Goal: delete the polished-metal shader and what only it used. The pegs are brushed steel since G-111, so only self tests
still draw it, and its optimized build hangs NVIDIA's Linux driver (F-057). Nothing in the game may look different.

**The reflection probe stays.** The marble's glass shows it where the screen can't (`fallback()` in `glass.frag`). Tried
2026-12-22 in a scratch build: with the plain environment instead, the top of the glass turns dark grey; with a mirrored
sky it loses the warm wood. It costs about 0.07 ms of 0.5-0.6 a frame (`--benchmark`, 1280×720).

1. **The game's metal:** delete `metal.frag`, `metal.hpp/.cpp`, `test_metal()`, and the `UNOPTIMIZED` shader option, which
   only `metal.frag` uses.
2. **Screen-space reflections:** delete `screen_reflection.glsl`, its two test shaders and two self tests; from
   `lighting.glsl` the conductor's reflections (`shade_conductor()`, `local_reflection()`, the ground and glass-ball
   proxies, `probe_marble_cover()`). The conductor BRDF stays: brushed steel uses it. `lit_conductor.frag` shrinks to that
   BRDF, so `test_conductor()` still checks it.
3. **The reflective pass:** delete `MaterialPass::Reflective`, the second scene copy and its self test. The first copy
   stays: the glass refracts it. `Renderer::capture_scene_color()` is then called once a frame.
4. **The probe, cut down to what glass reads:** the sharp lookup, the box projection and the capture. The rough lookups,
   the marble's recorded place, travel and staleness go, with their frame data and tests. `--probe-size` and
   `--probe-interval` stay.

One PR, one commit per part, each building and passing the self tests.
**Checks:** the benchmark views and the test scene before and after, compared pixel by pixel: any visible difference is a
bug; rolling runs in Release without a GPU hang; `--benchmark` before and after (no gain expected beyond noise: the pass
was already empty); `tools/verify.sh`, the GCC build, one CodeRabbit review on GitHub (shared lighting, Vulkan passes).
**Docs:** a HANDBOOK entry superseding A-062 and A-077 and narrowing A-065 to the glass; F-057 stays, as the driver bug
could return with another shader; USAGE's wording of the probe options.
**Done when:** the user sees no change in the game, and all checks pass on Linux. Open afterwards: a Windows real-GPU run.

### Track C.7: Faster Windows CI · ✅ done (2026-12-18, PR #99; user decision the same day)
The three Windows jobs were each round's slowest (PR #98: release build 7.6 min, runtime 5.6, debug build 4.9;
Linux jobs 1–2.6 min).
1. **The compiler cache was never used:** sccache logged 0 compile requests on both build jobs, and no sccache
   cache entry had ever been saved. `KilnOptions.cmake` set the launcher to ccache whenever it found one, over
   the `-D...LAUNCHER=sccache` CI passed, and ccache can't cache clang-cl (F-039). A given launcher now wins;
   with sccache on clang-cl, PCH turns itself off. Both Windows jobs get sccache through CMake's launcher
   environment variables (the runtime job too: `verify.ps1` configures itself), and
   `.github/scripts/check-sccache.ps1` fails a build that sccache served nothing.
2. **Pinned tools cached:** the install (LLVM, CMake, Ninja, sccache, Vulkan SDK; ~1 min per job) moved to
   `.github/scripts/install-windows-tools.ps1`, shared by both jobs, and its result is cached, keyed on the
   script's hash. LLVM's own libraries and headers are pruned after unpacking, to keep the cache small.
3. **`build (windows debug)` removed:** `runtime (windows, lavapipe)` builds the same Debug preset, with warnings as
   errors and sanitizers, before running it. The user removes the check from the ruleset.

**Done when:** on the PR, a second run shows sccache hits and restored tools in both Windows jobs, and the
per-job times are measured against PR #98's (recorded in PERF.md or here).

*Measured (PR #99, HANDBOOK F-053):* the first run filled the caches (release 7.3 min, runtime 8.3). The second,
warm: `build (windows release)` 7.6 → 3.5 min (sccache 325/325 cacheable compiles hit; the rest is mostly the LTO
link), `runtime (windows, lavapipe)` 5.6 → 3.8 min (333 hits, 36 misses), `build (windows debug)` gone. Restoring the
tools (1.6 GB cache, 3.6 GB unpacked after pruning) takes 35–49 s against 59–70 s to install them: a small gain.
The slowest jobs are now the Windows runtime job and clang-tidy, both under 4 min.

4. **Fewer review rounds** (user decision the same day): PR #99 took six pushes where two were needed. AGENTS.md
   now says one push per round, only after CodeRabbit has posted; a local re-review of each fix before pushing;
   and that Minor/Trivial findings don't start a round of their own.

### Track C.6: CodeQL off pull requests · ✅ done (2026-12-18; user decision, HANDBOOK A-093)
CodeQL runs on pushes to `main` that change code, weekly and by hand; its two checks were removed from the
required list by the user. PR rounds no longer wait for its ~9.5 min analysis.

### Track C.5: Faster CI on review rounds · ✅ done (2026-12-16, #92; user request 2026-12-16)

Track C is archived in plan-history.md; this follow-up removes two costs seen on PR #91.

**1. Docs-only pushes skip the build jobs.** Today the `changes` job (ci.yml, codeql.yml; HANDBOOK A-060)
compares the whole PR with `main`, so once a PR touches code, every later push runs everything, even one that
only edits docs. New rule for `synchronize` events (a push to an open PR): skip when **all** of these hold, and
otherwise run everything, as now:
- the pushed commits (`event.before...event.after`) change only docs (`*.md`, `docs/`, renames checked on both
  paths, under the 300-file compare limit);
- the push is a fast-forward (the compare reports `ahead`) without merge commits, so a force-push, rebase or
  merge of `main` always runs everything;
- this workflow's run on the old head (`event.before`) concluded `success`. Skipped jobs count as passing, so
  without this a docs commit on top of a failed run would turn the PR green. A skipped run succeeds too, so a
  chain of docs pushes keeps skipping.
- `main` hasn't changed code since that run: PR runs test the PR merged with `main`, so the `changes` job logs
  its base commit and the next push compares it with the current one.
`opened`/`reopened` keep the whole-PR comparison. API errors and missing runs count as code.

**2. CodeQL uses every core.** `codeql database analyze` (283 s) and `database create`'s finalization
(part of 272 s) run with the CLI default of one thread; add `--threads=0`. Diff-only analysis was rejected:
C++ extraction needs a real compile, and the data-flow queries follow code the diff didn't touch.

**3. If CodeQL is still the slowest path after 2:** cache the configured, built dependencies of the CodeQL build
(key: `cmake/KilnDependencies.cmake`, toolchain, preset). Measured first; only done if worth it.
*Measured (A-087): not done.* With 2, CodeQL takes about 7 min, level with the Windows debug build.

**Files:** `.github/workflows/ci.yml`, `.github/workflows/codeql.yml`, AGENTS.md (CI paragraph),
HANDBOOK (decision superseding the A-060 rule for pushes, timing finding), PERF.md (CodeQL timings).
No job names change, so the ruleset stays.

**Done when:** on this track's PR, (a) a push that only changes docs skips build, tidy, runtime and CodeQL jobs
and the PR stays mergeable; (b) a docs-only push on top of a failed run does not skip; (c) CodeQL's analyze and
database steps are measurably faster, with the times in HANDBOOK and PERF.md.

### Step 14: Controller support · ✅ done (2026-12-23; scope approved 2026-12-23)
Goal: play the whole game on a controller: roll with the left stick, use the menus, restart, go to the next course. The
keyboard stays as it is and remains the tuning baseline (GAME_DESIGN "Input"). Both work at the same time, with nothing
to switch, and a controller can be plugged in while playing (user, 2026-12-23). No new library: SDL3 has it.

**Checked first (DualSense, USB, CachyOS):** SDL 3.4.22 recognises it as a PS5 controller, with rumble, light bar, motion
sensors and touchpad (no trigger rumble). It reports about 250 times a second at rest, against the game's 240 Hz tick,
and its sticks rest within 1/255 of centre. `push()` already takes a direction of length 0 to 1, and ghosts record the
marble's pose, so neither changes.

| Input | Does |
|---|---|
| Left stick, D-pad | roll; move through the menu |
| Bottom button (Cross, A) | select; next course after the finish |
| Right button (Circle, B) | back, in the menu |
| Top button (Triangle, Y) | restart the run |
| Options (Menu, Start) | open or close the menu |

1. **14.1 Kiln, `Gamepad`** (`platform/gamepad.hpp/.cpp`): the state per tick, as `Keyboard` has it: buttons held, pressed
   and released, taken from events so a short tap between two ticks counts, plus the left stick. It owns the opened SDL
   controllers (RAII). `pump_events()` fills it. The controller used last is the active one; plugging in and unplugging
   work at any time. Losing the window's focus releases everything. A system without controller support still starts: a
   warning, not an error.
2. **14.2 The stick:** a round dead zone, rescaled so the push starts from 0 at its edge and reaches 1 just before the
   stick's end. Inside it there is no push, so letting go brakes the marble as releasing the keys does (G-013). Full stick
   pushes exactly as hard as an arrow key. Stick and keys together are limited to one full push.
3. **14.3 The game:** `ActionMap` binds buttons beside keys; the menu, restart, next course and the first push read
   actions. In the menu the stick moves one entry per tilt. Unplugging during a run opens the menu, which pauses.
   Benchmark and screenshot runs ignore the controller.
4. **14.4 On-screen hints** name the device used last: "Enter" or the controller's own button name (Cross on a PS5
   controller, A on an Xbox one).

5. **14.5 Rumble** (user, 2026-12-23: "without rumble it feels very flat"): the motors thump on impacts and landings by
   their strength, and steel pegs tap in the light motor (`game/src/rumble.hpp`). A landing after a jump, or a piece hit,
   is felt from gentler impacts than are heard. Rolling is never felt: a hum on it was tried and got annoying. Only on
   the controller in use; the menu, focus loss and unplugging stop it. The strength tunes live in the debug panel, and
   the menu turns rumble on or off (saved in `settings.toml`).

**Tests:** a tap between two ticks; the dead zone's edges, full tilt and diagonals; stick and keys together; focus loss
and unplugging release everything; the menu moves once per tilt. SDL's virtual controller drives them, so CI needs no
hardware. **Checks:** a playtest with the DualSense by the user, plugging and unplugging included; `tools/verify.sh`; one
CodeRabbit review on GitHub (a new subsystem).
**Files:** `kiln/platform` (new `gamepad`, `events`, `platform`), `core/action_map.hpp`, `core/game_loop`, `main.cpp`,
`taw_game.cpp`, `menu`, `hud.cpp`, `run.cpp`, both self tests, README and USAGE.
**Done when:** a course can be started, finished, restarted and followed by the next without the keyboard, the user likes
the feel, and the keyboard plays exactly as before.
**Not in this step:** the light bar, steering by tilting the controller (ideas for later), remapping, a mouse or
right-stick camera. Open afterwards: a run on Windows, and with real controllers
other than the DualSense. The major ones (PS4, PS5, Xbox 360, One and Series; user, 2026-12-23) need no code of their own:
SDL maps them to the same buttons, and the self test runs a virtual one of each.

### Track A: Audio, completed sub-steps

Moved here on 2026-12-24, built and tuned by ear with the user on Linux; the runs on Windows with real audio output are
still open in PLAN.md. The track's introduction, then A.1 and A.2, as they stood:

Sound effects, starting with the marble rolling on wood (GAME_DESIGN §audio, open question 6). Prototyped offline
on 2026-12-14 and judged by ear by the user (HANDBOOK G-047): physical modal synthesis sounded
metallic ("laser"), a noise-and-grain model fitted to a reference recording sounded like a firecracker even with
its spectrum within 2 dB, and a loop with pitch, brightness and random read-head jumps sounded worse than the plain
clip. The chosen design is the simplest one: **a recorded/generated clip as a seamless loop, its volume and
playback rate following the marble's speed** (rate added after the first in-game playtest, G-048). Later sounds (peg and block impacts, checkpoint and finish cues, mover creaks) follow the same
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
    callback smooths them per sample (≈ 8 ms), so 240 Hz updates don't zipper.
- **Fails soft:** with no audio device (CI, headless) the game logs one line and runs silent. The self test forces
  SDL's `dummy` backend with an override hint, so the device and the mixing callback run under sanitizers and on
  Windows CI without any CI change (amended in implementation: no `SDL_AUDIO_DRIVER` env var needed).
- **Game:** gain = 0.3 × (speed / 7 m/s)^1.6 and rate from 0.70× at rest to 1.10× at 7 m/s (since the 2026-12-17
  take, G-054: the volume rose too late to feel in sync, so it ramps earlier, at a lower maximum). Earlier values and why
  they changed: G-049, G-054. The gain is multiplied by a fade to silence below 0.3 m/s; 0 while airborne
  (`ground_contact()`), speed relative to the surface under the marble (a mover it rides doesn't count) and the
  faster of its travel across the surface and its rotation's surface speed (`rolling_speed`, G-052), so sliding
  follows the travel and turning in place the rotation. Muted while the
  menu pauses the game (10.3d). The clip is `game/assets/audio/rolling.wav` (48 kHz mono 16-bit,
  9.455 s, ≈ 0.9 MB; take of 2026-12-17), copied next to the executable by CMake the way level files are.
- **Source:** the clip is generated by us (project audio), so no third-party licence or credit applies.
- **Tests:** self tests for the loop seam (no discontinuity across the wrap), the gain mapping (still, rolling,
  airborne) and the no-device path, none needing a device.
- **Files:** `kiln/include/kiln/audio/{audio,self_test}.hpp`, `kiln/src/audio/{audio,self_test}.cpp`, Kiln's CMake,
  `game/src/{sounds.hpp,taw_game.*,main.cpp,self_test.cpp}`, `game/CMakeLists.txt`, `game/assets/audio/rolling.wav`,
  `.gitattributes`, README.md, HANDBOOK.md, GAME_DESIGN.md (open question 6).
- **Done when:** `tools/verify.sh` and CI are green; the user hears the rolling sound in the game on Linux; it runs on
  the Windows machine with real audio output; no sanitizer, leak or validation reports.

#### A.2 Impact sounds · 🚧 in progress (plan approved 2026-12-14; A-079; per-surface takes and pitch by size, G-054)
- **Goal:** a knock when the marble hits something hard enough: a block, a peg, a spinner, or the floor after a
  jump. Above a minimum impact speed it plays, louder for harder impacts. Three takes per surface, generated by us
  (2026-12-17, replacing the first single wood and steel clips; source takes and retired clips are kept locally in
  the gitignored `game/assets/audio/sources/`): walnut (blocks and spinner hubs, 0.3 s), steel pegs (0.8 s) and
  floor planks (platforms, ramps, movers, spinner arms; 0.6 s), pitched by size (below). Converted to 48 kHz mono,
  trimmed, leveled to the same peak so the impact speed alone sets the volume, and picked per knock without repeating
  the last take. Steel and walnut are damped at load (`kiln::damp()`: τ 0.3 s and 0.1 s) so they ring shorter.
- **Detecting impacts in the game, from the marble's velocity** (no Kiln physics change): each tick, the change of
  the marble's velocity over the step, less what gravity and the player's push account for. Rolling, flying and
  riding a mover change it by a few cm/s per tick; an impact changes it at once by (1 + restitution) × the closing
  speed (a 2 m/s bump into a block ≈ 2.6 m/s, landing from a 0.3 m drop ≈ 3 m/s). Above a per-surface threshold
  (wood 2.5 m/s at 0.8× volume, steel 1.2 m/s at 0.5×, raised in a 2026-12-17 playtest, G-054; G-049: at a shared
  0.8 the wood knock fired on plain rolling over ramp feet and bump crests, whose direction change alone reaches
  that) it triggers, at most once per ≈ 80 ms (Jolt may spread one impact over two steps). It covers every surface
  and moving pieces alike. **Which surface:** at the impact the game checks whether the marble is against a peg
  (within 5 cm of touching it), else against a walnut box (a block, or a spinner's hub posed by its body that tick;
  its cherry arm knocks as plain wood), *and* whether the impact's push points away from that piece within 32°
  (G-054: a marble falling off a block lands on the floor right beside it, pushed up, and must knock as floor).
  Steel or walnut if both hold, else floor. The physics' deepest contact would often be the floor the marble rolls on
  as it hits a peg, so geometry decides; a contact listener in Kiln (material per contact) waits until more
  materials need it. Rolling fast over a ramp's edge also changes the velocity at once; if that knocks too often,
  the threshold or a check against the ground normal handles it.
- **Volume** rises with the impact speed from the threshold to a maximum at a hard hit (≈ 6 m/s); the pitch doesn't
  follow the speed (pitch sweeps sounded synthetic, G-049). It follows the size of what was hit instead, fixed per
  knock (`knock_rate()`, `AudioDevice::play(sound, gain, rate)`; 2026-12-18 playtest, G-054): pegs by radius (the 0.15 m peg
  as recorded, never higher, down to −7 semitones for the 0.5 m one), walnut by thickness (0.4 m as recorded,
  ±4 semitones); the floor plays as recorded.
- **Engine:** `AudioDevice::add_sound()` registers a clip before start(); `play(id, gain)` from the game thread
  pushes a trigger into a fixed-size lock-free single-producer queue the callback drains into a small pool of
  one-shot voices (4; the oldest is cut short, with a 5 ms fade, when all are busy). No locks or allocations on
  either side.
- **Tests:** the queue (order, full queue drops), a one-shot plays once and goes silent, the pool's voice stealing,
  and the game's impact detection on synthetic velocities (rolling, flying, a bump, a landing, a double step).

#### A.3 Checkpoint and finish sounds · ✅ done (2026-12-23)
- A chime when a checkpoint's flags turn green (once per checkpoint and run) and a short piano flourish on the finish
  line, played as recorded through the one-shot voices. Generated by us; converted to 48 kHz mono, trimmed and leveled
  to the knocks' peak. Gains are in `game/src/sounds.hpp`, with sliders in the debug panel (F1). Both play at 0.6 (user, 2026-12-23).

#### A.4 Moving pieces and wind · ✅ done (2026-12-30, with the user's clips; HANDBOOK G-130)
- **Spinners** (`spinner.wav`, its own swishes evened out) and **disks** (`disk.wav`): loops on 4 and 3 voices, louder and higher the faster they turn. A spinner is half
  as loud with its arm pointing away; each has a pitch slightly its own. The first version, single swishes cut from the clip, was too short and faded too much (user).
- **Blocks** that slide or rise (`whoosh_1..3.wav`) and **lifts and shuttles** (`deck_short.wav`, `deck_long.wav`, whichever needs less stretching): one whoosh a move.
  A mover at least 0.6 m tall is a block, a lower one a deck to ride.
- **Wind** (`wind.wav`): faint, always playing, the menus included, silent while the window is minimized.
- **Kiln:** one-shots in two groups (`SoundGroup`), so these never cut off a knock or a chime; up to 8 at once in each, not 4.
- `F1` has a loudness for each. The code is in `game/src/sounds.hpp`; `taw --self-test sounds` checks that they are on time.

### Step 15: Course generator (completed sub-steps)

- **15.4a Measure first.** ✅ done (2026-12-27). `--generator-sweep` also reports, per difficulty: time, length, average and top speed, the share of the time below 3 m/s, corners,
  and how many sections two courses share. Its numbers for today's generator are the baseline. No course changes.
  Files: `course_driver.*`. *Done when* the baseline is in PERF.
  - *As built:* one table row per difficulty, over the courses that didn't fail, driven the safe way. "Corners" are the route's turns of more than 60
    degrees, so the ones inside forks and loops count too. Shared sections are counted between each course and the next of its difficulty, whatever
    their order. The generator now lists a course's sections (`GeneratedCourse::sections`); the courses themselves are unchanged.
- **15.4b The driver and the fall check jump** ✅ done (2026-12-28) (was 17.5). A route point can ask for a jump; the driver uses the game's own jump rules, moved out of
  `TawGame::tick()` so both share them. `find_skip()` also jumps off the track in every direction, at 5, 8 and 11 m/s, and the generator's own
  check (`can_fall_onto()`) reaches as far. No skip may pass a checkpoint. Files: `course_driver.*`, `course_generator.*`, `taw_game.cpp`, `marble.*`,
  the generator's self tests. *Done when* a sweep shows no jump that skips more than G-116 allows, and none past a checkpoint.
  *Built* (2026-12-28; the first version "plays fine", user): a sweep of 1500 has no failure. Of today's courses, a jump at 8 m/s skipped too much
  in 85 of 100 and a plain fall got past a checkpoint in 32 of 100 (HANDBOOK G-124). Not 11 m/s in every direction, as planned: each route point
  knows the fastest a marble gets there, and the check uses that along the course. The price: more room to fit in.
  Added after that playtest: a course draws how many of its difficulty's sections it holds, from half to all, so lengths differ (at difficulty 3 the
  driver takes 47 to 120 s) and two courses share about three quarters of their sections, not all; `N` on a random course makes another of its difficulty.
- **15.4c Runs, at difficulty 3 only, as a trial.** ✅ done (2026-12-28) The Speed and Jumps themes: long descents (15 to 25 m), a halfpipe, a kicker with a gap, a hole right across,
  hurdles. Speed is carried from one section to the next, so a section knows how fast the marble arrives. The square a course must fit in goes: a
  halfpipe of 30 m hardly fits its 42 m; runs turn back beside or under each other instead, so a course still isn't a straight line.
  *Done when* average speed is at least half again the baseline, the driver finishes 200 courses on both routes, and the user finds it fun.
  First playtest (user, 2026-12-28): the right direction, but not the only type of course (the other themes are 15.4d); wider gaps behind ramps,
  so that they take the jump button; more shapes of platform (S, C, smooth hills) and more obstacles, as long plain platforms were just rolled
  along. Second round (2026-12-28; the user: "pretty good"): descents and flats are made of stretches that each have a shape or an obstacle (pegs,
  gates, lanes round a hole or wall, notches, plates that step aside, narrows, breaks); new sections weave, hills, chute and curve, with two new level pieces,
  `[[bend]]` and `[[hill]]`; no marble crosses a kicker's gap without a jump, however fast (self test).
- **15.4d1 Timing and Precision, at difficulty 3.** ✅ done (2026-12-28) Runs as now, with these sections; a slow run may start with a shorter descent. The theme goes into the
  course's name. The driver learns to hop an arm and to jump onto and off a moving deck, and the skip check to set off from a deck, which it leaves out today.
  *Done when* 200 courses at difficulty 3 are finished on both routes, two in a row share under half their sections (54% now), and the user finds both themes fun.
- **15.4d2 Height, at difficulty 3.** ✅ done (2026-12-28) The fork becomes rarer and wider, for a marble that arrives at speed. *Done when* as above, and each theme is told apart from
  its first run without reading the name.
- **15.4e1 A faster marble.** ✅ (built 2026-12-30, approved 2026-12-30) Push 5 → 7 m/s², its top speed 8 → 11 (about 10 m/s on the flat instead of 7.3), cornering 1.5 → 3, and more of the push as
  assist, so it keeps its grip. First guesses: the user can try them on any random course with `F1`. The numbers become the level's own
  (a `[marble]` table in its file), and the generator, the driver and the fall check work from them instead of from the constants. Everything
  that moves gets faster by the same share. The five courses and their records keep today's marble.
  *As built:* those numbers, with an assist of 2.5. Disks, spinners, sliders and gates are a quarter to a third faster; lifts and ferries are not, as the marble slid off
  faster ones. Checkpoint platforms are 13 m long on Insane: 7 m could be jumped over. The driver's five tries came along from 15.4e2, over the whole course instead of
  between checkpoints, and the sweep counts the courses that needed them.
  *Measured* (260 Insane courses on Windows, 2026-12-30): 6.05 m/s on average (it was 5.10), 12.9 m/s at the fastest (11.1), 74 s and 446 m; one course not
  finished (5-46, at a loop). Bare track is up from 38 to 42%, for 15.4e2 to fill. A course takes about 0.6 s to generate on its own (it was 0.35).
- *Jumping downhill* (user, 2026-12-30: "way too high when you are on a downwards slope"): the jump cancelled the speed down the slope, so it rose metres above it.
  It is 0.5 m above the slope now, on every course. Level 3's gap behind a ramp needed about 6.5 m/s after that: 3 m instead of 4, revision 10 (user's yes);
  its medal times are from the old layout.
- **15.4e2, first part** ✅ (built 2026-12-30 after the first playtest, approved 2026-12-30; Insane only):
  - *rails* are two or three short pieces, straight, an S or a bend, with a gap to jump between them (the broken wire below);
  - *holes*: a labyrinth board is 2.3 m wide with a hole every 3 m, left and right in turn, so no straight way leads through; in curves they always change
    sides, with 0.75 m left beside them (1.2 m); lanes beside a hole are 0.8 m wide, without rails;
  - *no waiting*: spinners, sliders, gates and the rope are met at speed, without the 5 m to slow down on; lifts, ferries, shuttles and disks still have it;
  - blocks sweep across the long descents; gaps are 0.71 to 0.92 of a jump, those between rails 0.72 to 0.84; one checkpoint, halfway.
  *Measured* (Windows): the driver falls about 22 times a course over both its ways, against 0.0 on 1 to 3 and 0.2 on 4; 6.2 m/s; 36% bare. 6 of 128 courses it can't
  finish, most at a row of spinners or on a long descent: either not possible or beyond it. 1 to 4 are as they were, and all 800 of theirs finish.
  Open: those 5%, and the bare track.
- **15.4e4 A sound of its own for the wire rails.** ✅ (built 2026-12-30 with the user's clip, `rolling_steel.wav`; approved 2026-12-30) It replaces the
  rolling on wood while the wires hold the marble, quieter than wood, and gets louder and brighter with its speed
  (a low pass that opens, `LoopVoice::set_cutoff()`); it speeds up slowly up to 13 m/s, as
  a faster climb sounded synthetic and none disconnected (user), and swells at each tie the marble passes.
  Its rate follows how fast the marble turns, and sliding (steel grips little) makes it louder and brighter. `F1` has its loudness.
  It sounds on for up to 0.25 s in the air, as a marble on a rail skips. The loop on wood follows the marble the same way (user, 2026-12-30),
  and both swell once in each turn of the marble: hearing how fast it rolls matters most, then the sense of speed (user).
- **15.4e3 The track falls away behind the marble**, its plan and 15.4e3a ✅ (built and approved 2026-12-31; 15.4e3b is in PLAN) (plan approved by the user 2026-12-31; before the rest of 15.4e2, for a sense of urgency; takes in 15.2's trial). Goal: on Insane the
  wooden pieces shake and drop one after another from behind, with everything on them, and whoever is slow goes down with them.
  - *One clock.* The level file's `[collapse]` table holds the settings and the route as timed places (`ways`, from the route's own speeds, so it goes faster down a slope, as the marble does). Every piece
    falls at the time of the place nearest to it. A clock runs through them; a piece shakes for about 0.5 s, then drops. The further ahead the
    marble gets, the faster the clock runs, so being quick doesn't end the chase (user, after trying one that ran evenly); it starts 1 s after the marble leaves the start.
  - *Checkpoints* are a breather (user): they stay up, and the clock waits there until the marble leaves. After a fall the course is as it was at that checkpoint: all
    before it gone, all after it back. A restart puts back all of it.
  - *Pieces* of about 1.5 m, halfpipes 3 m: long platforms, descents and curves are cut when the level loads, so the file and the generated layouts stay as they were. Rails, blocks, pegs, wire rails,
    shuttles, spinners and disks take the time of the track they stand on or follow, and drop with it.
  - *Physics: no falling bodies.* The level stays one static body, as Jolt smooths seams only inside a body; hundreds of small ones could make the marble hop at
    each seam. A dropped piece's shape is switched off instead: Kiln gets a way to do that for one shape of a body (Jolt's `SimShapeFilter`, which its
    continuous collision asks too, and a cleared contact cache, or a marble at rest would stay on nothing). The fall is only drawn: gravity
    and a little tilt, from the clock. Falling pieces don't push the marble.
  - *Drawing: nearly free.* The level's indices are sorted by falling time, so what still stands is one range and one draw, as now. Only the pieces falling at that moment
    (about ten) are draws of their own, from places reserved at load: no allocation in play. A cut course has up to about 1800 planks, so Taw's mesh pool is twice Kiln's default (26 MiB).
  - *Heard more than seen:* the camera looks ahead, so the falling is mostly behind it. Cracks and knocks from behind, louder as it gets nearer, and the shaking under the marble,
    carry the urgency; rumble too on a controller.
  - **15.4e3a A rough version to play** on Insane: Kiln's switch with its test, the timed route and the cutting, the clock, the drop, the shake and existing knocks as sound; the
    settings in the F1 panel. The user judges whether it is fun before anything more is built.
  - **15.4e3b The rest, if it is:** sounds of its own, rumble, the test driver racing the clock (its tries put the clock and the pieces back too), a new generator version
    with its digest and sweep, PERF, GAME_DESIGN, HANDBOOK.
  - *Done when* no course of a sweep of 1000 is impossible with the falling on; a tick and a frame cost no more than now within the noise (measured before and after); no allocation in play;
    a respawn and a restart put everything back (self test); and the user finds it urgent, not unfair.
  - *Risks:* more cuts mean more seams. Sections with something to wait for need enough slack. Where the track passes over itself, pieces fall
    through what is below: only drawn, but it may look wrong.
  - *Files:* Kiln's `physics` and its test; `level`, `course_generator`, `course_driver`, `taw_game`, `debug_panel`, `sounds`, a new `collapse` with its test.
  - *As built,* after the user's playtests: head start 1 s, the clock speeds up by 0.8 for each second the marble is more than 1.5 s ahead (4 times at most). Generated courses run at 0.9 of
    the route's pace, with half as much time again on steel rails, which couldn't be outrun. Track with holes is laid of short planks (1.4 m) that fall one by one, and wide
    platforms are cut across too: whole boards broke into long splinters. Planks tilt as they fall; pegs, lifts and shuttles spin evenly, each its own way; spinners and disks stop
    turning and wobble. Sounds of its own came early (12 wood knocks, 3 of steel, 5 creaks of the standing track), layered, without deep bass.
  - *Measured* (Linux, 40 Insane courses): the longest falling piece is 3.7 m corner to corner; at most 789 pieces, 173 000 vertices, 805 000 indices and 2025 shapes a course.
    The time of a tick and a frame during a collapse isn't measured yet.
*Found on the way:* on Windows 5 courses of 1000 fail (5-220 and 5-270 at a loop, 5-705 and 4-849 on a long descent, 4-924 at a hole), against 3 in the
sweep above. The two on 4 are still there after 15.4e1, which leaves difficulties 1 to 4 as they were.
- *The courses it couldn't finish* (2026-12-30): 6 of 200, most of them the generator's doing. Gaps were made for a speed the marble doesn't have there (12 m/s for
  9: `leaving_pace()`); arms behind a ride were timed for a crawl of 2.6 m/s, too slow to get between them (`passing_pace()`); obstacles on a slope came every
  7.6 m however fast the marble was (`rows_apart()`); a row of spinners had 4.5 m before its first arm. The driver learned to hesitate, as a player does.
- *After a fall the camera looks along the course* (user), and `C` swings it there: the way the marble crossed its last checkpoint.

### Step 16: A camera the player turns (completed sub-steps)

Merged as #149 (2026-12-24).

- 16.1 🚧 built, playtested and approved on Linux (2026-12-24), Windows run open: **right stick and `Q`/`E`:** left and right only; the pitch stays automatic. The push follows the heading the player set.
  A course starts at its `camera_yaw`; `R` goes back to it, a fall keeps the player's heading, and `C` or a click of the right stick swings
  back. The debug fly camera keeps `Q`/`E` while it is on. Files: `game/src/camera_turn.hpp` (new), `taw_game.*`, `probe_anchor.hpp`,
  Kiln's `gamepad`, `virtual_gamepad` and `follow_camera`, their self tests. **Done when:** checks are green, and the user has
  played it on both devices and likes the turning speed.
- 16.1b ✅ playtested and approved on Linux (2026-12-25), Windows run open: **`Q`/`E` in steps:** a tap swings the camera 45° and stops, quick taps
  add up, and holding the key does no more; the right stick turns freely as before. Files: `camera_turn.hpp`, `taw_game.*`, the self test.
- 16.1c ✅ playtested and approved on Linux (2026-12-25), Windows run open: **`WASD` rolls and the arrows are the camera's,** turning and tilting it while held,
  as the right stick does; `Q`/`E` are free. The tilt adds to the camera's own pitch, from about 9° down behind the marble to nearly straight above it.
  `C`, a click or a restart levels it, a fall keeps it. Files: `camera_turn.hpp`, `taw_game.*`, Kiln's `follow_camera`, `window` and `events`, their self tests.

### PLAN.md's summaries of Steps 10 to 14, as of 2026-12-24

The short versions that stood in the live plan until its clean-up; the full specs are above. Their open items were moved
into PLAN.md's "Open checks", except the cost of screen-space reflections, which Step 13 removed.

#### Step 10: More levels and new pieces · 🚧 in progress
Goal: a small set of courses worth replaying for a time, with the pieces a wooden marble track wants: rails,
round pegs, checkpoints and banked surfaces. Split into sub-steps, **one PR each**, levels first so difficulty
is tuned by playtest before new code depends on it.

**Done** (full specs archived verbatim in [plan-history.md](#step-10-more-levels-and-new-pieces-completed-sub-steps)):
- 10.1 levels 2 and 3 (#44) · 10.1b camera framing from velocity (#52).
- 10.2 moving platforms and obstacles (✅ 2026-12-18): playground (#50), kinematic bodies (a), shuttle and lift (b),
  spinner (c), steel pegs and metal (d), rails and banked platforms (e, #97), SSR (f), reflection probe (g), sky and
  clouds (h), `--benchmark` (i), grazing-angle filtering (j), TAA (k), FIFO without blocking input (l).
- 10.3 checkpoints, game UI and progression (plan #100): checkpoint pads (a), saved progress (e), finish card
  (f, #107) and course revisions (g, #110) are done. Debug menu (b), HUD and Kiln `ui` (c), and course menu and
  in-process switching (d) are built and playtested on Linux (2026-12-19), not done until their Windows runs.
- 10.7 ghost of the best run (✅ 2026-12-20, #115; G-107, G-108): the best run replays as a faded, blue-tinted
  marble on the run clock; `G` and the menu toggle it; tuned runs save nothing; every record was wiped.
- 10.8a checkpoint and finish lines (✅ 2026-12-20, #116; G-109): checkpoints and the finish are lines across their
  platform's full width, crossed by a swept test, drawn as a band with a flag at each end (restyled in 11.4); every
  course's records were wiped again. Open: its Windows real-GPU run.
- 10.8b splits (✅ 2026-12-20, #117): crossing a checkpoint the ghost took shows the split to its time there under
  the HUD clock for 4 s (green ahead, red behind, grey even); the finish card shows the split against the previous
  best unless the finish is a record. Open: its Windows real-GPU run.
- 10.9 course revisions in the level files (✅ 2026-12-21, #121; A-102): each course's `revision` key, read at
  startup, judges its saved best and ghost, so a redesign is level-only (A-101's skips); ghosts are named by revision.
- 10.1c level 3 rework (#109), 10.4 level 4 "Full Tilt" and 10.6 level 5 "Halfpipe" (#113) (✅ 2026-12-21): all five
  courses are playtested and approved by the user. Later, if playtests want them: curved channel turns, a
  funnel/bowl, a seesaw, and surface types (felt, polished varnish).
- 10.5 medal times, 10.10 difficulty rating (✅ 2026-12-21; G-110): gold, silver and bronze per course and a hidden
  medal for beating the creator's time, from each level file's `[medals]`; the user's 1-5 `difficulty` in the course
  menu. Later: a special marble for all hidden medals. Open: their Windows run.

**Still open from the done work:** runs on the Windows machine's real GPU of 10.2g (reflection probe), 10.2k (TAA), 10.3b (debug menu),
10.3c (game UI), 10.3d (course switching), 10.7 (the ghost's transparent draw) and 10.8a (the line bands and rods), before 10.3 is called ✅. Unmeasured costs: 10.2f's SSR march and
second capture on their own (the same view with them off), and 10.2k's TAA cost with the marble rolling in play. Deferred from 10.3: the UI's final look
(Step 11), a settings menu, gamepad navigation, checkpoints in levels 1–2, saving the marble seed or settings.

#### Step 11: Look pass · 🚧 built and approved on Linux (2026-12-22), Windows runs open (plan approved 2026-12-21)
Goal: the game UI looks as crafted as the courses (GAME_DESIGN §8, the logo): **slate panels in a thin wood frame**
(user's choice over full wooden boards: text reads better on slate), brass for selection and key hints. Panels are
drawn procedurally by Kiln's UI shader, icons come from small PNGs: no new library, still one draw call. One PR per sub-step, each
look approved by the user in the game.

- 11.1 materials, HUD, medals and menu look (✅ 2026-12-22; A-103; [archived](#step-11-look-pass-completed-sub-steps)):
  slate plates in walnut frames, Fira Sans SemiBold headings, medal icons, a short finish card ("Course complete!"), the
  menu under a carved "taw", and splits listed for the whole run. Falls are shown nowhere in the UI. Open: its Windows
  real-GPU run.
- 11.2 finish moment (✅ 2026-12-22; [archived](#step-11-look-pass-completed-sub-steps)): the finish card
  fades in and rises, then the medal drops onto it, 0.75 s in all; the keys work from the first frame. Open: its Windows
  real-GPU run.
- 11.3 menu mouse (✅ 2026-12-22; [archived](#step-11-look-pass-completed-sub-steps)): moving the mouse
  selects the menu entry under it, a left click activates it. Open: its run on Windows.
- 11.4 flags and lines (✅ 2026-12-22; A-104; [archived](#step-11-look-pass-completed-sub-steps)): the
  courses' flags look like the HUD's icons, on capped wooden poles, and their cloth ripples in the wind; the finish line
  is checkered, a checkpoint's a thin plain line. Open: its Windows real-GPU run.
- 11.5 vibrant sky and wood (✅ 2026-12-22; A-105, F-054; [archived](#step-11-look-pass-completed-sub-steps)):
  a deeper blue sky, clouds with volume, richer wood whose grain shows under direct sun, a mild contrast and saturation
  look, and finish and checkpoint lines that don't blink at a low angle. Open: its Windows real-GPU run.
- 11.6 marble, glass and steel (✅ 2026-12-22; G-055, F-055; [archived](#step-11-look-pass-completed-sub-steps)):
  sharp, folded ribbons with stripes, filigree, cores and outer threads; an inner reflection, dispersion and focused
  sunlight in the glass; a 25% stronger sun; turned steel pegs that don't mirror a distant marble. Open: its Windows
  real-GPU run.

Not in this step: a settings menu, gamepad navigation.
**Done when:** the user approved each look in the game; screenshots at 720p, 1080p and 4K hold up; the UI's GPU cost is
measured before and after; `tools/verify.sh` and CI are green.

#### Step 12: Depth · ✅ done (2026-12-23; plan approved 2026-12-22); open: Windows real-GPU runs
Goal: the courses look deep and solid: dark joints between planks, and pieces that sit on the floor instead of floating
over it. The materials are already physically based; what was missing is light being *blocked*. No texture files and no
new library. One PR per sub-step, each look approved by the user in the game; collision, and so times and ghosts, don't
change.

- 12.1 joints, distant planks and marble contact (✅ 2026-12-22; A-106;
  [archived](#step-12-depth-completed-sub-steps)): dark joints between planks that hold up at a distance,
  more grain on distant planks, a contact shadow under the marble. Open: its Windows real-GPU run.
- 12.2 screen-space ambient occlusion (✅ 2026-12-22; A-107;
  [archived](#step-12-depth-completed-sub-steps)): soft shade where blocks, pegs, ramps and spinners meet
  the floor. Open: its Windows real-GPU run.
- 12.3 grain relief (✅ 2026-12-23; G-112;
  [archived](#step-12-depth-completed-sub-steps)): the grain tilts the normal, and every board has its own
  arches, ovals and uneven rings. Open: its Windows real-GPU run.
- 12.4 sharper sun shadows near the marble (✅ 2026-12-22; A-108;
  [archived](#step-12-depth-completed-sub-steps)): a second, near view of the sun, so shadows start at
  their casters' feet and the marble's ribbons show in its shadow, on every course. Open: its Windows real-GPU run.

**Done when:** the user approved each look in the game; GPU cost is measured before and after each sub-step (PERF.md);
nothing shimmers in motion; `tools/verify.sh` and CI are green.

#### Step 13: Remove the old metal · ✅ done (2026-12-23, #138; [history](plan-history.md))
`metal.frag`, screen-space reflections, the reflective pass and the probe's rough lookups are gone; the probe itself stays
for the marble's glass (A-109). Open: a run on a real Windows GPU.

#### Step 14: Controller support · ✅ done (2026-12-23; [history](plan-history.md)); open: Windows and other real controllers
The whole game plays on a controller, beside the keyboard and with nothing to switch: stick and D-pad, menus, restart, next
course, live plugging in and out, hints that name the device used last, and rumble on hits and landings (menu toggle).
PS4, PS5, Xbox 360, One and Series run virtually in the self test. Open: a run on Windows, and with real controllers other
than the DualSense.

### Step 17: A free jump, and courses made for it (completed sub-steps)

- 17.1 ✅ (2026-12-25) **Jump and checkpoint rules.** Files: `marble.*`, `taw_game.*`, `run.*`, `hud.*`, the self test.
  - A jump still counts for a moment after rolling off an edge (0.08 s to start with), as a press just before landing already does. Without it, a late
    press at a gap does nothing and feels unfair.
  - **Checkpoints must be taken, in order.** Today the finish counts whatever was missed. A checkpoint reached with an earlier one missed isn't
    taken: its flags stay red and the HUD says "Checkpoint missed", at the finish too. A fall goes back to the last one taken. This is the
    backstop for big skips; the layout should prevent them first.
  - *As built:* random courses are left out of the checkpoint rule, since falls there may skip sections, checkpoints included (HANDBOOK G-116, G-119).
  - *Added on playtest:* the HUD's panel shows which checkpoints are taken, on every course (user, 2026-12-25).
- 17.3 ✅ (2026-12-25) **The jump for everyone,** only after 17.2 is approved: on by default (`Space`, bottom button), `--jump` removed, runs saved, all bests wiped, a hint
  on the first course. README, USAGE, GAME_DESIGN (pillar 1, the difficulty numbers, what Taw is not) and a HANDBOOK entry that supersedes G-115.
  - *As built:* the user asked for it before 17.2, as runs with `--jump` couldn't set a record. The hint and the difficulty numbers stay open in PLAN.
- 17.2 ✅ (2026-12-25) **Level 3, The Gauntlet, reworked first,** to see how a course for the jump plays. Built (2026-12-25), approved by the user in play the same day. Files: `level3.toml`
  (revision 8), its menu picture, GAME_DESIGN's roster.
  - *The big skip* (user, in play): a jump off the ramp after the first descent skipped half the course, because the course turned back and its second half lay
    straight ahead. It now carries on to the right instead. Checked with a jumping test marble: 76,000 jumps from all over the course, none from the first corner
    gets past the landing with checkpoint 1.
  - *Block field:* a slalom round walls the marble can't clear (1.2 m), or a lane of three low hurdles to hop in rhythm, about 3 s faster.
  - *Wall-ride* with a gap in its floor; *hole* 3 m long with the ledge as the slow way round; *gap* 4 m, needs speed and a jump; *bridge* of low beams and gaps by
    turns. Two checkpoints: the landing before the wall-ride, and behind the hole.
  - *A shortcut made for jumping:* three pads from the landing to checkpoint 2, about 4 s faster.
  - **Done when:** the user finds level 3 with the jump clearly better than without, and it isn't too easy. If not, rethink the
    layout before the other courses.
- 17.4, level 1 ✅ (2026-12-26), from 17.4 "The other four courses":
  - **Level 1, First steps** (plan approved 2026-12-26; built, approved by the user in play the same day). It stays very easy and about as long; the jump comes in three steps, each safe before it counts:
    1. *A hurdle to hop:* a 0.3 m bar across the wide platform after the first ramp, in place of its block, with a way round it. Missing it costs nothing.
    2. *A small gap with a floor under it:* the drop onto the wide landing becomes a 1.2 m gap onto a lower platform. Too short a jump, or none, rolls down
       onto a catch slab with a ramp back up.
    3. *A real gap:* 1.5 m, about 2.5 m/s, in place of the hole near the end, with a bridge beside it for those who won't jump.
    The narrowing bridges and the slalom stay; the slalom's blocks grow to 1.2 m, so they can't be hopped.
  - ~~*The hint:* "Space  Jump" near level 1's first hurdle.~~ Built, then replaced by the tutorial (user, 2026-12-26); `[jump_hint]` goes again.
  - *The tutorial* (user, 2026-12-26; plan approved the same day; built, approved by the user in play the same day): a short level of its own, about 40 m and half a minute, that shows the controls in stages, one at a time:
    1. *Roll:* a wide, straight platform. "W A S D  Roll".
    2. *Camera:* the track turns right, so looking that way helps. "Arrow keys, mouse  Look around", then "C  Back". Done once the camera has been turned.
    3. *Jump:* a 0.4 m hurdle right across, then a 1.2 m gap. "Space  Jump".
    Each stage starts at a checkpoint, so a fall repeats only that stage. A stage's text is ticked off when the player has done it, and never blocks the way.
    With a controller in use the text names its stick and buttons.
    - *Not a course:* no clock, best, ghost, medal or lock. It starts by itself on the very first start (no saved progress), and is the first entry
      of the menu's courses (user, 2026-12-26; first tried under Controls). After its finish, `Enter` goes on to level 1.
    - *In the level file:* `[[prompt]]` with a `position`, a `radius` and what it teaches (`roll`, `camera` or `jump`), instead of `[jump_hint]`.
    - Files: new `tutorial.toml`, `level.hpp/.cpp`, `hud.hpp/.cpp`, `taw_game.hpp/.cpp`, `menu.hpp/.cpp`, `ui_preview.cpp`, tests, USAGE, GAME_DESIGN.
    - Done when: a test marble finishes it, each stage's text shows and is ticked off with keyboard and controller, a save with progress never starts in it, and
      the user finds that it teaches the controls.
  - *The Controls screen* (user, 2026-12-26): under the main menu, what the keys and the controller's buttons do, side by side, the buttons named after the
    connected controller. Only to read for now; changing them is a later step.
  - Files: `level1.toml` (revision 7), its menu picture, `menu.hpp/.cpp`, `gamepad.hpp`, `level.hpp/.cpp`, `hud.hpp/.cpp`, `taw_game.cpp`, `ui_preview.cpp` (`--ui hud-jump`), tests, USAGE, GAME_DESIGN.
  - Done when: a test marble finishes both with jumps and without one, no jump skips more than one section, and the user finds that it teaches the jump.
- 17.4, level 2 ✅ (2026-12-26), from 17.4 "The other four courses":
  - **Level 2, Switchbacks** (plan approved 2026-12-26; built, approved by the user in play the same day). It was a straight line despite its name; now it
    turns right, then left. The slalom's walls grow to 1.2 m, the speed bumps become two 0.3 m hurdles 4 m apart, and it gets a checkpoint.
  - ~~*First version:* each corner's inside was missing: a 1.5 or 2 m gap to jump, or a strip outside to roll round on, and a ledge past a hole.~~ Rejected by the
    user: the jump was easier and faster, so the corners made no sense.
  - *As built:* solid corners with open edges, and a gap after each on the main line (2 m, then 2.5 m with a side bridge). A 1.6 m pad inside each corner
    makes the shortcut: two jumps past the corner and its gap, 1.2 to 1.3 s faster. Of random lines 0.8% make it, against 25 and 40% by the corner.
- 17.4, level 4 ✅ (2026-12-26), from 17.4 "The other four courses":
  - **Level 4, Full Tilt** (plan approved 2026-12-26; built, approved by the user in play the same day): a hole right across; the shuttle's gap grows from
    3 to 6.5 m, so it has to be jumped onto and off; both spinners get two 0.3 m arms to hop, on a post beside a 2.4 m lane; walls of 1.2 m; the gap at
    speed grows from 2 to 3.5 m; a pad inside the banked corner is the shortcut, about 1 s faster.
  - Of random lines 31% cross the shuttle, 47 and 24% the spinners, 74% the gap, and none of these without a jump. The shortcut: 0.8%.
- 17.4, level 5 ✅ (2026-12-26), from 17.4 "The other four courses":
  - Level 5: **Halfpipe with real halfpipes** (user, 2026-12-26: "more like halfpipes, and actually more useful, we should reach high speeds";
    plan approved the same day). Today's are a flat floor between two straight ramps, and level.
    - *New piece `[[halfpipe]]`:* narrow planks laid round an arc, running downhill. Keys: position (bottom of its upper end), radius, length,
      drop, direction, and the angles it spans (`from`, `to`), so a stretch with walls but no floor is two pieces. Each plank is a tilted box in
      collision, as banked platforms are. Files: `level.hpp/.cpp` (read, write, build), the level self tests, USAGE and GAME_DESIGN's catalogue.
    - *Measured in a throwaway test* (radius 3 m, 24 planks, in at 6 m/s): 20 m level 7.1 m/s, 30 m at 10 degrees 9.7, 30 m at 14 degrees 11.0.
      No bouncing on the joints; a swing keeps its height as well as with twice the planks.
    - *Course:* descent and pegs; halfpipe one (about 25 m at 10 degrees, a hole in its floor); dip; spinner one; checkpoint and pegs; spinner two;
      halfpipe two (about 30 m at 14 degrees, two holes), straight into the kicker and a gap of about 9 m that needs its speed.
    - **Done when:** the marble leaves halfpipe two at 10 m/s or more, the test marble finishes, the final gap can't be made without
      that speed, the full checks pass (this one changes code), and the user likes it in play.
  - *As built,* approved by the user in play: the first version's holes (5 and 6 m) were simply jumped, so they grew to 12, 16 and 18 m, and the pipes to
    32 m at 10 degrees and 63 m at 14. Riding both walls costs speed, so the second pipe is left at about 9 m/s, not 10; the gap is 11.5 m, which
    no test line crossed without a jump. Of random lines 92, 95 and 73% ride the walls; 0, 0 and 5% jump straight across.

### Step 20: Kiln in its own repository (completed sub-steps)

- 20.1 ✅ **Kiln stands alone, still in this repository** (2026-12-29). One PR, no visible change.
  - `cmake/` moves to `kiln/cmake/`; toml++ moves to Taw's own dependencies; `run_check.cmake` takes any executable.
  - `kiln/CMakeLists.txt` gets its own `project()` and version, builds alone when top level, and has its presets. Taw still includes
    `KilnOptions` before adding Kiln, since the linker, LTO, sanitizer and cache settings must reach every target.
  - `kiln/LICENSE`: MIT.
  - `kiln-tests` runs Kiln's topics; `taw --self-test` keeps the game's. `ctest` in Taw runs both until the split.
  - Checked on Linux: `tools/verify.sh`, GCC's build and self tests, and Kiln alone (build and `kiln-tests`, Debug and Release); the same 1567 checks as
    before the move. Windows only by CI. The laptop crashed as the Release tests first started, cause unknown; the same tests pass on the desktop.
- 20.2 ✅ **Nothing of Taw in the engine** (2026-12-29). One PR, no visible change.
  - The UI keeps its drawing but names it by what it does (fill, frame, rim, grain as a parameter), with plain defaults; Taw's colours move to the game.
  - Physics: dynamic bodies from the shapes static ones already take, since most games need more than a sphere.
  - `examples/`: one small scene with no marble (boxes falling on a floor, a camera, some UI text), built and run by `ctest`. It is the
    proof that Kiln works for another game, and the first thing a newcomer reads.
  - Comments: game words out, PLAN references replaced by the reason or dropped.
  - *As built:* `UiPlateStyle` has `fill`, `frame_color`, `mottle` and `grain`; `relief_text()` replaces `carved_text()`; Taw's slate, wood and brass are in
    `game/src/ui_style.hpp`. `add_dynamic_body()` replaces `add_dynamic_sphere()`, so there is one way to add each kind of body. HANDBOOK references stay in
    the comments, as the entries move with Kiln (20.3).
  - Checked: 19 UI previews and the 6 benchmark views match the build before, within the difference between two runs of the same build. Take such
    pictures one run at a time: runs side by side shift their timing, and the differences grow about a hundredfold.
- 20.3 ✅ **Published to `hyzor/kiln`, and checked to stand alone** (2026-12-29, #184).
  - *Publishing:* `.github/workflows/publish-kiln.yml`, on a push to `main` that changes `kiln/`, and by hand: `git subtree split`, then a plain push, never
    forced. Its deploy key can only write to `hyzor/kiln` and is a secret of the `publish-kiln` environment, which only `main` may use. Commits from before
    20.1 lack the CMake files, which were outside `kiln/`.
  - *Alone in CI:* `build (clang release)` also builds a copy of `kiln/` outside the repository and runs its tests (35 s in CI's container on the desktop PC,
    without a compiler cache).
  - *Words:* the ctest test `kiln-neutral` (`tools/check_kiln_neutral.cmake`) fails on Taw, a marble, a course, PLAN or a path into `game/`.
  - *`kiln/README.md`:* what Kiln is, building it, starting a game from the example, and that changes and issues go to `hyzor/taw`.
  - *Result:* the merge published 120 commits by itself, the tree equal to `kiln/`. A fresh clone built without warnings of ours in Debug and Release in
    about a minute each, fetching its dependencies, and passed both tests (Linux). In CI the step for Kiln alone took 2 min with an empty cache.

### Step 18: icons, frames and medals (from PLAN 18.7 to 18.9)

- 18.7 ✅ done (2026-12-31, #195) **Crafted icons** (look chosen by the user, 2026-12-31)**:** the icons become small objects of maple, walnut and brass, like the
  courses, made with the `icon` command in DevNotes (`_shared/game-icons`). They replace the stopwatch the user didn't like, and the menu gets some.
  - *In the game:* the stopwatch and the flags (red, green once taken, checkered) are swapped, at the same sizes and places.
  - *On Main:* an icon before each entry: all in the one wooden style; the only glass is the marble on the Courses track (user).
    The other screens keep their rows of text, as a course, a difficulty or a switch says more in words.
  - *Files:* `game/assets/icons` (the PNGs, their README, the old sources out), `tools/ui_icons.cmake` (only the medals, arrow and padlock are cut or
    drawn there from now on, and the green flag coloured), `icons.hpp`, `game/CMakeLists.txt`, `menu.cpp`. Nothing in Kiln changes.
  - *Not in it:* pause, sound and music are made and approved, but nothing shows them: they come with the volume settings. The medals, the arrow
    and the padlock keep their look until the user has seen these in the game.
  - *Done when:* every icon reads at a row's height at 720p and 1080p, a menu frame still allocates nothing, `tools/verify.sh` passes, and the user
    approved it in the game.
- 18.8 ✅ done (2026-12-31, #196) **Black-grey slate and walnut frames** (user, 2026-12-31)**:** the menu's screens and the finish card are a darker slate in a dark walnut
  frame over twice as wide, its grain and mitres in sight. The race panel and the notices match, in a narrower frame; the course shows through the
  race panel less than before, or its slate looks blue. Tried in the game and turned down: green felt, navy felt, dark walnut boards, black marble.
  - *Files:* `ui_style.hpp` (the look), `menu.cpp` and `hud.cpp` (the spacing), Kiln's `ui.frag`: a frame with `grain` is carved wood, with
    growth rings, fibres, pores and joints at the corners.
  - *Done when:* every screen fits at 720p, 1080p and in a narrow window, the cost is in PERF.md, `tools/verify.sh` passes, and the
    user approved it in the game.
- 18.9 ✅ done (2026-12-31, #197) **Crafted medals** (chosen by the user, 2026-12-31)**:** gold, silver and bronze coins in a thin walnut ring, and the creator's in emerald
  green with a glass marble. Turned down: solid metal without wood, and metal on a walnut face. The discs in rows of text are the same coins.
  - *Finish card:* one headline instead of up to three lines of praise (user): the creator's time, a record or the course complete.
  - *Files:* `hud.cpp`, `game/assets/icons` (the pictures, their README, the old sources out), `tools/ui_icons.cmake`, `icons.hpp` (the medal is a little wider).
  - *Done when:* the four metals are told apart in a row at 720p, `tools/verify.sh` passes, and the user approved them in the game.

### Step 21: brass (from PLAN 21.1)

- 21.1 ✅ done (2026-12-31) **The bumper** (plan approved by the user, 2026-12-31)**:** a thick, low post, as in a pinball machine, that throws the marble straight away
  from itself. A steel peg gives back at most 70% of the speed it is hit with; a bumper gives speed, however gently it is touched.
  - *The piece:* `[[bumper]]` with `position` (the centre of its foot, as a peg's), `radius` (0.45 m) and `kick` (6 m/s). 0.85 m high, so the marble's middle
    always meets its upright side; its collision is a peg's cylinder.
  - *The kick:* a function of its own, called after each physics step by the game and by the test driver alike, so both play the same.
    - When the marble touches the side, its speed away from the post's axis becomes `kick`, or stays what the bounce left if that is more. It is *set*,
      never added: bumpers close together can't build up speed without end.
    - Level only, never up. Its speed along the side stays, so a glancing hit still turns the marble the way one expects.
    - The marble's spin is turned to match, or grip would take about half of the kick back (from 5 m/s in, 6 out ends near 3).
    - On top it is an ordinary post: landing there kicks nothing. Only a marble that was moving towards the post is kicked, so none is kicked twice.
    - The lift it gets from climbing the brass by its spin is taken away: without that, the third kick between two bumpers threw it over the top.
  - *The look* (user, from concepts): a pinball bumper that looks dangerous. A black post and foot, deep reflective brass rings and a red lamp that
    pulses. At a hit the ring shoots out and springs back within 0.25 s, and the lamp flares. Drawn only: the collision doesn't move. Turned
    down: more brass, a slim steel post on a walnut foot, a striped post.
  - *The sound* (user): a mechanical thunk with a short cling; a bell was turned down. A sharp tap on the controller.
  - *Stripes* (user): spinners, disks and gates (blocks that come up through the floor) are enamelled steel in black and yellow; stripes on wood were turned down.
  - *Disks* (user): they pull the marble along harder (`kDiskDrag`). Up to 3 m/s² was too strong, 1.8 is right.
  - *Steel sounds* (user): a spinner, a disk and a rail each have a hit of their own; a new roll on the rails that follows how fast the marble turns, also
    when it leans on one wire (HANDBOOK G-133).
  - *Playground:* stations for bumpers, disks, sliders, gates and a wire rail. A level whose track doesn't fall may have 2900 pieces instead of 1400.
  - *Done when:* the user has played it and likes how it kicks, looks and sounds.

## Step 22: Particles (from PLAN 22.1)

- 22.1 ✅ done (2027-01-01) **The system and its drawing:** `kiln/render/particles.{hpp,cpp}`, `particle.{vert,frag}`, the pass in `renderer`, a GPU timing of its own, a
  burst in `examples/falling_boxes`. Tests: particles die on time, a full system stays within its size, the same seed gives the same result, and the
  GPU draws one where expected and hides one behind a wall.
  - *Done when:* the verify wrapper passes without validation messages, and the cost of a full system is measured and in PERF.md.

## Step 23: Kiln in parts (from PLAN, 23.1)

- 23.1 ✅ done (2027-01-02) **Kiln in parts.** Targets and options as above, and an example `minimal` (a window and a turning box) on `kiln::render` alone.
  *Done when* `minimal` configures without downloading Jolt or ImGui, CI builds it that way, its size is in PERF.md, and Taw passes unchanged.
  *As built:* SDL's 2D renderer, GPU layer and camera are off in every build, as nothing uses them (0.6 MB less). CodeQL's list of Kiln's object folders follows
  the parts.

## Step 23: Kiln in its own repository (from PLAN, 23.2)

- 23.2 **Kiln in its own repository** ✅ done (2027-01-02) (plan below approved 2027-01-02, with the submodule). *Done when* both repositories' CI is green, and Taw builds and passes
  its verify wrapper from a fresh clone. The steps below then move to Kiln's plan.

### 23.2 in detail: the extraction
**Starting point:** `hyzor/kiln` already holds `kiln/` with its whole history, published after each merge, so nothing has to be rewritten. What it lacks is
everything a project needs around its code: CI, tools, agent rules, plan, handbook. Since 2026-12-29, 6 of the 8 commits that changed `kiln/` also changed
`game/`; each of those would now be two PRs. That is the price of the split.

**Decisions** (approved by the user, 2027-01-02):
- **Taw takes Kiln as a submodule at `kiln/`,** not through FetchContent: every path stays as it is, the pinned commit shows in each diff, and the engine can be
  changed and tried from inside Taw's checkout. Price: clones need `--recurse-submodules`.
- **Taw only merges a pin that is on Kiln's `main`;** CI checks it. Kiln also merges with merge commits only, so a commit tried on a branch keeps its hash.
- **A change to both:** branch in `kiln/` and in Taw; Kiln's PR merges first, then Taw's with the new pin.
- **Kiln's handbook starts fresh,** numbered from K-001, with a short entry for each decision that still binds (A-119's particles, A-120). The 54 entries Kiln's
  comments cite stay in Taw's handbook, as Kiln's README already says; moving them would copy history for no gain.
- **Each repository checks its own code.** Taw stops building `kiln-tests` and Kiln's examples, and its clang-tidy and CodeQL cover `game/` only.
- **Taw tries Kiln's `main` once a week** in a scheduled job that isn't required, so a break shows up before Taw needs the update.

**Order:** nothing may change `kiln/` in Taw between a and d.
- a. **Freeze.** 23.1 is merged and published, and no open PR touches `kiln/`. Check that Taw's `kiln/` and `hyzor/kiln` are the same tree
  (`git rev-parse main:kiln`), then disable the publishing workflow (not deleted yet).
- b. **Kiln stands alone** (PR in `hyzor/kiln`, which tests its own CI): CI with Taw's jobs for Linux, Windows and lavapipe, plus `minimal`; clang-tidy, CodeQL, the review
  workflow and `cubic.yaml`; `.clang-tidy`, `.editorconfig`, `.gitattributes`; `tools/verify` and `tools/tidy` for both systems, and the neutrality check;
  AGENTS.md with the shared DevNotes fragments; PLAN (23.3 on), HANDBOOK, PERF and BUGS; a README that no longer sends changes to Taw.
- c. **Settings of `hyzor/kiln`** (user): merge commits only, a ruleset for `main` with the new required checks, Cubic and CodeRabbit,
  the `CLAUDE_CODE_OAUTH_TOKEN` secret, a description.
- d. **Taw switches** (PR in Taw): `kiln/` is replaced by the submodule at Kiln's `main`; checkouts in CI fetch it; the "Kiln by itself" step, the neutrality check
  and `publish-kiln.yml` go; the pin check and the weekly job come; cache keys, CodeQL, tidy, AGENTS.md, README and this plan follow. Required checks
  keep their names.
- e. **Clean up** (user): delete the publishing deploy key and the `publish-kiln` environment.

**Checks before d merges:** a fresh recursive clone passes the verify wrapper on Linux, Windows CI is green, and the benchmark views look the same as before.

**Going back:** until b merges, enabling the publishing again is enough. After b, Taw still builds from its own `kiln/` until d, but publishing would fail, as
`hyzor/kiln` has commits of its own: they would first have to come into Taw. After d, reverting it brings `kiln/` back as files, without later engine work.

**Risks:** a forgotten `git submodule update` builds an old engine (CMake warns when `kiln/` isn't at the pin, and stops if it is empty); rules and CI that are
now in two places drift apart (the shared text already comes from DevNotes; CI is accepted as a copy).

  *As built:* [hyzor/kiln#1](https://github.com/hyzor/kiln/pull/1) (b), then the PR that added the submodule (d). `minimal` did run on Windows in 23.1's CI (lavapipe), against what
  that step noted; Kiln's CI now also builds it there with the other parts off.
