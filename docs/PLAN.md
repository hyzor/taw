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

**Now:** next is the course generator, for speed, variety and jumps: 15.4's plan is approved and 15.4a (measuring) done; 15.4b (jumping can't skip a checkpoint) too; 15.4c (runs at difficulty 3) is done as well; 15.4d, all themes and difficulties, is in progress (15.4d1 and 15.4d2, the themes at difficulty 3, are done; 15.4d3, all five difficulties, is done; 15.4e makes Insane really hard: a faster marble, broken rails, holes in the way and no waiting (15.4e1 and the first part of 15.4e2) are in and liked; so is the track that falls away behind the marble (15.4e3a), whose test driver and rumble are next, then its bare track). The five courses have
their new medal times (17.4). Also open are 15.2 and 15.3, the mouse camera
(16.2), the menu and marble collection (18, in progress) and pickups (19, plan to be approved). The free jump (17): the marble jumps by default and all five courses are rebuilt for it. Runs on Windows are collected under
[Open checks](#open-checks).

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
| Controls | **Keyboard and controller** at the same time: `WASD`, left stick or D-pad roll (Step 14); arrow keys, right stick or mouse turn and tilt the camera (Step 16) | Mouse sensitivity: 16.2. |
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
- **Directional sun + shadow map** over the whole level, plus a sharper near one round the marble (A-108), with PCF soft filtering.
  The glass marble casts a lighter, tinted shadow.
- Screen-space ambient occlusion (A-107). Later: bloom on bright highlights.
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
  cmake/              # the game's own dependencies
  kiln/               # the engine (static library), a CMake project of its own
    cmake/            # build options, dependencies, shader compile and run test helpers
    tests/            # kiln-tests, the engine's self tests
    examples/         # small programs on Kiln alone
    include/kiln/     # public headers, mirroring src/
    src/
      platform/       # SDL3 window, keyboard and controller input, timing
      core/           # logging, allocators, frame stats, files
      scene/          # entities and transforms
      render/         # Vulkan context, swapchain, pipelines, meshes, lighting, IBL, shadows, post, cameras
      physics/        # thin wrapper over Jolt
      procgen/        # mesh generators (icosphere, bevelled box, ramp), noise
      audio/          # device, looping and one-shot voices
      ui/             # the game's UI drawing
      debug_ui/       # Dear ImGui for the debug panel
    shaders/          # engine shaders (post, IBL, shadows)
  game/               # Taw (executable)
    src/              # the game, levels, generator, marble, menu and HUD, saved files
    shaders/          # game shaders (glass marble, wood)
    levels/           # course files (TOML)
    assets/           # sounds, fonts, icons
```

## Steps

Each step builds, runs and has a clear visible result before the next one starts.
Completed steps and tracks are archived verbatim in [plan-history.md](plan-history.md); this file keeps the decisions,
strategy and architecture above and the work still open below.

| Done | What | Merged by |
|---|---|---|
| Steps 0–9 | Engine, lighting, materials, levels from files, physics, gameplay | 2026-12-11 |
| Step 10 | Five courses, movers, spinners, pegs, rails, checkpoints, menu, saved bests, ghost, splits, medals | 2026-12-21 |
| Step 11 | Look pass: UI, flags and lines, sky, wood, marble | 2026-12-22 |
| Step 12 | Depth: plank joints, ambient occlusion, grain relief, near sun shadows | 2026-12-23 |
| Step 13 | The old metal and screen-space reflections removed | 2026-12-23 |
| Step 14 | Controller support with rumble | 2026-12-23 |
| 16.1 | The player turns the camera | 2026-12-24 |
| 16.1b | `Q`/`E` turn the camera in steps (replaced by 16.1c) | 2026-12-25 |
| 16.1c | `WASD` rolls, the arrows turn and tilt the camera | 2026-12-25 |
| Tracks C, X | CI; Linux and Windows development | 2026-12-18 |
| Track A | Rolling, impact, checkpoint and finish sounds; moving pieces and wind (A.4) | 2026-12-30 |

### Open checks
Left over from done steps; none blocks other work.

- **On the Windows machine's real GPU:** the reflection probe (10.2g), TAA (10.2k), debug menu, game UI and course switching
  (10.3b–d), the ghost (10.7), lines and splits (10.8a, 10.8b), medals and difficulty in the menu (10.5, 10.10), all of
  Steps 11 and 12, the metal's removal (13), and the turned and tilted camera (16.1, 16.1c, 16.2).
- **On Windows with real devices:** a controller (14).
- **Controllers** other than the DualSense, on either system (the self test runs virtual ones).
- **Not measured:** TAA's cost with the marble rolling in play (10.2k).

### Step 15: Course generator · 🚧 in progress (plan approved 2026-12-24, revised the same day after the first playtest)
Goal: pick a difficulty and play a new course, built from a seed, that is fun, always finishable, and not a straight line.
The same difficulty and seed give the same course on every machine.

**First playtest (user, 2026-12-24)** of a generator that chained static sections along -Z: too easy, the difficulty hardly
mattered, no shuttles or lifts, too linear, the camera too close, too many keys and options. The revision:

- **Layout:** courses fold within a square and pass over and under themselves (G-116). A **fork** has a hole: drop through it onto a
  short, narrow path below, or stay up and go the longer way round; both meet again. This departs from "shortcuts, not
  forks" (G-099) and the fixed camera's "mostly away" rule (GAME_DESIGN §3, §5), for generated courses, by the user's wish.
- **Handling and camera, on every level** (user, 2026-12-24; HANDBOOK G-113): a stronger push, drift across it dies out, steering in the air,
  freer rolling after letting go; the camera a little further back and steeper than before (`play_camera.hpp`). The shipped courses'
  bests, ghosts and medal times are wiped (their revisions raised). The shipped courses are retuned
  for it (2026-12-24): edge lines closed, wider jumps, lower bumps. Open: the user's playtest of them, their difficulty ratings again, and new
  medal times from the new bests.
- **Difficulty sets what a course contains,** then its sizes: 1 static pieces and a fork; 2 gaps, a shuttle, pegs; 3 a lift, a ferry, a
  spinner, pegs on descents; 4 and 5 more of them, tighter and faster. Every one has
  **planks** (user, 2026-12-25), bridges narrower than the marble, 0.9 m wide at difficulty 1 to 0.38 m at 5: straight, from 2 also downhill,
  from 3 also stepping aside; and for height a **climb** and a **loop**, three turns down or up and out under or over the way in.
  Harder courses are longer, so there is no length option.
- **Fewer controls:** one menu entry, "Random course", left and right for its difficulty; "Save this course" and "Next marble" entries, and a
  row for the saved courses. `C`, `G`, `N` and `H` go (the HUD switch moves to the F1 panel). `--generate <difficulty>-<seed>`
  replaces three options.

**The generator** (`game/src/course_generator.{hpp,cpp}`): a pure function from difficulty and seed to a `Level` (G-008) and two
routes, the safe one and the bold one (through every hole). Each section is laid from a cursor with a heading, then checked: it
may not come near older track unless it is well above or below, no piece may stand between the camera and the
marble, and no fall from older track may skip much to it (G-116). A section that fails is tried another way; a layout that gets
stuck goes back a few sections, or starts over with a little more room. Its own integer random generator and
whole centimetres keep it the same on Linux and Windows.

**Always finishable: a test driver** (`course_driver.*`) rolls a real marble (Jolt, the game's push) along both routes, waiting for
shuttles, lifts and spinners, and rolls and jumps it off the track in every direction: nothing may skip more than G-116 allows, nor a checkpoint (G-124). The self
test drives a few courses, `--generator-sweep <n>` many. It proves that a course can be
finished, not that it is fun: that stays with the user's playtests.

**Files: temporary, then kept** (user direction 2026-12-24): a course is written as a normal level file into `generated/` beside
the saved progress (the newest 10 stay) and loaded from it. "Save this course" copies it to `courses/`, which is never cleaned up.
**Records:** none for generated or saved courses; medal times need playtests. Best times and ghosts for saved ones come first after this step.

**Sub-steps:**
- 15.1 🚧 all of the above, merged (#148, 2026-12-24); the user's verdict is open. Second playtest (user, 2026-12-25): falls skipped whole
  courses, narrow platforms were too rare, and a first fix was too linear. Now small skips only, planks, climbs and loops. Third
  playtest (same day): not fun yet, see 15.4. **Done when:** a sweep of 1000 courses has no failure on either route, and the user finds them fun.
- 15.2 ⏳ a trial: the track falls away behind the marble. Now 15.4e3, on Insane first.
- 15.3 ⏳ **curved track** (user, 2026-12-24): curved paths, spirals, and a steel rail that guides the marble along, as in a pinball
  machine. New level pieces first (a swept mesh with matching collision, smooth to roll on), for hand-made courses too, then sections of the
  generator. Needs a plan of its own: the generator checks space in upright boxes, so a curve is laid as several.

- 15.4 🚧 **variety, speed and length** (user, 2026-12-25). Verdict: courses are long and tedious at
  every difficulty, all feel alike (loops, holes to fall down), and the marble hardly gains speed.
  **Causes in the generator:** a difficulty's sections are a fixed list, shuffled, so every course of it holds the same ones, always with the
  forks and loops; three sections in four start with a corner, taken at a crawl; descents are 5 to 9 m and end on a short landing; the square
  a course must fit in rewards turning; and #156 made the lists 2 to 6 sections longer (9 at difficulty 1, 22 at 5).

  **Plan** (written 2026-12-26, approved by the user 2026-12-27; covers 17.5 too). Goal: a random course of 30 to 90 s that is fast, asks for the jump,
  and differs from the last one.

  *The idea: runs instead of a shuffled list.* A course is 2 to 5 **runs**. A run is a way in that builds speed, two to four sections taken at that
  speed, and a wide pad to settle on, where a checkpoint may stand. Turns come between runs, not before three sections in four. Each course
  draws a **theme** that decides which runs it gets, so two courses of a difficulty don't hold the same sections.

  | Theme | Its runs are mostly | From difficulty |
  |---|---|---|
  | Speed | long descents; from difficulty 2 also halfpipes, and a kicker with a wide gap | 1 |
  | Jumps | gaps, holes right across, hurdles, small pads | 1 |
  | Timing | a shuttle to jump onto and off, spinners with low arms, lifts, ferries | 2 |
  | Precision | planks, bridges, gates, pegs | 2 |
  | Height | climbs, loops, forks | 2 |

  About two runs in three follow the theme and the rest come from the others. Forks and loops appear in the Height theme, and at most once in any other course.

  | Difficulty | 1 | 2 | 3 | 4 | 5 |
  |---|---|---|---|---|---|
  | Runs | 2 | 3 | 3 | 4 | 5 |
  | Time to aim for | 30–40 s | 35–45 s | 45–60 s | 55–75 s | 60–90 s |

  *What the five courses taught (17.2, 17.4), as rules for the sections:*
  - The marble tops out near 7.3 m/s on the flat; only downhill is faster. A jump lasts 0.64 s and rises 0.5 m: about 4.5 m far at top speed on the
    flat, but 8 to 14 m down a halfpipe.
  - Jumps belong on the main route. No easy way round beside an easy gap: nobody takes it. A shortcut must be harder than the normal way.
  - A gap is either clearly within a jump or clearly beyond it. Today's gaps (1.0 to 2.2 m) were made for rolling off an edge and are too small.
  - Walls that steer are 1.2 m tall, pegs 1 m; hurdles 0.3 m, 4 m apart.
  - A spinner to hop has its post beside a 2.4 m lane and arms 0.3 m tall. In the middle of a wide pad it is rolled past.
  - A halfpipe's missing floor is 12 m or more. Don't turn back in front of a banked wall after a fast run (G-121).

  *Sub-steps, one PR each; the user plays each from b on before its PR:*
  - **15.4a Measure first** ✅ (2026-12-27; [archived](plan-history.md#step-15-course-generator-completed-sub-steps)). Today's generator at difficulty 3:
    122 s, 1.87 m/s on average, 92% of the time below 3 m/s, 20 sharp turns, and every course with the same sections ([PERF](PERF.md#generated-courses)).
    The test driver is a careful one that keeps to the route's speeds, so compare its numbers with each other, not with a player's; 15.4c must
    say so where it raises a route speed.
  - **15.4b The driver and the fall check jump** ✅ (2026-12-28; HANDBOOK G-124; [archived](plan-history.md#step-15-course-generator-completed-sub-steps)).
    Every checkpoint counts on random courses, their lengths differ, and `N` makes another one.
  - **15.4c Runs, at difficulty 3 only** ✅ (2026-12-28; HANDBOOK G-125; [archived](plan-history.md#step-15-course-generator-completed-sub-steps)).
    The user liked them after a second round; new level pieces `[[bend]]` and `[[hill]]`. Runs stay one kind of course among the themes of 15.4d.
  - **15.4d All themes and difficulties.** 🚧 (plan approved by the user 2026-12-28) Three parts, one PR each, each played by the user before its PR.
    Themes first, at difficulty 3, as runs shouldn't be the only kind of course; then the other difficulties, once every section has its final form.
    *For every section:* no long plain track (G-125), 6 m free after a slope or a jump, and it can be passed without stopping by who arrives right.

    | Theme | Sections (new ones in bold) |
    |---|---|
    | Speed | long descent, halfpipe, kicker, hills, chute, curve, weave (as built) |
    | Jumps | hole, hurdles, pads, kicker, hills, curve, weave (as built) |
    | Timing | **shuttle hop** (a gap no jump crosses, a deck sliding aside in it: jump on, jump off), **skipping rope** (a spinner's post beside a 2.4 m lane, its 0.3 m arm hopped), **sweeper** (a tall arm on a wide pad, passed behind), ferry, lift |
    | Precision | **plank run** (planks at speed: straight, downhill, stepping aside), **narrow S** (a bend 1.4 m wide), gates and slalom at speed, **peg field** (rows of three, the gap moves) |
    | Height | **climb** (crests, each higher than the last), **spiral** (a C-curve, a ramp and a quarter turn, up and over the way in), **big drop** (off an edge onto a wide pad 3 m lower), fork (a short hard lane, a long railed one), lift |

    - **15.4d1 Timing and Precision, at difficulty 3** ✅ (2026-12-28; [archived](plan-history.md#step-15-course-generator-completed-sub-steps)). The user liked both.
      Neighbouring courses share 41% of their sections. Times run from 31 to 93 s (60 s on average), so 15.4d3 must shorten the longest ones.
    - **15.4d2 Height, at difficulty 3** ✅ (2026-12-28; HANDBOOK G-126; [archived](plan-history.md#step-15-course-generator-completed-sub-steps)). "Fine for now" (user):
      the spiral goes up instead of down, and the fork's short lane is the hard one, both after a playtest. Times run from 31 to 102 s (62 s on average); one course in
      ten loses sections that find no place.
    - **15.4d3 All five difficulties.** 🚧 (three playtests, 2026-12-29: liked, but Insane is still too easy; HANDBOOK G-127) The table below; the old shuffled layout (`kContents`, `kSizes` and what only it uses) goes. *Done when* a sweep of 1000 courses has no
      failure, times are within the table above, and the user likes three courses in a row at the difficulty they play.

    | Difficulty | 1 | 2 | 3 (today's) | 4 | 5 |
    |---|---|---|---|---|---|
    | Track width | 3.6 m | 3.3 m | 3.0 m | 2.1 m | 1.6 m |
    | Slope of descents | 0.16–0.20 | 0.22–0.28 | 0.28–0.36 | 0.36–0.46 | 0.44–0.58 |
    | Pace to steer at | 4.5 m/s | 5.5 m/s | 6.5 m/s | 8.2 m/s | 9 m/s |
    | Gap, share of a careful player's jump | 0.50 | 0.65 | 0.82 | 0.82 | 0.82 |
    | Push that jump counts on (kickers: 0.9 throughout) | 0.4 | 0.5 | 0.6 | 0.9 | 0.95 |
    | Narrowest plank | 1.3 m | 1.1 m | 0.9 m | 0.42 m | 0.3 m |
    | Rails | both sides of descents and curves | outside of curves | outside of wide curves | none | none |
    | Themes | Speed, Jumps | all | all | all | all |

    The numbers are first guesses, for playtests to change. Over 0.84 of a jump the test driver misses some, so harder gaps ask for more speed instead. On difficulty 1 a gap is short enough to be caught by a slab below, as on level 1.
    *Length:* 1000 planks are about 350 m of 3 m track, and difficulty 5 needs 400 m or more. Narrower track takes fewer planks (2.3 m: about 450 m);
    if that isn't enough, measure the mesh pool and raise the limit, rather than cut runs.
    *As built* (2026-12-29): the limit is 1400 planks now, as difficulty 5 needed more than 1000. That is what the mesh pool holds next to the marble; wire
    rails, pegs, disks, loops and holes count as the planks their meshes are worth (`level_pieces()`). A course
    draws the time it aims for from its difficulty's range above, and gets a section more or fewer until an estimate of the test driver's time is near it.
    Difficulties 4 and 5 have more free track before and after everything taken at speed, as a faster marble flies and bounces further.
    *First playtest* (user, 2026-12-29): the stepped rails of difficulty 1 flickered and looked like a saw; Insane wasn't hard enough (no fences, narrower
    bridges, tighter corners, faster, more pegs in trickier places); courses were straight lines between walled right angles, and the goal was far away: more
    curves, more back and forth, more spinners, one-armed ones in a row, faster with difficulty. New pieces are fine.
    *Changed for it*: a rail can slope (`rise`) and a bend can fall and bank (`drop`, `bank`); the walled pads are gone; curves
    (quarter, half, S, zigzag) come inside descents, after most sections and round the checkpoints, each drawn to head back to the start; of the layouts that
    fit, one whose finish is near its start is taken (33 to 100 m away on average, from difficulty 1 to 5; it was 104 to 203); a row of spinners is a section
    of its own at every difficulty, 48°/s at the easiest and 135°/s at the hardest. The table above has Insane's new numbers.
    *Second playtest* (user, 2026-12-29): "very big improvement". More of the angled curves, almost corkscrews; Insane still played like Expert: tighter,
    narrower, faster, more extreme angles, loops, faster spinners; too much empty track, so new obstacles: holes as in a wooden labyrinth game (in any
    platform, on the hardest with pegs among them), turning disks of the shuttles' cherry, very fast on Insane; fences must curve with the track; and steel
    rails to guide the marble, as in a pinball machine, of a shinier steel.
    *Changed for it*. New track: `[[twist]]` (leans one way, then the other), `[[board]]` and holes in it, in bends and in
    twists, `[[loop]]` (moves over sideways, and leans to carry the marble there: nobody can steer in it), `[[wire]]` (two polished steel wires: ramp, S, bend
    or spiral), a `[[spinner]]` with no arms (a disk), and smooth fences on bends. New sections: sliders, gates, disks, labyrinth, loop, wires; pegs in
    curves, on crests and plates. Insane: 1.6 m track, curves of 3.5 to 5 m leaning 38 to 50°, disks at 220°/s.
    *Measured* (sweep of 1000 with the third playtest's changes, 2026-12-29): 3 courses the test driver doesn't finish, two on difficulty 4 and one on 5
    (two on a long descent, one at a hole), and no skips. Average times 35 / 40 / 54 / 67 / 76 s from difficulty 1 to 5, but the ranges are wider
    than the table's (50–82 s on 4, 56–104 s on 5). Track with nothing on it: 28% on 1, 38% on 5. A course for Insane takes about 0.6 s to generate on average,
    against 0.05 s for the easiest.
    *Third playtest* (user, 2026-12-29): liked, with more variation and more creative; but Insane is still too easy, and these obstacles and courses aren't
    enough for it. Two pegs exactly next to each other, and pegs in the air beside the track, looked wrong: fixed, and the self test looks for both now.
    From the same playtest: the wire rails are the favourite, so there are more, with snakes, hairpins, eights and double spirals; a loop is one smooth band,
    not flat staves; a peg on a disk turns with it.
    *Next, in another session* (user, 2026-12-29), for difficulty and fun, Insane above all; needs a plan first:
    - more speed and a sense of rush;
    - the marble's physics tuned for random courses: faster, a higher top speed, a bit easier to manoeuvre. The generator's jumps, gaps, curves and paces are
      worked out from today's push and speed, so all of them follow from it;
    - with that, everything that moves sped up: disks, shuttles, lifts and the rest;
    - a sound of its own for rolling along the wire rails.
    *Still to do:* the courses that can't be finished, the times' spread, the empty track and the generating time
    on Insane; a run on Windows. Once version 8 is merged, a change to the courses needs a version bump, the self test's pinned digest and a new sweep.
    *Files:* `course_generator`, `course_driver`, their self test, the course's name in the menu and HUD, PERF, GAME_DESIGN.

  - **15.4e Insane, a difficulty of its own** 🚧 (plan approved by the user 2026-12-30). Goal: a course the user doesn't get through at the first try,
    and wants to try again. For difficulty 5 only, until it is liked; then what fits goes to the others.

    *Why it plays like Expert* (sweep of 1000 on Windows, the generator's code, and the five courses the user played on 2026-12-30):
    - It isn't faster: the test driver averages 5.10 m/s on 5 and 5.08 on 4.
    - It rests more: 38% of the track has nothing on it (31% on 4). In those five courses 27% of the track was 2.4 m wide or more, as every landing,
      plate and checkpoint is made wide or long enough for any speed.
    - Things come one at a time. Whatever moves has 5 m to slow down on before it and a place to wait, so it can be crawled. Of 39 sections 16 were
      long descents, 6 wire rails, which steer by themselves, and 3 had something moving.
    - Gaps are the same share of a jump on 3, 4 and 5, about 0.6 to 0.76 of a careful one: the test driver misses wider ones, so **its skill caps the difficulty**.
    - Some of it is easier than on 4: shorter spinner arms, wider plates between disks, no pegs on the disks.

    *What the user wants of it* (playtest of 15.4e1, 2026-12-30): "players are expected to fall, especially on insane difficulty, it should be a feat to complete
    it". Still too easy with the faster marble; wire rails long and boring; holes easily avoided; and the test driver may not be skilled enough.
    - **So the driver practises.** It was right to doubt it: it drove each course once, and what it fell on was made easier. Now, where it falls, it goes back
      1 to 6.5 s and drives a little differently (speed, line, when it jumps), or hesitates first, up to 200 times a place. A course has to be *possible*, not safe, and **how often the
      driver falls is the measure of difficulty**.

    *Sub-steps, one PR each; the user plays each before its PR:*
    - **15.4e1 A faster marble**, **15.4e2's first part** (broken rails, holes in the way, no waiting) and **15.4e4 a sound for the steel rails** ✅ (2026-12-30; HANDBOOK G-128,
      G-129; [archived](plan-history.md#step-15-course-generator-completed-sub-steps)). "Sounds are good, insane is pretty good now" (user). Open: level 3 needs new medal times, as its gap is shorter (revision 10).
    - **15.4e2 No rest, and several things at once** ⏳ (the rest of it; first of all the 36% of bare track). As one of the driver's tries is enough (a course must be possible, not safe), gaps of 0.75 to 0.9 of a jump; landings and plates as narrow as the track; no slowing
      down before what moves; one checkpoint, halfway; at most one plain wire rail; and what is easier than on 4 put right. New sections, each
      two things at once, taken at speed:
      - *arms on a descent*: spinners and sliders on the slope and in its curves, where nobody can stop;
      - *broken wire*: a wire rail with a piece missing: jump from one end to the next;
      - *deck to deck*: two or three shuttles in a row, no track between them;
      - *disk to disk*: disks edge to edge, turning opposite ways, with pegs;
      - *blind side*: a gap straight into a leaning curve or a twist, landing on the lean.
    - **15.4e3 The track falls away behind the marble** 🚧 (Insane only; plan approved 2026-12-31). **15.4e3a, a version to play, with its sounds,** ✅ (2026-12-31;
      HANDBOOK G-131, [history](plan-history.md)).
      - **15.4e3b** ⏳ rumble on a controller; the test driver racing the clock (its tries put the clock and the pieces back too), with a sweep; PERF.
      - *Done when* no course of a sweep of 1000 is impossible with the falling on; a tick and a frame cost no more than before within the noise (measured during a collapse); no allocation in play;
        a respawn and a restart put everything back (self test); and the user finds it urgent, not unfair.
      - *Open:* sections with something to wait for need enough slack. Where the track passes over itself, pieces fall through what is below: only drawn, but it may look wrong.
        Not yet run on Windows.

    *Done when* a sweep of 1000 courses has no failure; on 5 the driver averages 6.5 m/s or more, at most 15% of the track is bare and at most 10% is 2.4 m or wider; it falls several times on the way;
    and the user calls three courses in a row insane.
    *Risks:* a faster marble jumps further, so more layouts fail and generating, 0.8 s on Insane already, takes longer: measure it, and generate in the background
    if needed. The driver's tries make a sweep slower. More than 0.9 of a jump may be luck rather than skill: the playtest decides.
    *Files:* `marble`, `level`, `course_generator`, `course_driver`, `taw_game`, `sounds`, their tests, PERF, GAME_DESIGN.

  *Decided* (user, 2026-12-27): every checkpoint must be taken on random courses too, as on the others (G-119), once 15.4b keeps skips clear of
  them; the theme shows in the course's name; the menu offers the difficulty only, not the theme; curved track (15.3) is not waited for: curves can
  join as sections later.

  *Risks:* longer, faster sections are harder to fit without crossing, so more layouts may fail: 15.4a gives the generator's time and tries to compare with.
  A pipe takes many planks (about 8 per metre of a 3 m radius one), and a level may have 1000. The driver proves that a course can be finished, not that it is fun.

**Later, if wanted:** best times and ghosts for saved courses; banked corners, halfpipes and kicker jumps as sections; a daily
course; endless mode.

### Step 16: A camera the player turns · 🚧 in progress (plan approved 2026-12-24)
Goal: look round the marble at any time, on a controller or the keyboard (HANDBOOK G-114).

- 16.1 ✅ right stick and `Q`/`E` (2026-12-24, #149; [archived](plan-history.md#step-16-a-camera-the-player-turns-completed-sub-steps)).
- 16.1b ✅ `Q`/`E` turn 45° a tap (2026-12-25; replaced the same day by 16.1c; [archived](plan-history.md#step-16-a-camera-the-player-turns-completed-sub-steps)).
- 16.1c ✅ `WASD` rolls, the arrows turn and tilt the camera while held (2026-12-25, #158; HANDBOOK G-118; [archived](plan-history.md#step-16-a-camera-the-player-turns-completed-sub-steps)).
- 16.2 🚧 **The mouse** turns and tilts the camera (built with 16.1c): the pointer is captured in play and free in the menu, after the finish and
  under the debug panel. Open: trying it with a real mouse (the user's laptop has only a trackpad), a sensitivity setting, and perhaps a switch
  to turn it off for trackpads.

**Risk:** courses are laid out, and the generator checks them, for one heading: from another a block or an upper layer can hide the
marble. At the lowest tilt the camera can end up inside the track behind on a long descent. Playtest first; if it annoys, move the camera closer when something is in the way.

### Step 17: A free jump, and courses made for it · 🚧 in progress (plan approved 2026-12-25)
Goal: the marble can jump whenever it is on the ground, and the courses ask for it. The user tried the free jump (`--jump`, 0.5 m) twice and finds
that jumping freely is what makes the game more fun, but too easy on courses built without it. So the courses change, not the jump
(HANDBOOK G-120, which supersedes G-115).

**What the jump does to the numbers** (computed from 0.5 m of height, not measured):

| | Without | With the jump |
|---|---|---|
| Reach on the flat | none | 1.9 m at 3 m/s, 3.2 m at 5, 4.7 m at 7.3 (top speed on the flat) |
| Level 3's 1.6 m gap (0.6 m drop) | 4.6 m/s | 2 m/s |
| A gap that needs about 5 m/s | 1.7 m wide with a 0.6 m drop | 4 m with a 0.6 m drop, or 3.2 m on the flat |
| A block that can't be cleared | 0.8 m tall | taller than about 1.1 m: the marble's middle rises to 1.0 m |

**Principles:**
- **Small skips are the reward, large ones a fault,** as in random courses (G-116). A skip saves a second or two and takes skill.
- **Every course still flows on the ground.** The jump is for gaps, shortcuts, rhythm and rescues, not something to press all the time.
- **Jumping can be wrong:** low beams, narrow landings, spinners at jump height. Beams stay thin, so they don't hide the marble from the camera.
- **Movers are jumped onto,** not past: the crossing is wider than a jump, the shuttle shortens it.

**Sub-steps, one PR each:**
- 17.1 ✅ jump and checkpoint rules: a late jump, and checkpoints taken in order (2026-12-25; HANDBOOK G-119; [archived](plan-history.md#step-17-a-free-jump-and-courses-made-for-it-completed-sub-steps)).
- 17.2 ✅ level 3, The Gauntlet, rebuilt for the jump and approved in play (2026-12-25; HANDBOOK G-121; [archived](plan-history.md#step-17-a-free-jump-and-courses-made-for-it-completed-sub-steps)).
- 17.3 ✅ the jump for everyone, moved ahead of 17.2 by the user (2026-12-25; HANDBOOK G-120; [archived](plan-history.md#step-17-a-free-jump-and-courses-made-for-it-completed-sub-steps)).
- 17.4 🚧 **The other four courses,** one PR each. Level 1 teaches the jump safely. Levels 4 and 5 get wider crossings for their movers. New medal times
  come after this, not before: the jump changes them all.
  - Level 1 ✅ First steps rebuilt with three easy jumps, a tutorial before it, and a Controls screen in the menu; approved in play
    (2026-12-26; [archived](plan-history.md#step-17-a-free-jump-and-courses-made-for-it-completed-sub-steps)). Open: changing the controls.
  - Level 2 ✅ Switchbacks rebuilt around two corners that can be cut over a small pad; approved in play
    (2026-12-26; [archived](plan-history.md#step-17-a-free-jump-and-courses-made-for-it-completed-sub-steps)).
  - Level 4 ✅ Full Tilt rebuilt around moving pieces to jump onto and over; approved in play
    (2026-12-26; [archived](plan-history.md#step-17-a-free-jump-and-courses-made-for-it-completed-sub-steps)).
  - Level 5 ✅ Halfpipe rebuilt around real halfpipes, a new level piece; approved in play
    (2026-12-26; [archived](plan-history.md#step-17-a-free-jump-and-courses-made-for-it-completed-sub-steps)).
  - Medal times ✅ (2026-12-27): the golds are the user's, the creator times the user's bests, silver and bronze follow the old gaps.

    | Course | Creator | Gold | Silver | Bronze |
    |---|---|---|---|---|
    | 1 First steps | 8.349 | 9.0 | 10.0 | 16.0 |
    | 2 Switchbacks | 14.874 | 16.0 | 17.5 | 25.5 |
    | 3 The Gauntlet | 18.862 | 21.0 | 23.0 | 31.5 |
    | 4 Full Tilt | 17.124 | 19.0 | 21.0 | 28.5 |
    | 5 Halfpipe | 26.829 | 28.0 | 30.0 | 43.0 |
- 17.5 ⏳ **Random courses:** part of 15.4's plan now (15.4b: the driver and the fall check jump; 15.4c and d: sections made for the jump). Since 15.4b
  jumping can't skip a checkpoint there.

**Decided** (user, 2026-12-25):

| Question | Decision |
|---|---|
| Height | 0.5 m, as tried |
| Hold for a higher jump | No: one height keeps gaps readable; reconsider after the trial |
| A second jump in the air | No |
| A missed checkpoint | The finish doesn't count until it is taken (17.1) |

**Risks:** each course is more work to lay out, since a jump reaches in every direction; the trial shows how much. Until 17.4 and 17.5 are done, unreworked
courses stay easy to skip.

**Set aside** (2026-12-25): a one-time pickup, one jump per checkpoint, a cooldown and launch pads all limit how often or where the marble jumps,
and jumping freely is the fun part.

### Step 18: A proper menu, and the marble collection · 🚧 in progress (plan approved 2026-12-24)
Goal: the menu becomes screens and sub-screens that can hold pictures, live 3D previews and animation (user, 2026-12-24), and choosing a
marble gets a screen of its own. **The course menu comes first** (user): it is what the new menu is built and judged on. Today it is one list of 14 entries in which settings, courses and actions are mixed. One PR per sub-step.

**The screens:**

| Screen | Holds |
|---|---|
| Main | Resume, Restart, Courses, Marbles, Settings, Quit |
| Courses | Three tabs: the game's courses, random ones, saved ones (18.2) |
| Controls | What the keys and buttons do, only to read for now (17.4) |
| Marbles | The carousel: the chosen marble large and turning, its name, a neighbour on each side |
| Settings | Ghost, rumble; later camera speed, mouse sensitivity (16.2), volume, fullscreen |

`Esc` or the right button goes back one screen, and from Main to the game; the controller's Start closes the menu from anywhere. Each screen remembers
its selection. The keys, stick, D-pad and mouse work on all of them, and the hints at the bottom name the device in use.

- 18.1 ✅ **Screens** (2026-12-24, PR #151)**:** the menu as a main screen and screens under it, drawn by shared parts
  (list, switches, choices, hint bar; sliders come with the first setting that needs one). "Next marble" stays on Main until 18.5. Same look as now (A-103). Moves what exists, adds nothing new to it but the grouping.
- 18.2 🚧 **The Courses screen** (look approved by the user, 2026-12-24; saved courses' own pictures are built, the user's
  playtest of them open): a list on the left, and on the right the chosen course large. As built, Random lists the five
  difficulties instead of a Play entry with a choice, so the mouse can pick one; a locked course can be looked at, not played.
  Every screen under Main has an arrow back at its top left, and what the mouse is over lights up (user).
  - *Courses:* the picture, name, difficulty dots, best time and medal, the medal times still to beat, and later the collectibles found
    (Step 19). A locked course shows dark, with "Finish <the one before> first". The one being played is marked, and opens selected.
  - *Random:* the difficulty with what it brings (gaps, lifts, spinners), Play, and "Save this course" for the one being played.
  - *Saved:* the saved courses with a picture and difficulty, Play, and Delete, which asks first.
  - The shoulder buttons, or `Tab`, switch tabs. The list scrolls, so more courses fit later.
  - *Pictures:* `Ui::image()` in Kiln, 16:9, loaded when the screen opens. The game's courses ship one each, taken with `--screenshots` from a `[[view]]`
    named `menu`; a layout change needs a new one. A saved course gets one from its start: the
    scene without the UI is captured soon after loading, and saved with the course; one saved before this gets it when next played.
- 18.3 ✅ done (2026-12-24) **Motion** (approved by the user)**:** a screen fades in and slides 40 units into place over 0.15 s, from the
  right going deeper, from the left going back; between tabs only what is under them moves. The highlight glides to the selected entry, in
  the lists and the marbles' grid. With the mouse in use it jumps instead (user: trailing the pointer felt sluggish; with keys and
  controller it is right, and the screens' motion is with either). Driven by the frame's time, never delaying a press: the layout and the mouse's areas are where things
  end up, only the drawing lags. The setting "Animations" turns it off, and the finish card's motion with it (GAME_DESIGN's accessibility
  rule).
- 18.4 **Live previews in Kiln's UI:** `Ui::image()` also shows the output of a small off-screen scene: some meshes, a camera
  and the sky's light, drawn with the game's own materials into a texture, as the reflection probe already does for its cube. Only drawn while a
  screen shows it; the size is fixed, so the cost is bounded. Needs care: glass refracts a copy of the scene, so the preview needs its own.
- 18.5 🚧 **The Marbles screen** (built on Linux, the user's playtest open)**:** eight designed marbles in a grid of four by two (user,
  2026-12-24), the one in play framed and marked "Selected". `Enter` or a click picks one, and it is kept in `settings.toml` by name.
  - *The marbles,* from plain to elaborate: Cat's Eye, Bluebell and Ember in clear glass with plain ribbons; Toffee (split ribbons, amber
    glass), Sea Glass (pinstripes, green), Rose Window (net core, rose), Deep Current (filigree, cobalt), Nebula (eight mixed ribbons, violet).
    Each has a reserved seed, so a look stays one number; `--marble-seed` still shows any look, random ones included.
  - *Pictures* from `tools/marble_pictures.cmake`. A large marble turning live waits for 18.4.
  - *Locks:* a dimmed marble, a padlock and what it takes are drawn already (`--ui menu-marbles-locked`), but **all eight are free** until
    there is something to earn them with (user): 18.6.
- 18.6 **Marbles as rewards** (user, 2026-12-24): the first three stay free, the other five are earned, the more elaborate the later, with
  gold medals or with collectibles found on the courses (Step 19). The finish card says when one is earned. Both counts only ever grow and
  nothing is spent, so there is no currency. Proposed: 1 to 5 golds, or as many steps of collectibles once those exist; to decide then.
  A marble in play when the locks arrive must not be taken away silently: decide whether it stays earned.
  **Needs first:** medal times (set 2026-12-27, 17.4) or Step 19's collectibles. The special marble for every hidden medal
  stays a later idea.

- 18.7 ✅ done (2026-12-31, #195) **Crafted icons:** maple, walnut and brass, on the HUD and before the main menu's entries.
- 18.8 ✅ done (2026-12-31, #196) **Black-grey slate and carved walnut frames** on the menu, the finish card and the HUD (A-118).
- 18.9 ✅ done (2026-12-31, #197) **Crafted medals** in metal and walnut, and one headline on the finish card.

**Our own UI, not a library:** Kiln's `ui` already has the look, scales with the window and draws in one call. RmlUi (HTML-like screens) would replace
all of it and still need our renderer and materials; Dear ImGui stays for debugging. The parts above are few. To reconsider if screens multiply.

**Decided (user, 2026-12-24):** the game still starts straight in the last course; the Courses screen is a list with one large picture, not a
grid of cards.

**To decide:**

| Question | Proposed |
|---|---|
| Course pictures | Shipped images; live ones would mean loading every course looked at |
| Where the live marble turns | Before a plain, softly lit backdrop; a wooden stand if it looks bare |
| An earned marble when a revised course drops its records | Stays earned, so earned marbles are saved |

**Done when:** everything the old list did is reachable in at most three presses beyond moving, on keyboard, controller and mouse; the user approved the look
and the motion; no allocation in a steady menu frame; the preview's GPU cost is measured (PERF.md); the marble choice survives a restart.

### Step 19: Golden stars on the courses · 🚧 in progress (user, 2026-12-24; stars chosen 2027-01-01)
Golden stars to roll or jump through on every course, counted on the way and on the finish card. Later, stars unlock new marbles (18.6).

**The star (19.1):** a `[[pickup]]` in the level file with a position. Taken by touch, with the path swept between ticks as the lines are, so no
speed skips one; no collision, so it never disturbs the marble.

- 19.1a ✅ **The star itself,** in the playground: shiny gold with sharp facets, a turn and a bob, glitter around it; taken, it dissolves into drifting dust and twinkles (no burst: user) with a cue,
  back on `R`, lost in a fall unless a checkpoint was reached with it, and counted in the HUD's panel (star icon, "2/5"). Look and particles approved by the user (2027-01-01).
  Two placeholders, both to be generated (user, 2027-01-01): the icon (`star.png`, drawn) and the cue (the checkpoint's chime, played higher).
- 19.2 🚧 **Stars on every course, counted** (user, 2027-01-01):
  - **fairly hard to collect, and very hard to collect them all** (user, 2027-01-01): the five courses get stars off the safe line, each at a risk
    of its own (a narrow ledge, a jump, the far side of a spinner), and the longer, harder ones some that take real skill. Never a trail along the line the player rolls anyway. No new layout, so no new revision: times and ghosts stay;
  - **how many follows the course** (user, 2027-01-01): courses 1 to 5 get 1, 1, 2, 2 and 3. Four or five
    need a longer and more complex course than any of these. The level file says where they are, and the HUD's total is how many it has.
    Placed, and found good by the user in a playtest of every course (2027-01-01);
  - ✅ the finish card shows the stars collected and the new ones ("2/3 +1"), and says "New star!" unless there is a record to tell;
  - ✅ one found in an earlier run is drawn as a blue ghost of itself, more solid than the race ghost so that the sky doesn't swallow it, and doesn't glitter (user). It can still be taken. The HUD counts it
    from the start, so its number is the menu's and the card's;
  - ✅ confetti bursts out from behind the finish card, up and to both sides (user, 2027-01-01), off with the animations;
  - ✅ which ones have been taken in a finished run is saved in `progress.toml`, so they add up over several runs. The menu shows each course's
    count as "x/y", and the total over all of them (user, 2027-01-01). They never change the clock or the medals.
  - *Files:* `levels/*.toml`, `run`, `hud`, `taw_game`, `progress`, `menu`, an icon, their tests.
  - *Done when:* the count is right through falls, restarts and finishes, an older `progress.toml` still loads with nothing lost, and the
    user finds that the stars make a finished course worth another run.
- 19.3 ⏳ later: **stars unlock marbles** (18.6), by their total over all courses. And perhaps **a key** that opens a closed finish, on a few courses built
  for it: seen before the finish is (pillar 3), with a way back to it.

**To decide for 19.2:**

| Question | Proposed |
|---|---|
| Towards the marbles | Each star once, taken in any finished run, so they can be collected over several; all of a course's in one run could earn more, as that is the very hard part |
| Random courses | Later, on the bold route |

### Step 20: Kiln, an engine for other games too · ✅ done (2026-12-29)
Kiln is developed here, in `kiln/`, builds and tests by itself, has nothing of Taw in it, and is published with its history to
[hyzor/kiln](https://github.com/hyzor/kiln) after each merge that changes it (HANDBOOK A-116; [archived](plan-history.md#step-20-kiln-in-its-own-repository-completed-sub-steps)).
The rules that keep it agnostic are in AGENTS.md ("Kiln stays agnostic"). **Open:** the real split, now step 23.2.

### Step 21: Brass, the pieces that react · 🚧 in progress (plan approved 2026-12-31)
Brass gets one meaning (user, 2026-12-31): **brass reacts to the marble** (HANDBOOK G-132). First a bumper; the speed boost (under
[Later](#later-not-in-the-first-pass)) is the next candidate, in the same brass.

- 21.1 ✅ done (2026-12-31) **The bumper,** in the playground; with it black and yellow stripes on spinners, disks and gates, disks that pull harder, and
  new steel sounds ([archived](plan-history.md#step-21-brass-from-plan-211)).
- 21.2 ⏳ **Bumpers on a track that falls away** (until then a level can't have both), **and on random courses:** a section with bumpers, Insane first (it "needs
  other obstacles", G-127), and some in place of pegs in a peg field. **The five courses stay as they are,** so their times and ghosts stay.
  - *Done when:* a sweep of 1000 courses has no failure, and the user finds the kicks fair.
  - *Risk:* a kick off the track may feel unfair, so each bumper gets track, a rail or a wall where it throws.
  - *Files:* `course_generator`, `level`; `kiln/` isn't touched.

**Not in it:** brass on movers' edges (below, under Later): it would say "this reacts" where nothing does.

### Step 22: Particles, in Kiln · 🚧 in progress (plan approved 2027-01-01)
Goal: short bursts and trails of small glowing or dusty sprites, general enough for any game. Built beside Step 19, whose pickups are the first to need it.

**Approach:**
- **Simulated on the CPU,** in fixed-size arrays (4096 particles proposed): speed, gravity, drag, and size and colour over life. It allocates nothing per
  frame, can be tested without a GPU, and repeats exactly from a seed, so screenshots do too. The GPU would only pay off at far higher counts.
- **Effects are plain data** (`ParticleEffect`: count, speed and its spread, life, size, colours, gravity, drag, stretch along the motion).
  The game calls `burst(effect, position, velocity)`. Kiln has no named effects; Taw's values live in `game/`. When the arrays are full, new ones are dropped.
- **One instanced draw** of camera-facing quads, read from a mapped buffer per frame in flight. Premultiplied alpha, so one pipeline draws both additive
  sparks and covering dust, with a round shape computed in the shader: no textures.
- **Drawn after the TAA resolve, before tonemapping,** tested against the scene's depth. TAA has no motion for particles and would probably dim a spark a few
  pixels wide to almost nothing (expected from its clip, not measured). The price: the glass marble doesn't refract them, and one behind it shows in front,
  as the marble writes no depth. Decided by the user, 2027-01-01.

**Sub-steps:**
- 22.1 ✅ done (2027-01-01) **The system and its drawing** ([archived](plan-history.md#step-22-particles-from-plan-221)): a burst of 200 sparks costs 0.07 ms
  on the GPU and 9 µs on the CPU (PERF.md).
- 22.2 ✅ done (2027-01-01) **Taw's first effects:** the star's glitter and dust (19.1a) and sparks off a bumper, judged by the user in the playground.
- *Later, each when wanted:* falling off, dust where the track falls away, impacts.

**Not in it:** collisions, lit or shadow-casting particles, textures, an editor, bloom (so a glow is the sprite's own soft edge).

**Order:** 22.1, then 19.1a with 22.2; one PR each.

### Step 23: Kiln in parts, with advanced rendering, for visual demos · 🚧 in progress (plan approved 2027-01-02)
Goal (user, 2027-01-02): a modern, cross-platform, fast engine with a low footprint and advanced rendering techniques, used for procedurally generated
visual demos as well as Taw. **Kiln is now the main driver, and Taw stays a first-class game on it** (HANDBOOK A-120). A program takes only the parts it
wants, from everything down to pure rendering.

**Before 23.1:** one library always brought in Jolt, ImGui, SDL and audio. **Still so:** `Renderer` has a fixed order of passes, creates all of them at startup, and gives a
program no place for a pass of its own. `falling-boxes` was 5.5 MB stripped, 1.75 MB compressed (Release, Linux, without its shaders and font).
Size is measured and kept low, but 64 KB is not a goal: Vulkan setup, SDL and the C++ runtime rule it out.

**Approach:**
- **One CMake target per part:** `kiln::core` (with `platform`), `kiln::render` (with `procgen` and `scene`), `kiln::physics`, `kiln::audio`, `kiln::ui`,
  `kiln::debug_ui`; `kiln::kiln` stays as all of them, so Taw doesn't change. `KILN_PHYSICS`, `KILN_AUDIO`, `KILN_UI` and `KILN_DEBUG_UI` (on by default)
  decide what is built and downloaded. Parts are chosen at build time: no plugins, no virtual interfaces.
- **A small render graph:** a pass names the images and buffers it reads and writes; the graph places the barriers, shares memory between short-lived
  images and times each pass. Built once and again on resize or a settings change, so a frame allocates nothing. Today's passes move onto it, and a
  program adds its own. Without it every new technique adds barriers by hand to `renderer.cpp`.
- **Passes are optional:** one that isn't asked for creates no pipeline, image or shader file.
- **Techniques come when a demo needs them,** each with its GPU cost in PERF.md and a switch. Ray tracing stays optional: Kiln must run without it.

**Sub-steps,** one PR or more each:
- 23.1 ✅ done (2027-01-02) **Kiln in parts** ([archived](plan-history.md#step-23-kiln-in-parts-from-plan-231)): `minimal` is 3.7 MB stripped, 1.15 MB compressed
  (PERF.md). **Open:** `minimal` hasn't been built on Windows.
- 23.2 **Kiln in its own repository** (⏳ planned; plan below approved 2027-01-02, with the submodule). *Done when* both repositories' CI is green, and Taw builds and passes
  its verify wrapper from a fresh clone. The steps below then move to Kiln's plan.
- 23.3 **The render graph,** with today's passes on it. *Done when* Taw's benchmark views look the same, its GPU times are within the noise, and
  there are no validation messages or allocations per frame.
- 23.4 **Passes of a program's own, and optional passes.** Fullscreen and compute passes, and shaders reloaded when saved (development builds only).
  *Done when* `minimal` draws a raymarched scene that hides and is hidden by a mesh, and creates none of the unused passes.
- 23.5 **The first demos: single scenes,** each one place with a fixed or slowly circling camera (user, 2027-01-02). The first is a raymarched landscape with
  fog, and brings bloom. Each later scene adds one or two techniques, order open: volumetric light and clouds; depth of field; GPU particles in the
  millions; meshes generated on the GPU, drawn indirectly; global illumination; ray-traced shadows and reflections.
  *Done when* the user likes the first scene and it runs at 60 fps at 1080p on the laptop.
- 23.6 **A scripted camera and a timeline:** camera paths, cuts and values over time, motion blur, and a fixed-step mode that writes frames for video.
  *Done when* a demo plays from start to end and every run draws the same frames.
- 23.7 **Skeletal animation:** joints, poses blended and made in code (walk cycles, inverse kinematics), skinned on the GPU, with motion vectors for TAA.
  *Done when* a generated creature walks through a scene.
- 23.8 **Physics in the demos,** on `kiln::physics`: many bodies drawn instanced, then ragdolls on 23.7's skeletons.

#### 23.2 in detail: the extraction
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

**What decides in the demos:** visual fidelity first, within a budget each demo states before it is built (frame time on the laptop, program size); both
are measured and go in PERF.md.

**Where the demos live:** in Kiln's repository, under `demos/`, so an engine change and the demo that needs it are one PR. Kiln's CI doesn't build Taw: Taw
moves to a newer Kiln in a PR of its own, where its full checks run, and a change that breaks Taw is fixed before that merges.

**Not in it:** an editor, a scripting language (camera scripts are C++ data), a scene file format, networking, other graphics APIs, and asset import (glTF):
models and animations are generated, which keeps programs small. Reconsider import if generated characters don't look good enough (23.7).

**Risks:** 23.3 touches every pass Taw draws, so it must not overlap other rendering work. From 23.2 on, a change to both engine and game
takes two PRs. Each technique costs upkeep; one no demo uses is removed.

### Track A: Audio
A.1 rolling, A.2 impacts, A.3 checkpoint and finish sounds and A.4 moving pieces and wind are built and tuned by ear
([archived](plan-history.md#track-a-audio-completed-sub-steps)). Later sounds follow the same pattern: a recorded or generated clip with minimal live
changes, compared by ear.

### Later (not in the first pass)
- **Ideas of the user** (2026-12-31), each needs a plan first:
  - *A particle system* in Kiln, general, as any game wants one: now Step 22. Planned uses here: pickups when taken (Step 19), an effect for dying, on spikes or
    by falling, a celebration at the finish line; also dust and splinters where the track falls (15.4e3) and at impacts.
  - *Spikes:* an obstacle that kills: touching one counts as a fall, back to the last checkpoint. Some stand still, others go up and down through the
    platform, as the cherry blocks do (`[[mover]]`).
  - *Speed boosts:* a square area on a platform with an arrow pointing forward, which speeds up the marble that rolls over it.
- **The falling track beyond Insane** (user decision 2026-12-31; after 15.4e3b, as the test driver must race it first). On Insane it is part of the difficulty and can't be
  turned off. No separate modes: every course has its clock, best and ghost already, so a time attack would be the same game twice.
  - *A "Falling track" switch* where a random course is generated, for the lower difficulties: a pace for each, and a best and a ghost of its own, as it is another challenge.
  - *A hand-made course built around it.* The five courses stay as they are: they are made to wait on, and their routes aren't timed.
- Brushed brass edge strip on the movers (split from 10.2e, user decision 2026-12-18): `brushed_steel.frag` with a
  brass colour and marks along an object axis, so moving pieces read as fitted.
- Bloom, fake caustics under the marble. (MSAA is the fallback if TAA ever loses a
  playtest.)
- Per-occluder sun transmittance (array layers, one per SunOccluder): the shared map lets glass spheres that overlap as
  seen from the sun filter each other's light (HANDBOOK A-044). Only matters with several marbles.
- Cheaper wood grain (HANDBOOK G-006): the procedural pattern roughly doubles the scene pass at 720p. Options: fewer
  noise octaves where the pattern is faded anyway, a baked 3D grain texture, or deriving the fibres from the rings'
  noise. Measure with a pinned GPU clock first.
- Level hot reload.
- From Step 10, if playtests want them: checkpoints in levels 1–2, a funnel or bowl, a seesaw, surface types (felt,
  polished varnish), a special marble for all hidden medals.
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
- Controller extras (light bar, tilt steering).
- A follow camera that turns with the course by itself: against G-114 as it stands.
- macOS via MoltenVK.
- Exclusive (mode-setting) fullscreen: only if tearing or presentation ever demands it over SDL borderless
  (A-069); `SDL_SetWindowFullscreenMode` is the place.

## Toolchain (checked 2026-12-10)

All current: GCC 16.2, clang/lld 23.1, CMake 4.5, Ninja 1.13, shaderc/glslc 2026.4, SPIRV-Tools 1.4.363,
Vulkan loader/headers/validation layers 1.4.363, Mesa RADV 26.3, SDL3 3.4.22, gdb 18.1, RenderDoc 1.46, ccache 4.14.

On Windows (checked 2026-12-13): clang-cl/lld-link/clang-tidy 23.1.7 (LLVM), Ninja 1.13.2, CMake 4.4.4,
Vulkan SDK 1.4.363.0 (glslc shaderc 2026.4, validation layers 1.4.363), Visual Studio 2026 with MSVC
14.52.37025 STL and Windows SDK (for clang-cl), Git + GitHub CLI 2.106. The LLVM installer does not add
`C:\Program Files\LLVM\bin` to `PATH`; the Vulkan SDK installer sets `VULKAN_SDK` (machine).
