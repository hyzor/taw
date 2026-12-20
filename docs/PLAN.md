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

**Current step:** Step 10. Levels 3 (rework, 10.1c, #109), 4 ("Full Tilt", 10.4, #112) and 5 ("Halfpipe", 10.6,
#113) are merged and wait for the user's playtest; medal times (10.5) follow once the courses are stable. The ghost of
the best run (10.7, #115) is done; next: checkpoint lines (10.8a, in progress), then splits (10.8b). Still
open from done work: the Windows real-GPU runs of 10.2g, 10.2k, 10.3b–d and 10.7. Track A (audio): A.1 and A.2 in progress.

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
Completed steps and tracks (Steps 0–9, the done parts of Step 10, Tracks C, C.5–C.7 and X) are archived
verbatim in [plan-history.md](plan-history.md); this file keeps the decisions, strategy and
architecture above and the work still open below.

### Step 10: More levels and new pieces · 🚧 in progress
Goal: a small set of courses worth replaying for a time, with the pieces a wooden marble track wants: rails,
round pegs, checkpoints and banked surfaces. Split into sub-steps, **one PR each**, levels first so difficulty
is tuned by playtest before new code depends on it.

**Done** (full specs archived verbatim in [plan-history.md](plan-history.md#step-10-more-levels-and-new-pieces-completed-sub-steps)):
- 10.1 levels 2 and 3 (#44) · 10.1b camera framing from velocity (#52).
- 10.2 moving platforms and obstacles (✅ 2026-12-18): playground (#50), kinematic bodies (a), shuttle and lift (b),
  spinner (c), steel pegs and metal (d), rails and banked platforms (e, #97), SSR (f), reflection probe (g), sky and
  clouds (h), `--benchmark` (i), grazing-angle filtering (j), TAA (k), FIFO without blocking input (l).
- 10.3 checkpoints, game UI and progression (plan #100): checkpoint pads (a), saved progress (e), finish card
  (f, #107) and course revisions (g, #110) are done. Debug menu (b), HUD and Kiln `ui` (c), and course menu and
  in-process switching (d) are built and playtested on Linux (2026-12-19), not done until their Windows runs.
- 10.7 ghost of the best run (✅ 2026-12-20, #115; G-107, G-108): the best run replays as a faded, blue-tinted
  marble on the run clock; `G` and the menu toggle it; tuned runs save nothing; every record was wiped.

**Still open from the done work:** runs on the Windows machine's real GPU of 10.2g (reflection probe), 10.2k (TAA), 10.3b (debug menu),
10.3c (game UI), 10.3d (course switching) and 10.7 (the ghost's transparent draw), before 10.3 is called ✅. Unmeasured costs: 10.2f's SSR march and
second capture on their own (the same view with them off), and 10.2k's TAA cost with the marble rolling in play. Deferred from 10.3: the UI's final look
(Step 11), a settings menu, gamepad navigation, checkpoints in levels 1–2, saving the marble seed or settings.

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

#### 10.8a Checkpoint lines · 🚧 in progress (plan approved by the user 2026-12-20)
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

#### 10.8b Splits · ⏳ planned (plan approved by the user 2026-12-20)
- Crossing checkpoint *i* when the loaded ghost has a time for it shows, under the clock in the top-left
  panel, the difference to the hundredth ("−1.23 s" green, "+0.45 s" red, "±0.00 s" neutral) for 4 s. The
  finish card shows the difference to the previous best beside it, coloured the same way (a record keeps its
  "New record! −0.004 s" line). No ghost, or a ghost that never took that checkpoint: no split. Splits show
  whether the ghost is drawn or hidden (`G`), and in tuned runs (they still save nothing).
- **Files:** `game/src/hud.hpp/.cpp` (split line, finish delta, `format_split()`), `game/src/taw_game.hpp/.cpp`
  (split state from the ghost's checkpoint times), `game/src/self_test.cpp`, GAME_DESIGN §9, README.
- **Done when:** formatting and sign/colour are tested, a playtest shows splits at the checkpoint and finish
  against a saved best, and `tools/verify.sh` passes.

### Step 11: Look pass · ⏳ planned (not yet specified)
Styling deferred here by earlier steps: the game UI's wood-and-slate look and the finish moment (GAME_DESIGN §8),
mouse navigation in the menus, and a restyle of the checkpoint flags. Planned with the user before it starts.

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

### Later (not in the first pass)
- A cloth ripple through the flags (split from 10.3a, user decision 2026-12-18; 10.3a sways them rigidly): a
  material vertex shader in Kiln (materials only take a fragment shader today), the same displacement in the shadow
  pass, and the previous frame's displacement for TAA's motion vectors. About 150–250 lines.
- Brushed brass edge strip on the movers (split from 10.2e, user decision 2026-12-18): the metal material with a
  brushed mode along an object axis, so moving pieces read as fitted.
- Bloom, SSAO or baked AO, fake caustics under the marble. (MSAA is the fallback if TAA ever loses a
  playtest.)
- Metal reflecting metal (HANDBOOK A-062): pegs draw after the scene capture they sample, so a peg never mirrors
  another peg. Would need a second reflective pass or capture; only worth it if dense peg fields look wrong.
- Per-occluder sun transmittance (array layers, one per SunOccluder): the shared map lets glass spheres that overlap as
  seen from the sun filter each other's light (HANDBOOK A-044). Only matters with several marbles.
- Cheaper wood grain (HANDBOOK G-006): the procedural pattern roughly doubles the scene pass at 720p. Options: fewer
  noise octaves where the pattern is faded anyway, a baked 3D grain texture, or deriving the fibres from the rings'
  noise. Measure with a pinned GPU clock first.
- Seeded level generation (a generator producing level pieces) and level hot reload.
- Fullscreen toggle hitch (user report 2026-12-16, both FIFO and mailbox, slightly longer under FIFO): going
  fullscreen rebuilds the swapchain twice within ≈ 150 ms at the same size (`vkDeviceWaitIdle`, all screen-sized
  targets reallocated, TAA history and probe restarted each time). Measure each rebuild and its trigger (resize,
  out of date, suboptimal); if the second is a same-size rebuild after a suboptimal result, skip or defer it.
- Render thread and `VK_KHR_present_wait` frame pacing (10.2l, plan-history): only once a measurement
  asks for them.
- Gamepad, mouse camera (audio moved to Track A); a follow camera that turns with the course
  (auto-yaw, Step 9 keeps the yaw fixed per level).
- macOS via MoltenVK (Windows is Track X).
- Exclusive (mode-setting) fullscreen: only if tearing or presentation ever demands it over SDL borderless
  (A-069); `SDL_SetWindowFullscreenMode` is the place.

## Toolchain (checked 2026-12-10)

All current: GCC 16.2, clang/lld 23.1, CMake 4.5, Ninja 1.13, shaderc/glslc 2026.4, SPIRV-Tools 1.4.363,
Vulkan loader/headers/validation layers 1.4.363, Mesa RADV 26.3, SDL3 3.4.22, gdb 18.1, RenderDoc 1.46, ccache 4.14.

On Windows (checked 2026-12-13): clang-cl/lld-link/clang-tidy 23.1.7 (LLVM), Ninja 1.13.2, CMake 4.4.4,
Vulkan SDK 1.4.363.0 (glslc shaderc 2026.4, validation layers 1.4.363), Visual Studio 2026 with MSVC
14.52.37025 STL and Windows SDK (for clang-cl), Git + GitHub CLI 2.106. The LLVM installer does not add
`C:\Program Files\LLVM\bin` to `PATH`; the Vulkan SDK installer sets `VULKAN_SDK` (machine).
