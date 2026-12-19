# Taw — Implementation Plan

**Taw** is a cross-platform desktop marble game: a glass marble rolling through wooden courses.
It runs on **Kiln**, a small custom game + rendering engine (Vulkan), with third-party physics.
The marble and the levels are procedurally generated.

*(A "taw" is the shooter marble, the one you play with. Glass marbles are made in a kiln.)*

> **Live document.** Update step status, scope and order as work progresses (see [AGENTS.md](../AGENTS.md)).
> Decisions and findings are logged with timestamps in [HANDBOOK.md](HANDBOOK.md).
> Game design, level design and aesthetics live in [GAME_DESIGN.md](GAME_DESIGN.md); this plan is the
> implementation side, and engine work is pulled by design needs from there.
> Status markers: ✅ done · 🚧 in progress · ⏳ planned.

**Current step:** Step 10.6 (level 5, "Halfpipe": descending ramps, steel pegs, long fast sections, spinners, one
mid-course checkpoint, ramp-built halfpipes and a kicker jump; user direction 2026-12-19, G-104, G-105) is 🚧 in progress: the level is
built from latest `main` and awaiting the user's playtest. Step 10.4 (level 4, "Full Tilt": speed sections with a shuttle, a lift and fast spinners woven in;
plan approved 2026-12-19, merged as PR #112) is 🚧 in progress: the level is built and awaiting the user's playtest (timings and phases
tuned from it; v1/v2 were rebuilt after playtests, G-100 to G-102).
Step 10.3 (checkpoints, a debug menu, a rudimentary game UI, and level progression; plan reviewed
2026-12-18, PR #100): all six pieces, 10.3a (checkpoint pads) to 10.3f (finish card, quieter HUD, #107), playtested by
the user on Linux (2026-12-19). Open before the step is done: 10.3b (debug menu), 10.3c (game UI and HUD) and 10.3d
(course menu and switching) on the Windows machine's real GPU. Step 10.2 (moving platforms and obstacles) is ✅ done: its last piece, 10.2e (rails and banked platforms),
merged as PR #97. Still open from 10.2: a run of 10.2k (TAA) on the Windows
machine's real GPU (10.2l, FIFO without blocking input, was playtested on Linux 2026-12-19). Track C.7 (faster Windows CI) is ✅ done (#99). Track A
(audio): A.1 (rolling) and A.2 (impacts) in progress.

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
- Present mode **FIFO** (vsync, 3 swapchain images, no frame cap) for play since 2026-12-16 (HANDBOOK A-089: mailbox
  with a sleep-timed cap juddered); **MAILBOX** for `--benchmark` and behind a flag; **IMMEDIATE** behind a flag for latency testing.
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
Completed Steps 0–9 and the completed Tracks C and X are archived verbatim in
[plan-history.md](plan-history.md); this file keeps the decisions, strategy and
architecture above and the work still open below.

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
  one draw in the overlay stage. API: `text(...)` (with measuring and alignment), `panel(rect, colour)`. Positions
  in a resolution-independent unit (1 = 1/1080 of the height), so layout is the same at 720p and 4K.
- **Widgets in the game** (`game/src/ui/`): what the menus need and no more, a panel, a label and a vertical list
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

#### 10.4 Level 4: the timing course · 🚧 in progress (plan approved by the user 2026-12-19)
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

#### 10.6 Level 5: the downhill course · 🚧 in progress (user direction 2026-12-19, G-104, G-105)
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
  two-arm spinner at 90°/s; a final 10 m descent onto a run-up, where a 21° kicker ramp jumps a 3.6 m gap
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

#### 10.1c Level 3 rework: flow, length, banks and shortcuts · 🚧 in progress (user request 2026-12-19)
- Level 1 stays the easy introduction and level 2 stays as it is; level 3 ("The Gauntlet") is rebuilt for
  flow, length (~85 m, was 63 m) and variety with blocks and banks, one line with small shortcuts (G-099; a
  first version built around a big fork was rejected in playtest): a descent into a varied block field (its
  last cube leaves a tight 1.0 m lane), banked corner walls, a U-channel, a wall-ride on a 1.2 m floor, a hole
  with a 1.1 m ledge beside it, a 1.6 m gap, a gated bridge and a 26.6° climb. One checkpoint, halfway,
  after the wall-ride (kept sparse, user playtest 2026-12-19). No movers, spinners, pegs or rails: those start in level 4.
- **Files:** `game/levels/level3.toml` (data only; views `overview`, `field`, `channel`, `wall-ride`,
  `finale`), GAME_DESIGN §5/§7/§9.
- **Done when:** the user has playtested both routes start to finish and the numbers are tuned from it.

#### 10.5 Medal times · ⏳ planned (user decision 2026-12-19, G-099)
- Every course gets a gold, silver and bronze time (level file keys), shown on the finish card and in the
  course menu, the best medal saved with the best time. Gold needs the shortcuts (GAME_DESIGN §9).
- Times are set from playtests once each course is stable, so this follows the level reworks.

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
    callback smooths them per sample (≈ 8 ms), so 240 Hz updates don't zipper.
- **Fails soft:** with no audio device (CI, headless) the game logs one line and runs silent. The self test forces
  SDL's `dummy` backend with an override hint, so the device and the mixing callback run under sanitizers and on
  Windows CI without any CI change (amended in implementation: no `SDL_AUDIO_DRIVER` env var needed).
- **Game:** gain = 0.3 × (speed / 7 m/s)^1.6 and rate from 0.70× at rest to 1.10× at 7 m/s (since the 2026-12-17
  take, G-054: the volume rose too late to feel in sync, so it ramps earlier, at a lower maximum). History: before
  that 0.4 × (speed / 7)^2.25 and 0.80–1.10× (gain and rate pulled back after the grain clip's first playtest, G-052:
  at the wider span it got too loud, sped up too fast and pitched up too much; the span itself widened after the
  third playtest, G-052: 0.85–1.1× read as disconnected from the roll; before that two in-game playtests: first
  min(1.6, speed / 3 m/s) with no rate, then a steeper gain and 0.5–1.6× rate, G-048: "too soon, too loud, too much
  pitch, sounds faster than the marble"). The gain is multiplied by a fade to silence below 0.3 m/s; 0 while airborne
  (`ground_contact()`), speed relative to the surface under the marble (a mover it rides doesn't count) and the
  faster of its travel across the surface and its rotation's surface speed (`rolling_speed`, G-052), so sliding
  follows the travel and turning in place the rotation. The game has
  no pause yet; muting on pause comes with it. The clip is `game/assets/audio/rolling.wav` (48 kHz mono 16-bit,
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

### Later (not in the first pass)
- A cloth ripple through the flags (split from 10.3a, user decision 2026-12-18; 10.3a sways them rigidly): a
  material vertex shader in Kiln (materials only take a fragment shader today), the same displacement in the shadow
  pass, and the previous frame's displacement for TAA's motion vectors. About 150–250 lines.
- Brushed brass edge strip on the movers (split from 10.2e, user decision 2026-12-18): the metal material with a
  brushed mode along an object axis, so moving pieces read as fitted.
- Bloom, SSAO or baked AO, fake caustics under the marble. (TAA is Step 10.2k; MSAA stays as the fallback
  if TAA's ghosting loses its playtest.)
- Metal reflecting metal (HANDBOOK A-062): pegs draw after the scene capture they sample, so a peg never mirrors
  another peg. Would need a second reflective pass or capture; only worth it if dense peg fields look wrong.
- Per-occluder sun transmittance (array layers, one per SunOccluder): the shared map lets glass spheres that overlap as
  seen from the sun filter each other's light (HANDBOOK A-044). Only matters with several marbles.
- Debug panel and HUD: moved to 10.3b and 10.3c (2026-12-18).
- Wood grain aliasing at grazing angles: promoted to Step 10.2j (2026-12-15). The `fwidth` fade exists (G-006)
  but residual moiré remains at shallow angles.
- Cheaper wood grain (HANDBOOK G-006): the procedural pattern roughly doubles the scene pass at 720p. Options: fewer
  noise octaves where the pattern is faded anyway, a baked 3D grain texture, or deriving the fibres from the rings'
  noise. Measure with a pinned GPU clock first.
- Seeded level generation (a generator producing level pieces) and level hot reload. (Multiple levels,
  checkpoints and rails moved to Step 10.)
- Fullscreen toggle hitch (user report 2026-12-16, both FIFO and mailbox, slightly longer under FIFO): going
  fullscreen rebuilds the swapchain twice within ≈ 150 ms at the same size (`vkDeviceWaitIdle`, all screen-sized
  targets reallocated, TAA history and probe restarted each time). Measure each rebuild and its trigger (resize,
  out of date, suboptimal); if the second is a same-size rebuild after a suboptimal result, skip or defer it.
- Render thread and `VK_KHR_present_wait` frame pacing (see 10.2l's "not in this step"): only once a measurement
  asks for them.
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
