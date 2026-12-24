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

**Current step:** Step 10. All five courses are playtested and approved (2026-12-21); medal times (10.5) and
difficulty ratings (10.10) are done. The ghost of
the best run (10.7, #115), the checkpoint and finish lines (10.8a, #116) and splits (10.8b, #117) are done. Still
open from done work: the Windows real-GPU runs of 10.2g, 10.2k, 10.3b–d, 10.7, 10.8a and 10.8b. Track A (audio): A.1 and A.2 in progress.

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
| Controls | **Keyboard and controller** at the same time: arrow keys, stick or D-pad roll (Step 14) | Mouse camera later. |
| Marble | **Glass sphere**, look generated in the shader | Plain sphere mesh; the swirl inside is computed by the shader. |
| Levels | **Wooden** courses, wood grain generated in the shader | No texture files. |

## Look and lighting

### Glass marble
- Sphere mesh; the fragment shader treats the marble as an **analytic sphere**. It refracts the view ray in,
  traces through the interior, and refracts it out. That makes the refraction exact and cheap for one object.
- **Interior swirl** (classic cat's-eye / swirl ribbons): folded ribbons, a core and fine outer threads, defined in the
  marble's object space as thin sheets whose crossings with the internal ray are solved for (G-055), so they stay sharp.
  Defined in object space, so the swirl rotates with the ball and makes rolling visible.
  A seed picks ribbon colors, count, pattern, core and twist.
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
- Ambient occlusion: Step 12. Later: bloom on bright highlights.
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
      platform/       # SDL3 window, keyboard and controller input, timing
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

### Step 11: Look pass · 🚧 built and approved on Linux (2026-12-22), Windows runs open (plan approved 2026-12-21)
Goal: the game UI looks as crafted as the courses (GAME_DESIGN §8, the logo): **slate panels in a thin wood frame**
(user's choice over full wooden boards: text reads better on slate), brass for selection and key hints. Panels are
drawn procedurally by Kiln's UI shader, icons come from small PNGs: no new library, still one draw call. One PR per sub-step, each
look approved by the user in the game.

- 11.1 materials, HUD, medals and menu look (✅ 2026-12-22; A-103; [archived](plan-history.md#step-11-look-pass-completed-sub-steps)):
  slate plates in walnut frames, Fira Sans SemiBold headings, medal icons, a short finish card ("Course complete!"), the
  menu under a carved "taw", and splits listed for the whole run. Falls are shown nowhere in the UI. Open: its Windows
  real-GPU run.
- 11.2 finish moment (✅ 2026-12-22; [archived](plan-history.md#step-11-look-pass-completed-sub-steps)): the finish card
  fades in and rises, then the medal drops onto it, 0.75 s in all; the keys work from the first frame. Open: its Windows
  real-GPU run.
- 11.3 menu mouse (✅ 2026-12-22; [archived](plan-history.md#step-11-look-pass-completed-sub-steps)): moving the mouse
  selects the menu entry under it, a left click activates it. Open: its run on Windows.
- 11.4 flags and lines (✅ 2026-12-22; A-104; [archived](plan-history.md#step-11-look-pass-completed-sub-steps)): the
  courses' flags look like the HUD's icons, on capped wooden poles, and their cloth ripples in the wind; the finish line
  is checkered, a checkpoint's a thin plain line. Open: its Windows real-GPU run.
- 11.5 vibrant sky and wood (✅ 2026-12-22; A-105, F-054; [archived](plan-history.md#step-11-look-pass-completed-sub-steps)):
  a deeper blue sky, clouds with volume, richer wood whose grain shows under direct sun, a mild contrast and saturation
  look, and finish and checkpoint lines that don't blink at a low angle. Open: its Windows real-GPU run.
- 11.6 marble, glass and steel (✅ 2026-12-22; G-055, F-055; [archived](plan-history.md#step-11-look-pass-completed-sub-steps)):
  sharp, folded ribbons with stripes, filigree, cores and outer threads; an inner reflection, dispersion and focused
  sunlight in the glass; a 25% stronger sun; turned steel pegs that don't mirror a distant marble. Open: its Windows
  real-GPU run.

Not in this step: a settings menu, gamepad navigation.
**Done when:** the user approved each look in the game; screenshots at 720p, 1080p and 4K hold up; the UI's GPU cost is
measured before and after; `tools/verify.sh` and CI are green.

### Step 12: Depth · ✅ done (2026-12-23; plan approved 2026-12-22); open: Windows real-GPU runs
Goal: the courses look deep and solid: dark joints between planks, and pieces that sit on the floor instead of floating
over it. The materials are already physically based; what was missing is light being *blocked*. No texture files and no
new library. One PR per sub-step, each look approved by the user in the game; collision, and so times and ghosts, don't
change.

- 12.1 joints, distant planks and marble contact (✅ 2026-12-22; A-106;
  [archived](plan-history.md#step-12-depth-completed-sub-steps)): dark joints between planks that hold up at a distance,
  more grain on distant planks, a contact shadow under the marble. Open: its Windows real-GPU run.
- 12.2 screen-space ambient occlusion (✅ 2026-12-22; A-107;
  [archived](plan-history.md#step-12-depth-completed-sub-steps)): soft shade where blocks, pegs, ramps and spinners meet
  the floor. Open: its Windows real-GPU run.
- 12.3 grain relief (✅ 2026-12-23; G-112;
  [archived](plan-history.md#step-12-depth-completed-sub-steps)): the grain tilts the normal, and every board has its own
  arches, ovals and uneven rings. Open: its Windows real-GPU run.
- 12.4 sharper sun shadows near the marble (✅ 2026-12-22; A-108;
  [archived](plan-history.md#step-12-depth-completed-sub-steps)): a second, near view of the sun, so shadows start at
  their casters' feet and the marble's ribbons show in its shadow, on every course. Open: its Windows real-GPU run.

**Done when:** the user approved each look in the game; GPU cost is measured before and after each sub-step (PERF.md);
nothing shimmers in motion; `tools/verify.sh` and CI are green.

### Step 13: Remove the old metal · ✅ done (2026-12-23, #138; [history](plan-history.md))
`metal.frag`, screen-space reflections, the reflective pass and the probe's rough lookups are gone; the probe itself stays
for the marble's glass (A-109). Open: a run on a real Windows GPU.

### Step 14: Controller support · ✅ done (2026-12-23; [history](plan-history.md)); open: Windows and other real controllers
The whole game plays on a controller, beside the keyboard and with nothing to switch: stick and D-pad, menus, restart, next
course, live plugging in and out, hints that name the device used last, and rumble on hits and landings (menu toggle).
PS4, PS5, Xbox 360, One and Series run virtually in the self test. Open: a run on Windows, and with real controllers other
than the DualSense.

### Step 15: Course generator · 🚧 in progress (plan approved 2026-12-24)
Goal: press a key in the game and play a new course, built from a seed, a difficulty and a length, that can always be
finished. The same seed and settings give the same course on every machine.

**In the game**
- `C` generates a course with the last settings and a new seed, at once, from play or the finish card. On the finish card of
  a generated course, Enter does the same (instead of "next course").
- The menu gets one entry, "Generate...", which opens a page: Difficulty (1-5, the dots of 10.10), Length (short, medium,
  long), Seed (new each time, or kept to replay), Generate, Back. Left and right change a value; it works on a controller and
  with the mouse. The settings are kept in `settings.toml`.
- `R` restarts the same course. The HUD and the finish card show the course as "Random 3 · medium · 48213".
- `K` keeps the generated course being played, as does "Save course" in the menu; the finish card of a generated course
  names the key. Saved courses are listed on a menu page, "My courses", to play or delete.
- `taw --generate <seed> --difficulty <1-5> --length <short|medium|long>` starts on that course, so a screenshot, a bug
  report or a test can name it. The F12 pose log names the course's file, as for any level.

**The generator** (`game/src/course_generator.{hpp,cpp}`)
- A pure function, `generate_course(const CourseRecipe&) -> GeneratedCourse`: a `Level`, plus the route a marble can take
  through it (used by the tests only). The recipe is seed, difficulty, length and `kGeneratorVersion`. It returns pieces, as
  G-008 foresaw, so building, collision, drawing, checkpoints and the finish line are the existing code.
- **Sections, not random pieces.** A course is a start pad, a chain of sections and a finish pad. Each section type is one
  function that appends its pieces at a cursor (position, width, expected arrival speed) and moves the cursor on. They are
  the moves of courses 1-5, with their numbers from GAME_DESIGN §4 by difficulty and a small random spread:
  - first set: descent, climb, narrow bridge, gate, slalom of blocks, peg field, hole, gap, bump, sideways jog, rest pad;
  - later set: spinner pad, shuttle, banked corner, halfpipe, kicker jump.
- **Rules for the chain:** the course always advances along -Z with sideways jogs, so it never crosses itself and the fixed
  camera sees ahead (GAME_DESIGN §3, §5); no section type twice in a row; a rest beat after a hard section; the first
  section is easy; a gap only where the run-up reaches the speed it needs; climbs and descents balanced so the course
  drops about 10 m at most (as course 5 does), which keeps the default kill height quick to reach.
- **Difficulty** sets the numbers, which sections are allowed, and how many hard ones there are between rests. 1 is wide with no gaps;
  5 uses the table's expert column, never its "avoid" values.
- **Length** is metres of track: short ≈ 50, medium ≈ 90, long ≈ 140 (the range of courses 1-5). Checkpoints: none, one, two.
- **Same result everywhere:** its own small integer random generator on `hash32()` (the standard library's distributions
  differ between Linux and Windows), and dimensions rounded to centimetres.

**Always finishable: a test driver.** Hand-made courses are proven by playtests; generated ones need a machine. The self test
drives a real marble (Jolt, the game's push and brake, no window) along the generated route and must reach the finish
without falling. It runs a small fixed set of seeds at every difficulty and length in the normal self test, and a large
sweep (`--generator-sweep <n>`) by hand after generator changes, which prints each failing recipe and the section that
failed. This proves a course can be finished, not that it is fun: that stays with the user's playtests.

**Files: temporary, then kept** (user direction 2026-12-24)
- Every generated course is written as a normal level file (TOML, G-008) and loaded from it, so `prepare_course()`, going
  back after a failed load, `--level` and the pose log work unchanged. This needs a writer, `serialize_level()`, the
  counterpart of `parse_level()`; its header comment records the recipe and generator version.
- Temporary: `generated/` in the preference directory, not the system's temp folder, so a restart doesn't lose the last
  one. The newest 10 stay and older ones are deleted, so a course skipped by mistake can still be found. Without a
  preference directory the system's temp folder is used, and saving is off.
- Kept: saving copies the file to `courses/` in the preference directory, which the game never cleans up. The name is the
  course's ("Random 3 · medium · 48213") and a file never overwrites another. The file holds the whole layout, so a later
  generator can't change it, and it can be edited by hand like the shipped levels.

**Records:** generated and saved courses save no best, ghost, medal or unlock in this step. Medal times come from playtests
(GAME_DESIGN §9), which a random course never has. Best times and ghosts for saved courses are the first thing to add after.

**Sub-steps,** one PR each:
- 15.1 🚧 (built 2026-12-24, awaiting the user's playtest) the generator with the first set of sections, the test driver, `serialize_level()` and the temporary files,
  `--generate` and the `C` key (medium difficulty and length until 15.2, or as given by the flags). **Done when:** a sweep of
  1000 recipes has no failure, every one reads back from its file as the same level, screenshots of several seeds are
  checked, and the user has played a few courses.
- 15.2 choosing and keeping: the "Generate..." page, saved settings, `K` and "Save course", the "My courses" page, HUD, finish
  card and Enter for another. **Done when:** every action works on the keyboard, mouse and controller, a saved course is
  still there and plays after a restart, and 50 generated courses in a row leak nothing under the sanitizers.
- 15.3 the later set of sections (movers and spinners need the driver to wait for its moment). **Done when:** the sweep is
  clean again and the user has rated samples of each difficulty, with the numbers corrected from that.

**Files:** `game/src/course_generator.{hpp,cpp}`, `game/src/course_files.{hpp,cpp}` (new), `level.*`, `taw_game.*`, `menu.*`, `hud.*`, `settings.*`, `main.cpp`,
`self_test.cpp`, `game/CMakeLists.txt`; USAGE, README, GAME_DESIGN (§6, §7, open question 7), HANDBOOK. No new library.

**Later, if wanted:** best times and ghosts for saved courses; renaming them in the game; a daily course; the test driver's time
as a medal time; endless mode.

### Track A: Audio · 🚧 in progress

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

- A.3 checkpoint and finish sounds (✅ 2026-12-23; [archived](plan-history.md#track-a-audio-completed-sub-steps)): a chime when
  a checkpoint's flags turn green, a piano flourish on the finish line. Open: a run on Windows with real audio output.

### Later (not in the first pass)
- Brushed brass edge strip on the movers (split from 10.2e, user decision 2026-12-18): `brushed_steel.frag` with a
  brass colour and marks along an object axis, so moving pieces read as fitted.
- Bloom, fake caustics under the marble. (MSAA is the fallback if TAA ever loses a
  playtest.)
- Per-occluder sun transmittance (array layers, one per SunOccluder): the shared map lets glass spheres that overlap as
  seen from the sun filter each other's light (HANDBOOK A-044). Only matters with several marbles.
- Cheaper wood grain (HANDBOOK G-006): the procedural pattern roughly doubles the scene pass at 720p. Options: fewer
  noise octaves where the pattern is faded anyway, a baked 3D grain texture, or deriving the fibres from the rings'
  noise. Measure with a pinned GPU clock first.
- Level hot reload. (Seeded level generation is Step 15.)
- Fullscreen toggle hitch (user report 2026-12-16, both FIFO and mailbox, slightly longer under FIFO): going
  fullscreen rebuilds the swapchain twice within ≈ 150 ms at the same size (`vkDeviceWaitIdle`, all screen-sized
  targets reallocated, TAA history and probe restarted each time). Measure each rebuild and its trigger (resize,
  out of date, suboptimal); if the second is a same-size rebuild after a suboptimal result, skip or defer it.
- Slow first seconds in fullscreen, tied to the laptop (Radeon 780M, KDE Wayland, 60 Hz, 1920×1200; paused by the user
  2026-12-23): after going fullscreen the game runs at 30–40 fps for about 10 s, then holds 60. A maximized window is
  fine. Measured (Debug, Switchbacks, FIFO): the loop waits for a free swapchain image (≈ 910 ms of each second at
  30 fps), the GPU idles between frames and its clock stays at ≈ 800–1200 MHz instead of ≈ 1800 (23 against 11.5 ms per
  frame). Likely, not confirmed: direct scanout holds an image longer. With 4 images instead of 3 it reached 60 fps
  about 3 s after launch instead of 10 (two runs each, both orders). Candidate fix: 4 images in fullscreen only
  (`Swapchain::build`); it may add up to a frame of input latency (not measured, against A-089), so playtest the feel
  first. Not checked on other machines.
- Render thread and `VK_KHR_present_wait` frame pacing (10.2l, plan-history): only once a measurement
  asks for them.
- Mouse camera, controller extras (light bar, tilt steering; after Step 14); a follow camera that turns with the course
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
