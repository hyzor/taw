# Taw Handbook

A timestamped log of decisions and findings for Taw and the Kiln engine.

**Rules:** append-only. Add new entries at the bottom of the relevant section, dated `YYYY-MM-DD`.
To change a decision, add a new entry that supersedes the old one (reference it by its ID) instead of editing it.
IDs: `G-` game design, `A-` architecture and tooling, `F-` findings.

---

## Game design decisions

### G-001 · 2026-12-10 · Glass marble on wooden courses
**Decision:** The player controls a glass marble that rolls through wooden courses.
**Why:** A glass marble showcases reflection and refraction; wood gives a warm, tactile contrast and suits
procedural generation (grain from shaders).
**History:** Considered first a generic marble, then a steel ball (reflections only); glass chosen because it
adds refraction and an interior swirl, and it ties to the engine name (glass marbles are made in a kiln).

### G-002 · 2026-12-10 · Names: Taw (game) and Kiln (engine)
**Decision:** The game is **Taw** (a taw is the shooter marble); the engine is **Kiln**.
**Why:** Short, marble-themed, distinctive; Kiln fits glass-making.
**Considered:** Marblewood, Glass & Gravity, Steelie, Steel & Timber, Swirlbound, and others.

### G-003 · 2026-12-10 · Keyboard-only controls to start
**Decision:** Arrow keys roll the marble (relative to the camera); `R` resets; `Esc` quits. The camera follows
automatically at a fixed angle. Mouse and gamepad come later.
**Why:** Keeps input simple while the core feel is tuned.

### G-004 · 2026-12-10 · Responsive controls are a core requirement
**Decision:** Controls must feel immediate. Rolling uses torque plus a small direct assist force, with stronger
braking when reversing.
**Why:** Pure torque on a sphere feels sluggish to start and stop.

### G-005 · 2026-12-10 · Procedural marble and levels
**Decision:** The marble is a plain sphere mesh with its look (swirl ribbons, tint) generated in the shader from
a seed. Levels are generated from a tile description into one merged mesh plus matching collision shapes.
The first level is hard-coded and simple (start pad, straight track with rails, one ramp, goal). Seeded level
generation comes later.
**Why:** No asset pipeline is needed, every marble can differ, and render and collision geometry always match.

### G-006 · 2026-12-11 · Wood: procedural rings in object space, varnish as a clear coat
**Decision:** Wooden pieces get their look from `game/shaders/wood.frag`, not textures: growth rings around a pith
axis parallel to the grain (off the board and slightly tilted, so faces show long stripes and cathedral arches and
end faces show arcs), distorted by value noise, with fine fibres and pores along the grain. The pattern is computed
from the object-space position, so it stays fixed to the piece. Species (maple, walnut) set the vertex color; the
vertex alpha packs the grain axis and a plank seed (`taw::wood_vertex_color()`), and `MeshDraw::params` adds a
per-draw seed and the varnish (strength, roughness), so draws that share a mesh still differ and a merged level mesh
can hold many planks. Varnish is the clear coat of A-042. Ring and fibre contrast fade out where they get finer than
a pixel (`fwidth`), so distant wood doesn't shimmer.
**Why:** No assets or UVs needed (the bevelled meshes have no per-face UVs, A-041), no two planks alike, and the
grain lines up correctly across a piece's faces, which a 2D texture can't do on a box.
**Cost:** scene pass ~0.45 → ~1.0 ms (Debug, 1280×720, uncapped, Radeon 780M). The GPU clock wasn't pinned (shared
laptop), so the runs were compared by their ratio to the unchanged shadow pass: scene ÷ shadow 2.2 on `main`, 7.1 with
wood; 6.8 with wood unlit, 2.0 with the lighting and coat but no pattern. So the pattern is most of the cost, not the
coat. Hashing each noise lattice point once instead of once per axis made no clear difference. A cheaper grain is a
PLAN "Later" item.


### G-007 · 2026-12-11 · Glass marble: analytic sphere, refracted scene copy, seeded twisted vanes
**Decision:** The marble is `game/shaders/glass.frag`, a transparent material (A-043) on a unit icosphere (5
subdivisions) scaled to a 0.5 m radius. The shader intersects the view ray with the exact sphere (centre and uniform
scale from the model matrix), so neither silhouette nor refraction shows facets. Exact dielectric Fresnel (F-024)
splits a mirror-sharp environment reflection plus the sun's GGX highlight from the refracted ray, which crosses the
interior in 48 jittered steps in object space (the swirl rolls with the ball), gathering the vanes, a milky core and
Beer-Lambert absorption, then refracts out and reads the scene color copy where the exit ray meets the scene's depth
(two projection refinements). Off screen, the sky, or a surface nearer than the marble's front fall back to the
environment. Background light is weighted by (1 - F)² (a sphere's exit Fresnel equals its entry Fresnel, and it can't
trap light by total internal reflection).
**Look:** `taw::MarbleLook` from a 32-bit seed (lowbias32 streams, `game/src/hash.hpp` = `game/shaders/hash.glsl`):
2-4 vanes through the axis, twisted about it (angle + twist × height), narrow (they end at a seeded `reach` of
0.35-0.65 radius and fade towards the poles, so clear glass shows around them), soft edged and slightly translucent
face-on; colors from 8 curated palettes; 4 glass tints; a core density. The shader decodes the same look from the
seed in `MeshDraw::params.x` (exact as a float up to 2^24); a debug output lets the self tests compare GPU and CPU.
Rolling: the marble turns by distance / radius about the horizontal axis across its movement. `--marble-seed N`, and
`N` steps to the next seed.
**Why:** exact silhouette and refraction at no mesh cost; the swirl stays fixed in the glass as it rolls; any number
of distinct marbles without assets.
**Rejected:** full-plane vanes (the first version): seen face-on they fill whole sectors with color, and the ball
read as painted plastic rather than glass.
**Cost:** `transparent` pass 0.225 ms, of which the copy (with its barriers and the rendering restart) 0.135 ms and
the glass draw ~0.09 ms (Debug, 1280×720, uncapped, Radeon 780M, GPU clock not pinned).

### G-008 · 2026-12-11 · Levels are data files of pieces, with open edges (supersedes G-005's level part)
**Decision:** A level is a hand-editable TOML file (`game/levels/level1.toml`) listing pieces: `[[platform]]`
(maple planks, placed by the centre of its top face), `[[ramp]]` (maple planks up the slope, placed by the centre of
its low edge, rising towards `direction`), `[[block]]` (a walnut box, placed by the centre of its bottom face), plus
`[start]`, `[goal]` and an optional `kill_height`. The game loads it at start-up (`--level <path>` picks another
file). Edges are open, with no rails: the marble can roll off and fall, and falling below the kill height means
respawning at the start (Step 8). The first level: a start platform, a ramp up 1 m over 4 m, an upper platform with
a walnut block, the goal.
**Why:** The user wants to tune levels by editing a file ("raise this platform"), without a rebuild; pieces with
explicit sizes map directly to that, where G-005's tile grid would need a tile size and height steps to be worked
out first. Falling off is part of the challenge. A seeded generator can come later as something that *outputs*
pieces, and rails as a piece type.
**Errors:** unknown keys, missing keys, wrong types and out-of-range values fail the load with
`file:line:column: message`, so a typo never silently does nothing.

---

### G-009 · 2026-12-11 · The marble is a glass rigid body; falling below the kill height respawns it
**Decision:** The marble is a Jolt dynamic sphere (`game/src/marble.{hpp,cpp}`): radius 0.5 m, soda-lime glass
(2500 kg/m³, so 1309 kg), friction 0.5 and restitution 0.3 against varnished wood (`kWoodMaterial` in `level.hpp`),
continuous collision on. The level's collision shapes are one static body (`add_level_body()`, A-048); the test scene
gets one from its floor, block, ramp and spheres. Each tick: input, `step(1/240)`, then the body's pose is copied into
the marble's scene transform, which the renderer interpolates. Below the level's kill height, or on `R`, the marble is
put back at the start at rest (`World::reset()` plus `Scene::teleport()`, so it doesn't streak across the level).
Rolling resistance is angular damping 0.2 (a rolling marble loses 2/7 × 0.2 ≈ 5.7 % of its speed per second); Jolt
has no rolling friction, and whether damping reads right (it also slows a spin in the air) is for the user's playtest.
If it doesn't, a contact-based rolling-resistance torque replaces it (PLAN Step 8). The arrow keys apply a placeholder
torque about the level's axes for a 3 m/s² push on flat ground (τ = a · m · r · 7/5, below friction's μ g limit),
until Step 9's camera-relative controls.
**Measured** (level 1, `game/src/self_test.cpp`): dropped, the marble rests on the start platform at its radius
(0.5000 m); the push gives 1.478 m/s after 0.5 s (expected 1.5); pushed forward it climbs the ramp onto the upper
platform in 2.45 s, hopping about 7 cm over the crest; released halfway up the ramp it rolls down onto the start
platform at 2.544 m/s against 2.607 m/s for lossless rolling without slipping (2.4 % lost at the sharp joint between
ramp and platform, a real impact for a rigid ball; this check uses a marble without rolling resistance, so it measures
only the energy lost elsewhere). In the game the step takes 5.8 µs on average, 76 µs at most (Release), with zero
steady-state heap allocations.
**Checked separately** (a manual run, not a self test): with a throwaway level whose start lies beside the platform,
the marble falls, reaches the kill height in 1.09 s (free fall predicts 1.09 s) and respawns, every time.

### G-010 · 2026-12-11 · Rolling resistance as a contact torque, 1.5 m/s² (supersedes G-009's angular damping)
**Decision:** The user's playtest of G-009: the marble kept rolling far too long after the keys were released.
Angular damping removes a fixed fraction of the speed per second (5.7 % at 0.2), so the marble slows exponentially
and creeps on. More sliding friction wouldn't help: it is what makes the marble roll instead of skid, and it does no
work on a marble rolling without slipping. As planned for this case (PLAN Step 8), `apply_rolling_resistance()`
(`game/src/marble.cpp`) replaces the damping. Before each step it casts a ray down from the marble, ignoring the marble
itself (`World::cast_ray()` gained an `ignore` body). If the marble touches the surface below (its centre within
1 cm of one radius from the surface's plane), a torque opposes its rolling: the rolling part of its angular velocity
(about axes in the surface; spin about the normal is left alone), for a deceleration of `kRollingDeceleration` =
1.5 m/s² on the flat, scaled by cos θ (the normal force) on slopes, and capped so it stops the marble rather than
reversing it. In the air, or asleep, nothing is applied, so the resting marble can sleep. The push rises from 3 to
4 m/s² (net 2.5 m/s² while pushing; still below friction's μ g ≈ 4.9 m/s² skid limit).
**Why these numbers:** real glass on varnished wood has a rolling resistance near 0.002 (≈ 0.02 m/s²) and would roll
for minutes; 1.5 m/s² is a game value: from 3 m/s the marble stops in 2 s after 3 m. A consequence: a marble at rest
stays put on slopes under about 12° (where 5/7 g sin θ < 1.5 cos θ), and on level 1's 14° ramp it rolls down slowly.
**Measured** (self tests on level 1): released rolling at 3 m/s it stops after 2.99 m in 2.00 s (expected 3.00 m, 2 s)
and then falls asleep; pushing gives 1.257 m/s after 0.5 s (net 2.5 m/s² expected: 1.25); pushed forward it climbs
the ramp onto the upper platform in 2.63 s.

### G-011 · 2026-12-11 · Spinning resistance: a stopped marble doesn't keep spinning (refines G-010)
**Finding:** In the user's playtest the marble kept spinning about the vertical after it had stopped. Glancing off the
walnut block (or an edge) sets it spinning like a top, and nothing slowed that: a sphere touches a plane at one point,
so Jolt's contact friction can't resist spin about the contact normal, and G-010 left that spin alone on purpose. A self
test reproduced it: rolled into the block's corner at 3 m/s, the marble stopped but kept 2.19 rad/s about the vertical.
**Fix:** a real marble's contact patch rubs against the surface (drilling friction), so `apply_rolling_resistance()`
also opposes spin about the contact normal, at the same angular deceleration as rolling (1.5 m/s² / r = 3 rad/s², about
the centre: moment of inertia 2/5 m r²), scaled by the normal force and capped so it stops rather than reverses. The
test now ends at 0.000 rad/s with the marble asleep; the 2.19 rad/s spin stops in about 0.7 s.

### G-012 · 2026-12-11 · Rolling resistance: a small constant part plus a speed-proportional part (refines G-010)
**Decision:** The user's third playtest: relax the rolling resistance slightly, and a marble stopped on the ramp took
far too long to roll back down, barely gaining speed. Both came from G-010's single constant deceleration of
1.5 m/s²: on level 1's 14° ramp it cancelled 1.46 of the 1.70 m/s² that rolling down the slope would give. Rolling
resistance is now `kRollingResistance` + `kRollingDrag` × speed = 0.3 m/s² + 0.5/s × v (the constant part scaled by
cos θ on slopes; spin about the normal slows by the same law at its surface speed, G-011). The constant part is small,
so a stopped marble rolls off the ramp at 1.41 m/s² (it stays put only below ~2.5°). The speed-proportional part (real
rolling losses and air drag grow with speed) still brings it to a stop on the flat, gently: from 3 m/s in 3.6 s after
3.9 m (G-010: 2 s, 3 m). It also gives the placeholder push a top speed of (4 - 0.3) / 0.5 = 7.4 m/s on the flat.
**Measured** (self tests on level 1, against the closed-form solution of dv/dt = A - k v): pushed for 0.5 s, 1.640 m/s
(expected 1.637); released at 3 m/s it stops after 3.84 m in 3.56 s (expected 3.85 m, 3.58 s) and then falls asleep;
stopped on the ramp it reaches 1.111 m/s after 1 s (expected 1.108); pushed forward it climbs onto the upper platform in
2.78 s.

### G-013 · 2026-12-11 · Near-real rolling resistance, a release brake on flat ground, a top speed for the push (refines G-012)
**Decision:** The user's fourth playtest: much better, but rolling down a slope still didn't pick up speed fast enough.
With G-012's 0.3 m/s² + 0.5/s × v, level 1's ramp took 3.0 s from rest to the bottom, ending at 2.2 m/s; lossless rolling
takes 2.2 s and reaches 3.7 m/s. Most of the gap was the speed-proportional drag, and that drag was also what stopped the
marble on the flat: one resistance law can't do both. Stronger gravity was offered (a 1 m marble at real gravity plays
like a toy track in slow motion) and declined: falling feels right. Chosen with the user, three parts:
- Rolling resistance close to real glass on varnished wood: `kRollingResistance` 0.2 m/s² + `kRollingDrag` 0.05/s × v.
  The ramp from rest: about 2.4 s, 3.4 m/s at the bottom.
- A release brake: while no push is given and the ground is near flat, rolling slows by a further 1.0 m/s² + 0.4/s × v,
  full up to 4° and fading out by 6° (so it doesn't switch on with a jolt at the foot of a ramp). Letting go on the flat
  stops the marble from 3 m/s in 1.7 s after 2.2 m; on slopes it rolls freely. It is player intent, not physics, and the
  natural place for it once Step 9's controls exist.
- A top speed for the push: it fades to nothing at 7 m/s along the push (pushing against the motion keeps all of it),
  since the low drag no longer limits speed. With rolling resistance the push levels off near 6 m/s on the flat.
Spinning resistance (G-011) keeps its own rate, 3 rad/s², no longer tied to the rolling law.
**Measured** (self tests on level 1, against the closed-form solutions): stopped on the ramp it rolls off at 1.51 m/s²
and reaches 1.470 m/s after 1 s (expected 1.468; G-012: 1.11); released at 3 m/s on the flat it stops after 2.19 m in
1.67 s (expected 2.20 m, 1.68 s), then sleeps; pushed for 0.5 s, 1.636 m/s (expected 1.633); glancing off the block it
comes fully to rest.

### G-014 · 2026-12-11 · Camera-relative controls with a fixed heading, an assist and a reverse brake (Step 9.1)
**Decision** (chosen with the user): the follow camera keeps one heading per level (`camera_yaw` in the level file,
degrees, default 0), so "relative to the camera" means the arrows always push in the same screen directions. A camera
that swung round behind the marble's motion would rotate the controls under the player's fingers; turning with the
course is a "Later" option. The timer (Step 9.2) starts on the first push. The push keeps G-013's model (4 m/s², fading
to nothing at 7 m/s along it, the release brake on flat ground) with two additions, both a force at the centre plus
the 2/5 m r a of torque that keeps the marble rolling, so they use no grip (a torque alone is limited by friction to
μ g ≈ 4.9 m/s²):
- **Assist:** 0.75 of the 4 m/s² is delivered this way. On the ground the total is unchanged; in the air it is the only
  part that moves the marble (the torque part only spins it), so a jump can be corrected a little but stays committed.
- **Reverse brake:** pushing against the motion on the ground adds up to 2 m/s² (scaled by how directly against the
  motion the push is, faded in over the first 0.5 m/s so a marble at rest gets the plain push).
**Measured** (self tests on level 1): pushing back at 4 m/s slows the marble to 0.5 m/s in 0.558 s (expected 0.554;
0.813 s without the brake); in the air the assist gives 0.185 m/s after 0.25 s (expected 0.1875); the push from rest is
unchanged (1.636 m/s after 0.5 s).

### G-015 · 2026-12-11 · A run: clock from the first push, falls counted, goal pad, title bar (Step 9.2)
**Decision:** A run (`game/src/run.{hpp,cpp}`) is Ready → Running → Finished. The clock starts on the first push
(chosen with the user), so looking around at the start doesn't count, and stops when the marble reaches the goal.
Falling off respawns the marble and counts a fall, with the clock still running: falls cost time, and the count shows
how clean the run was. `R` restarts the run (time and falls to 0). The goal counts when the marble's centre is over the
1.5 m pad and within 10 cm of resting on it, so rolling across it ends the run but flying high over it doesn't; one
check per tick after the physics step, no sensor body. Until there is a HUD, the title bar shows the run
("Taw · First steps · 12.4 s · 1 fall"; tenths rounded down while running, hundredths when finished) and finishing
is logged. Level 1 became a course: the old start, ramp and block, then a bridge narrowing to 1.2 m, a landing that
jogs right round a block, a second 1.2 m bridge and a ramp down to the goal platform (35 m long).

### G-016 · 2026-12-12 · Levels first, then pieces (Step 10)
**Decision:** More courses come before new piece types. Levels 2 ("Switchbacks") and 3 ("The Gauntlet") are
built only from platforms, ramps and blocks, so their difficulty can be playtested and tuned before rails,
pegs, checkpoints or banked platforms add code that depends on how hard a course should feel. The new pieces
then land in that order — rail, peg, checkpoint and progression, banked platform — each with a level or test
course that shows it, as Step 10 in PLAN.md.
**Why:** Level 1 proved the pieces and the feel (35 m, 1.2 m bridges against a 1 m marble). The open design
question is difficulty, not geometry: how narrow, how steep (level 2's final ramp is 21°, against level 1's
14°) and how much a late fall should cost. Playtesting answers that cheaper than building pieces first. It
also surfaced the ordering constraint: without checkpoints, a longer level punishes a fall near the goal
with a full restart, so checkpoints come before any level longer than these two, not after.

### G-017 · 2026-12-12 · Static courses are too easy to crawl; difficulty needs commitment and timing
**Finding:** The first versions of levels 2 and 3 (slalom, offset 1.1–1.2 m bridges, jogs, ramps) were
playtested and were way too easy. With a 4 m/s² push, a release brake and reverse braking, any static
section can be taken slowly and precisely; narrowing a bridge only makes that crawl more tedious, not
more interesting. Level 1's difficulty worked because it was the first course, not because its geometry
was demanding.
**Decision:** Difficulty comes from commitment, speed and timing, in that order. Levels 2 and 3 were
reworked in the same PR around moves that cannot be crawled: downhill gates taken at speed, holes, gaps
that need about 4–4.5 m/s to cross (with a narrow side bridge as the slow alternative in level 2), small
turning pads, speed bumps, and 26–27° climbs to small goal pads. Moving platforms and obstacles move up
to Step 10.2, ahead of banked platforms: kinematic movers (shuttle, lift), a rotating spinner/gate, pegs
and rails. This supersedes the piece ordering in G-016 (rails and pegs first); G-016's levels-first
decision itself stands. A course with timing in it is the goal; static narrowing alone is not.
**Why:** A marble game is about momentum. Sections that punish hesitation (a gap, a downhill gate) or
require waiting for the right moment (a shuttle, a spinner) use the physics the game already simulates
well, where a 0.9 m beam only tests patience.

### G-018 · 2026-12-12 · Level 1 is the introduction: easy, one idea at a time
**Decision:** The reworked levels 2 and 3 (G-017) are moving in the right direction, and level 1 should
always be easy and act as an introduction. "First steps" is fleshed out from 35 m to about 48 m so it
teaches the game's ideas one at a time, safely: a wide start, a gentle 14° ramp, a block to pass, bridges
that narrow as you go (1.6 m, then 1.4 m, then the 1.2 m that level 2 starts from), a wide slalom, a
0.5 m drop onto a wide landing, a speed bump, a hole placed off to the side so it can be noticed and
rolled round, and a gentle ramp down to a wide goal platform. Nothing in level 1 needs speed or timing;
commitment arrives in level 2.
**Why:** An introduction that is merely short teaches little, and one that is hard teaches frustration.
Each later course can then assume the player has seen bridges, blocks, drops, bumps and holes in a form
where failure was cheap, and can ask for them at speed.

### G-019 · 2026-12-12 · Game and level design get their own live document
**Decision:** `GAME_DESIGN.md` holds the design side of Taw — vision and pillars, core loop, controls and
feel numbers, difficulty philosophy and tuning tables, level design principles, the piece and obstacle
catalogue, the course roster, aesthetics, scoring/persistence/accessibility, the playtest process, and
open questions. `PLAN.md` remains the implementation plan; engine work is pulled by design needs recorded
there, and design decisions still land in this handbook as `G-` entries.
**Why:** PLAN.md had grown into an engine plan with game design scattered through handbook entries. The
Step 10 playtests (G-017, G-018) showed the open questions are now design questions — how hard, what
pieces, what a course asks, how it looks — and they need one current, tunable document instead of
archaeology across timestamped entries. The first version is grounded in G-001 to G-018 and ends with
seven open questions for the user, starting with how hard Taw really is.

### G-020 · 2026-12-12 · Step 10.2 plan: movers first; pegs are steel
**Decision:** Step 10.2 is split into four PRs: kinematic bodies in Kiln physics (10.2a), shuttles and
lifts as a `[[mover]]` piece with a `travel` vector, period, phase and dwell (10.2b), a spinner (10.2c),
then pegs, rails and banked platforms (10.2d, banked moved forward from 10.4). The marble's rolling
resistance, brakes and push top speed become relative to the surface under it, so a mover carries it by
friction. Pegs are **steel**, not walnut (user decision): a physically based metal material with
conductor Fresnel and anisotropic GGX (sun and IBL) for turned steel, which later also gives the brass
fittings. Pieces are tuned on a test course (`movers.toml`) before level 4 uses them. This supersedes the
piece order of G-016 and G-017 (banked platforms after checkpoints): banked platforms now come in 10.2d,
before checkpoints (10.3). G-016's constraint still holds — checkpoints come before any longer level — because
the test course stays short and level 4 waits for 10.3.
**Why:** timing is what the static levels lacked (G-017), so movers lead. A round steel post among wooden
track is the craftsman's-marble-run look (GAME_DESIGN §1) and reads at once as a hard, round deflector;
isotropic `lit.frag` would make it look like grey plastic, against the physically based preference.

### G-021 · 2026-12-12 · A playground level for physics and handling; two test scenes
**Decision:** `game/levels/playground.toml` (`taw --playground`) lays out every piece as a test station round
a start hub — slope ladder (10, 14, 21, 27, 33°), bridge ladder (2.0, 1.4, 1.2, 1.0, 0.9 m), gates (1.8, 1.4,
1.2, 1.05 m), speed bumps (0.18 and 0.3 m), a hole, three jump lanes (1.0, 1.4, 1.8 m gaps, 0.8 m drop),
stairs with a missing step and a 26° climb — using the difficulty numbers of GAME_DESIGN §4. Each new piece
in Step 10.2 gets a station there in the PR that adds it (this replaces the planned `movers.toml`). It is a
shipped level file, so it loads in the self test and can be edited without a rebuild. There are now two test
scenes with separate jobs: `--test-scene` for rendering and materials, `--playground` for physics and feel.
**Why:** user request: mover feel (F-033) and the existing numbers are to be tuned by playtesting, and a
course mixes too many things to compare one slope or width against the next. Side-by-side stations make the
difficulty table something the player can feel in a minute.

### G-022 · 2026-12-12 · Movers: one piece, eased legs, cherry wood, extra grip
**Decision:** shuttles and lifts are one `[[mover]]` piece: a cherry-plank slab travelling by a `travel`
vector with `period`, `dwell` (a pause at each end, default 0.5 s) and `phase`. Between dwells it eases
(smoothstep), so it starts and stops gently; its peak speed and acceleration (1.5 and 6 × travel / leg time,
and per leg squared) are logged at load. Its position is a pure function of run time in ticks, so runs
replay identically at any frame rate; `R` resets mover time, a fall does not. Each mover is its own entity
and kinematic body (A-051), moved every tick. On a kinematic surface the marble's rolling and spin
resistance are relative to the surface (its angular velocity subtracted), the push's top speed and reverse
brake use the velocity relative to the surface point under the marble, and the release brake grips harder
by `kMoverGrip` = 2.0 m/s² (F-033): together they hold a released marble still on a mover accelerating up
to about 4.5 m/s². Cherry albedo (linear 0.28, 0.065, 0.028) separates movers from maple track and walnut
obstacles (GAME_DESIGN §8).
**Measured** (self test, 3 m shuttle with 2.5 s legs, peak 2.9 m/s²): the released marble drifts 0.134 m
and slides at up to 0.215 m/s relative to the shuttle without the grip, 0.007 m and 0.013 m/s with it.
Real rolling resistance and the release brake alone already hold a gentle shuttle; the grip makes riding
feel solid and leaves headroom for faster movers. Both numbers are starting points for the playground
playtest, not final.
**Why:** one piece with a vector covers shuttles, lifts and diagonals with no extra code; easing and dwell
make boarding readable (GAME_DESIGN §6 mover rules: prefer dwell, carried by friction, not glued).

### G-023 · 2026-12-12 · Playtest: movers and the playground feel right
**Finding:** the user's first playtest of the playground with movers (PR #51): everything feels nice; the
movers behave as expected; the extra grip on movers (`kMoverGrip` = 2.0 m/s², G-022) is liked — a released
marble rides a shuttle or lift with it, without the player having to push and balance it.
**Consequence:** keep the grip and the current mover numbers (peaks up to 3.3 m/s² on the riding shuttles,
4.5 m/s² on the sideways one) as the baseline for level 4. Tuning them now needs a playtest reason.

### G-024 · 2026-12-12 · Playtest: camera framing right, but too lively; look-ahead joins the focus spring
**Finding:** the user's playtest of A-052: fundamentally right, but the camera moved around a bit too much
and went too far forward when rolling forward. The cause was structural, not just the numbers: the
look-ahead had a spring of its own, so on a stop the focus spring caught up forward while the look-ahead
fell back, and the camera lurched forward and crept back. **Change:** the look-ahead is added to the focus
spring's aim instead of being smoothed separately (one spring, one direction of motion), and the backing-up
view is gentler (pitch 49° → 44°, its spring 3 → 2 /s).

### G-025 · 2026-12-12 · Collisions jerked the camera; no look-ahead rolling forward
**Finding:** the user: a sudden full stop (the marble at speed hitting a static block) made the camera jank,
almost causing motion sickness. A look-ahead that follows the raw velocity jumps back the moment the
marble stops: from 6 m/s the camera's deceleration starts at ~90 m/s², against ~22 m/s² peak (easing in)
for the plain follow. A simulation of the camera springs showed smoothing the look-ahead trades that jolt
for a drift past the marble and back (0.2–0.6 m), which the user also disliked. **Decision:** no look-ahead
while rolling forward: it only applies while backing up, scaled by the backing-up framing, where it cancels
most of the focus spring's lag (0.15 s of 0.2 s) so the marble sits higher on screen. Both are driven by the
marble's velocity smoothed at 4 /s, so a bounce off a block doesn't flip the view. Self tests: a dead stop
from 6 m/s peaks at the plain follow's 22.1 m/s² without swinging past; a quarter-second bounce back at
1.8 m/s leaves the framing at 0; backing up still frames fully, look-ahead capped at 1 m.

### G-026 · 2026-12-12 · Playtest: backing-up view pitched too much; pull back instead
**Finding:** the user: going backwards, the camera pitched a bit too much, and it should move back a bit.
**Change:** backing-up pitch 44° → 36° (the normal view is 27°), backing-up offset 7.4 → 8.6 m behind the
focus (1.9 m further than the normal 6.7 m), so backing up shows more by pulling back than by tilting.

### G-027 · 2026-12-12 · Spinner: a start angle, an arm over the marble's centre, wrapped at 720°
**Decision:** `[[spinner]]` (Step 10.2c): one or two cherry arms on a walnut hub (a block until the cylinder
mesh in 10.2d), turning about Y at `speed` degrees/s, `direction = "clockwise"` or `"counterclockwise"` seen from above
(the user asked for it to be explicit; a negative speed is rejected rather than meaning reverse), from `angle`. The start is an angle, not the planned
`phase` in seconds: for a rotation, where the arm points at the start is what a level author pictures. The
arm clears the surface by 2 cm and stands 0.6 m tall by default, above the marble's centre (radius 0.5 m), so
it pushes the marble instead of lifting it or letting it roll over (self test: swept to 2.1 m/s, centre never
above 0.500 m). Speeds 5–360°/s: slower is a static bar, faster reads as random (§4). **Finding:** the angle
is wrapped at 720°, not 360°: a quaternion changes sign over one turn, and a jump from −q to q between two
ticks could read as a whole turn in Jolt's kinematic velocity or the renderer's slerp. Playground station: two
2.8 m arms at 45°/s over a 6 × 6 m pad behind the hub (tips 2.2 m/s, a pass every 4 s).

### G-028 · 2026-12-12 · Playtest: the spinner is done
**Finding:** the user playtested the playground's spinner station (two 2.8 m arms at 45°/s) after merging
PR #53: no changes asked for. The spinner keeps `direction = "clockwise" | "counterclockwise"` as a string
(like ramps' `direction`), not a boolean flag: the user may later add other motion to it (for example rising
and falling while it turns), which would be its own keys, or a separate piece.

### G-029 · 2026-12-12 · Steel pegs: turned steel, livelier bounce; 10.2d split in two
**Decision:** the first metal piece is the `[[peg]]` (Step 10.2d): a round post of turned steel
(`position` on the surface, `radius` 0.05–1 m, default 0.15, `height` 0.1–3 m, default 0.6), a rounded
cylinder (2 cm rims) in mesh and collision alike. The user asked that the glass marble bounce off steel
differently, livelier than off wood, and that steel look properly shiny:
- **Physics:** pegs are one static body of their own with `kSteelMaterial` (friction 0.3, restitution
  0.7), separate from the wooden body (Jolt's friction and restitution are per body; the wood's single body,
  A-048, keeps its seamless rolling). Jolt combines restitution by the maximum, so the marble keeps 0.7 of its
  impact speed off steel against 0.3 off wood (measured by the self test: 0.700 and 0.300), and grips less
  (combined friction 0.39 against 0.5), so a glancing marble slides round the peg. A real glass marble on
  steel keeps more (~0.9); 0.7 is the starting point for the playtest.
- **Look:** Kiln's new conductor model (A-053) through `game/shaders/metal.frag`: measured complex IOR → F0 and
  F82 tint (steel from iron's constants: F0 0.53/0.51/0.50, grazing darker; brass from Cu-Zn, kept for the
  movers' fittings later), anisotropic GGX for the lathe's marks, fine marks and chatter bands in object space
  modulating roughness (no textures, pillar 5). Finish chosen from screenshots: roughness 0.12, anisotropy 0.4
  (0.22/0.65 bent the reflections towards the sky and read as pale plastic, not shiny steel).
- **Tangent:** derived analytically in the shader, not a new vertex attribute (PLAN left this open): the
  marks run around the piece's local Y axis, so the direction across them is cross(around, n), from the object
  position alone. Costs nothing in the vertex format (still 36 bytes) and covers the brass strip later (a
  brushed mode along an object axis is the same few lines). Consequence: each peg is its own draw with its own
  transform (the turning axis is the object's Y), not merged into one mesh; a dozen pegs are a dozen draws.
- **Scope:** 10.2d is split: this PR is the peg and the metal material; the rail and the banked platform become
  10.2e, so the material work gets its own review and playtest.

### G-030 · 2026-12-12 · Playtest: the pegs' sides were too dark; reflections see the floor and the marble
**Finding:** the user looked at the first steel pegs (PR #54): the caps looked good, but the sides were far too
dark, not shiny enough, and should show the glass marble. The cause: a vertical side mirrors directions at and
below the horizon, and the environment cube holds only the procedural sky, whose ground half is a dark
grey-brown; the maple floor and the marble the peg stands among weren't there to reflect.
**Decision:** reflections trace analytic local proxies (A-054): the maple floor through the peg's base, lit by
the real sun and shadows, and the frame's glass spheres (the marble, with Fresnel, a sun glint and its tint).
The peg's finish goes shinier, roughness 0.12 → 0.08 and anisotropy 0.4 → 0.3 (supersedes G-029's finish).
Screenshots: the sides now mirror the warm floor below the horizon and the sky above, and the marble shows as a
squeezed glass ball with the sun's glint on the side facing it. Awaiting the user's next look.

### G-031 · 2026-12-12 · Playtest: satin, not mirror; peg roughness 0.3, anisotropy 0.6
**Finding:** with G-030's finish (roughness 0.08) the pegs read as mirrors: they picked up the maple planks and
looked tan, glassy rather than steel. The user wants them darker and less reflective, the sun and lights
showing on the metal instead of a sharp mirrored scene.
**Decision:** keep the physical F0 (iron) and the reflection proxies (A-054) and change only what a machinist would:
the finish. Turned steel at roughness 0.3 with anisotropy 0.6 (supersedes G-030's 0.08 / 0.3): the surroundings
blur into a grey sheen, the floor is just a soft warm band at the base, the marble's sharp image fades out
(A-054 fades the spheres from roughness 0.25), and the sun becomes a broad streak running up the side.
Awaiting the user's next look; if it should be darker still, the next lever is more roughness (0.4) rather than a
lower F0.

### G-032 · 2026-12-12 · Playtest: between mirror and satin, and darker; roughness 0.18, anisotropy 0.45, tone 0.7
**Finding:** at G-031's satin finish (roughness 0.3) the user wanted the reflections back: the glass marble should
show in the steel, and the sun and lights should glare off it, but not as a mirror (G-030's 0.08).
**Decision:** roughness 0.18, anisotropy 0.45 (supersedes G-031). Below 0.25 the marble's reflection is still
traced at full strength (A-054), so it shows with its glint; the floor blurs to a lower, softer band than at 0.08,
and the sun's highlight is a wider streak. Screenshots compared all three finishes side by side.
The user also wanted the steel darker. Clean iron's F0 (0.53) is the brightest steel gets; working carbon or tool
steel wears a thin oxide skin that greys it. `MetalFinish::tone` scales F0 through the draw's color, and the pegs use
0.7 (F0 about 0.37). Lowering F0 keeps it reading as metal (no diffuse is added), unlike a roughness change, which
would blur away the marble's reflection.

### G-033 · 2026-12-12 · Playtest: the floor reflection only tinted the steel tan; it now shows only at the contact
**Finding:** the user found the floor's reflection in the pegs didn't look like a reflection at all: it turned the
steel tan, and short pegs seen from above were tan up to a line near the top. A vertical side mirrors everything below
the horizon, and A-054's ground proxy fills that with one flat maple colour, without the planks' grain, so over a
3 m reach it read as a tint, not as a reflected floor.
**Decision:** the floor shows in the steel only within 0.4 m (`kFloorReach`, was 3 m): a thin warm reflection where a
peg meets the floor, the rest of the side steel grey (the environment). Screenshots compared reach 3, 0 and 0.4; 0.4
read best. Through and in the reflected marble the reach counts from the marble, which rests on the floor (A-055),
so it still shows what lies behind it.

### G-034 · 2026-12-12 · Playtest: polished steel back; real floor reflections need screen-space reflections
**Finding:** the user found G-032/G-033's pegs worse: too dark (tone 0.7), too many shades (tool marks, chatter
bands and the brushed stretch smearing the sky's gradient), and the marble barely visible. They want polished,
reflective steel that mirrors the marble. Screenshots of a polished finish at floor reaches 0.4, 1 and 3 m showed the
real problem: from above, a polished peg mirrors what is below it, and the only choices with the current proxies are
the sky's dark ground (near black pegs) or the flat maple proxy (tan pegs that don't read as a reflection).
**Decision (user, 2026-12-12):** real floor reflections through screen-space reflections, planned as PLAN 10.2f for
review before any code. Until then: a polished finish (roughness 0.06, anisotropy 0, tone 1; supersedes G-032), the
tool marks fade out with the brushing (`metal.frag`: full at anisotropy 0.4, none at 0), and the floor reach is a
1 m stopgap (supersedes G-033's 0.4 m).

### G-035 · 2026-12-13 · Steel bounce playtested: restitution 0.7 stands
**Finding:** the steel-bounce playtest left open by G-029 has been done (confirmed by the user 2026-12-13).
The marble bouncing livelier off steel pegs than off wood (restitution 0.7 against 0.3, combined friction
0.39 against 0.5, so a glancing marble slides round the peg) works as intended and needs no change. With
the look playtested in G-030 to G-034, Step 10.2d's done-when is met; the remaining metal work is the
reflection quality in 10.2f, not the peg's feel.

### G-036 · 2026-12-13 · Levels 2 and 3 playtested start to finish
**Finding:** the reworked level 2 ("Switchbacks") and level 3 ("The Gauntlet") have been playtested start
to finish (confirmed by the user 2026-12-13). The harder versions — downhill gates, holes, the gap with
its side-bridge alternative, small pads, speed bumps and steep climbs — are moving in the right direction
(G-018), with challenge coming from commitment and speed rather than narrower static geometry (G-017).
That meets Step 10.1's done-when: both levels load in the self test, CI is green, and both have been
playtested complete. Further difficulty comes from the moving pieces in 10.2, not from retuning these
courses narrower.

### G-039 · 2026-12-13 · SSR tuning re-look: flat tan pegs; proxies are the ceiling
**Finding:** with A-067's floor-toned fallback (SSR bottom edge-clamp, maple ground proxy, marble contents
average), low-camera screenshots still show flat tan lower peg halves, grey uppers and a flat-coloured marble
reflection. At low angles most reflection rays from a peg's side leave the screen, so the peg is mostly
fallback, and no fallback colour reads as polished steel: near-black (G-037), pale sky (G-038) and flat tan
(this entry) are the same failure in different colours. The marble proxy likewise has no swirl to show.
Conclusion: metal needs a real image of its surroundings. User decision 2026-12-13: plan a dynamic reflection
cubemap probe (PLAN 10.2g, A-065) before 10.2e; SSR stays as the local-detail layer. GPU cost of SSR and of
the probe both still to measure; 10.2f stays in progress until 10.2g lands and is playtested.

### G-037 · 2026-12-13 · SSR playtest: peg brightness depended on distance; marble shadow blob on the peg
**Finding:** first look at screen-space reflections (10.2f, PR #60) in the playground. Mid-distance pegs
mirror the bright floor and read light; the nearest pegs are very dark and far pegs carry a dark band. The
camera-facing side of a peg reflects downwards past itself: where that floor point is on screen the march
finds bright wood, where it falls below the frame (near pegs) the march exits the screen and the fallback was
the environment's dark lower hemisphere, so brightness tracked camera distance, not the peg. The boundary
between the two staircased in march-step blocks. The marble reflected in the big peg read as a dark oval with
a white glint (the analytic sphere proxy passing the dark environment behind it), and the marble cast a
solid-looking dark blob on the peg's vertical side: the sun-occluder model (A-044) lands its rings on a
sun-facing plane, which is a floor model, not a cylinder one. Fixes in A-066; GPU cost and the re-look are
still open, so 10.2f stays in progress.

### G-038 · 2026-12-13 · SSR re-look: horizon fallback made pegs pale matte; marble oval still grey
**Finding:** with A-066's horizon extension, peg brightness no longer depends on distance and the shadow blob
is gone, but the pegs read pale matte grey-blue, not shiny steel: camera-facing sides reflect downwards, and
the fallback gave them horizon sky where the wooden floor behind/below the camera should be. Shiny metal
needs the contrast -- warm floor below, sky above. The marble reflected in the big peg was likewise a pale
grey oval with no green: the sphere proxy knew only the glass tint (near clear), not the swirl palette.
Supersedes A-066's fallback choice; see A-067. GPU cost and the next re-look still open.

### G-040 · 2026-12-13 · SSR re-look for closeout: planks mirror, accepted interim; marble reflection still bad
**Finding:** the final re-look for Step 10.2f's closeout (playground on the laptop: fly camera low at the big
peg with the smaller pegs behind it at 1280×720, and the regular follow camera with the marble rolled to the
back peg and every peg in view at 1920×1142). Pegs mirror the planks around their base — the march hitting
the real floor, not a fallback colour — and the user accepts the look as the interim step. The marble's
reflection on the pegs still looks bad: the analytic sphere proxy shows only the flat contents average
(A-067), no swirl and no orientation, which is the G-039 ceiling. Decision: close 10.2f as the interim step
with that gap named (its "without tan or black bands" criterion holds for the floor reflection, not the
marble at low angles); the marble in reflections, swirl included, is the dynamic probe's scope (PLAN 10.2g).
GPU cost measured alongside (F-043).

### G-041 · 2026-12-13 · Visible sky: simple blue with drifting clouds; panels stay reflection-only
**Decision:** the background the player sees becomes a simple blue sky (existing zenith/horizon gradient,
pale below the horizon) with slow procedural clouds drifting in the sky shader (PLAN 10.2h, spec'd
2026-12-13 at the user's request). The workshop panels and dark ground are not removed — they stay in the
environment cubemap, where they belong: IBL, the glass environment fallback and the conductor environment
fallback need that ground/panel contrast (G-037–G-040). Consequences accepted for v1: the 10.2g probe
draws the visible sky, so clouds appear in peg reflections frozen at capture time; the glass env fallback
stays cloudless. Cloud coverage/speed/colour start from spec constants and are tuned by eye with the user;
cost is measured against the F-043 views and recorded in PERF.md.

### G-042 · 2026-12-14 · Visible sky: up among the clouds — a cloud sea below, haze at the horizon (supersedes part of G-041)
**Decision (user, while tuning 10.2h):** "the clouds also span below me and in the horizon, I am basically up in
the sky amongst the clouds." The visible sky is no longer pale below the horizon (G-041): a cloud deck fills the
view below (sunlit tops, gaps into deep blue haze), scattered clouds drift overhead, and both merge into a bright
haze band at the horizon. The user then asked for "a bit more of a blue tint": the cloud colours shifted to blue
(haze (0.78, 0.92, 1.25), deck gaps (0.18, 0.32, 0.72), lit tops (1.25, 1.32, 1.50), linear HDR) — a small shift
vanished under AgX, which desaturates bright colours strongly. 3 noise octaves instead of 4 after measuring the
cost (F-044); the user chose the cheaper version. G-041's other parts stand: the workshop panels and dark ground
stay in the environment cube for reflections and ambient light.
**Open:** glass and steel still reflect that dark ground below, while the visible world below is now a white cloud
deck — physically inconsistent. Left for a re-look (PLAN Look and lighting, Later), since brightening it changes the
reflection looks tuned in G-037–G-040.

### G-043 · 2026-12-14 · Probe playtest: pegs mirror the world; glare box and close-up streaks are probe magnification
**Playtest (user, slice 3 / PR #81 screenshots):** "Looking pretty good now, but the glare is like a white box
which you only really notice on the big peg, also the reflection looks kind of odd when the camera is close to a
peg." The pegs mirror planks, sky and the marble with contrast at low and high cameras -- the 10.2g look is
basically there. The white box is a high-cloud cell edge in the probe image: the big peg's flat cap magnifies
the 256² cube (a texel spans tens of screen pixels there), and at steel roughness 0.06 the probe LOD was 0.48,
nearly sharp, but the probe's mips are box averages, not a GGX prefilter like the environment cube's. The
close-up oddness is the same magnification on the cylinder side, streaked vertically by the anisotropic
footprint. Fix: floor the roughness the probe LOD is taken at (`kProbeMinRoughness` 0.15 in lighting.glsl,
both the base sample and the marble lookup), so texel-scale shapes soften while the image, the direct sun glint
and SSR hits stay sharp. Re-playtest wanted: big-peg cap glare shape, close peg side, and the probe pass ms
against the 0.5 ms budget (still unmeasured).

### G-044 · 2026-12-14 · Probe re-playtest: sky reflection good; pale band down the peg side is SSR fade + probe self-occlusion
**Playtest (user, slice 3 / PR #81 screenshots after the G-043 LOD floor):** "The sky reflection is much
better, but there is still this strange reflection going on on the peg's side, it's affected by the camera
movement, where it is." Close-up: a pale washed grey-blue vertical band down the centre of the big peg's
camera-facing side, wood rings below and at the sides, cloud reflection at the right edge; the same blue
streak, narrower, down every small peg. Diagnosis: the band is where SSR's towards-camera fade has switched
the march off (centre rays head down towards the camera, dot with the view direction past the fade), leaving
the probe alone, while the peg's sides get validated SSR floor hits. And the probe's own image of the floor
in front of the peg is occluded by the peg itself from the anchor behind it, so the centre samples the peg's
pale cap/side from the previous capture instead of planks. Fix (A-076): downward rays are exempt from the
towards-camera fade, and the bottom-exit floor fallback blends over the probe on downward rays. Re-playtest
wanted: close peg side (band gone, floor reflection continuous with the sides), swimming in motion, and the
probe pass ms against the 0.5 ms budget (still unmeasured).


### G-045 · 2026-12-14 · Probe re-playtest 2: blue/silver wedge on the big peg is the probe where SSR finds no floor
**Playtest (user, slice 3 / PR #81 video + screenshots after A-076):** the pale band is narrower but a
blue wedge remains on the big peg's upper side bounded by wood below, silver/grey in other views, with
dark cherry triangles at both sides. Diagnosis: the wedge is not clamped cloud colour -- the sky writes
no depth, so the bottom-exit fallback's depth guard already rejects a cloud-sea bottom row. It is the
probe itself: downward centre rays either exit the frame's bottom over the cloud sea below the platform
edge (guard rejects, plain miss) or, camera close, reach the near plane before any floor crossing, and
the probe's image in that direction is cloud sea / the peg's own pale cap (self-occluded from the anchor).
The cherry triangles are the spinner behind the peg reflected in the side normals, which point sideways
and reflect backwards -- geometrically where the spinner is; no false-hit evidence needing a thickness
change. Fix (A-077): a downward march that finds no floor reports a floor exit and lighting substitutes
the ground proxy at the analytic plane crossing, reach-faded. Re-playtest wanted: wedge gone at high and
close cameras, floor continuous, spinner reflection still present at the sides, probe pass ms (still
unmeasured).

### G-046 · 2026-12-14 · Marble reads opaque against the sky: glass substituted the lighting environment for the visible sky
**Playtest (user, PR #81 screenshot beside the big peg):** the marble is translucent over wood and objects
but its upper half is dark grey and opaque against the bright sky/cloud sea. Diagnosis: the scene copy does
hold the visible sky (drawn before the capture, writing no depth), but glass.frag's trace_scene() rejected
sky-depth pixels and substituted the lighting environment cube, whose below-horizon hemisphere is near-black
ground (sky.glsl's kGround, for IBL) with workshop panels above. The upper half's rays refract downwards --
the sphere inverts -- past the platform edge into the cloud deck, so they sampled that dark ground instead of
the bright clouds behind the ball. Fix: a sky-depth pixel returns the copy's colour there (the visible sky
along the ray, cloud deck included); where the copy can't tell (off screen, hidden behind nearer geometry)
the fallback is now the reflection probe's captured scene when one is bound, else the environment as before.
Pinned by a glass self test with no backdrop (sky depth, black clear): the centre keeps only the F0
environment reflection, where the old path refracted the white environment through. Re-playtest wanted:
marble against sky/cloud sea at low camera, translucency over wood unchanged, probe ms still unmeasured.
The ball-lens inversion itself (top of the marble showing the floor, bottom showing the sky) is physical
and intended -- user decision 2026-12-14, keep it.

### G-047 · 2026-12-14 · Probe re-playtest 3: close camera still streaks the peg side; footprint is anisotropic
**Playtest (user, PR #81 screenshots after A-077 and the G-046 glass fix):** "Better. Still kind of messed
up when I get real close with the camera." The wedge is improved and the marble reads translucent against
the sky, but close up the big peg's upper side is a pale silver streaked band over the wood rings, with a
hard-ish transition. Diagnosis: that band is the probe image itself (sky/cloud sea above the horizon, SSR
floor hits below), and a cylinder side's pixel footprint in the probe image is a long thin ellipse -- the
reflection direction rotates fast around the circumference (minified, several 256² texels per pixel) and
slowly along the height (magnified). The isotropic roughness-floor LOD (G-043) blurs both axes by one mip,
so texel-scale cloud shapes streak vertically and the horizon line stays hard. Fix: footprint sampling in
`probe_reflection()` -- `textureGrad` with the direction's screen-space derivatives and an anisotropic
probe sampler (8x, `samplerAnisotropy` now a required device feature), gradients scaled so the long axis
covers at least the roughness blur; where the footprint magnifies on both axes (flat cap close up) the
plain roughness LOD stands, and glass (roughness 0) is unchanged. Pinned by a footprint self test: a ray
sweeping 0.6 rad/px horizontally averages the sky beside a captured red box into the centre pixel, a
0.001 rad/px sweep reads the box at the roughness LOD. What this cannot fix is the 256² face itself: close
enough, one texel still spans tens of pixels vertically, so the band can soften but not gain detail; the
lever for that is face size (512²), whose capture cost is unmeasured -- the probe pass ms against the
0.5 ms budget is still outstanding, and decides whether that lever is affordable. Re-playtest wanted: close
peg side streaks and transition, caps and marble reflection unchanged at normal distance, probe ms.

### G-048 · 2026-12-14 · Marble seam at a platform edge: glass validation switch flips copy/fallback per pixel
**Playtest (user, PR #81 screenshots):** partial sky/platform behind the marble shows sharp boundary
artefacts -- a sky patch in the lower half, and a vertical seam down the centre with the two halves
refracting differently where a platform edge sits behind the ball. Diagnosis: `trace_scene()` in glass.frag
seeks the fixed point where the refracted ray lies at the scene copy's depth; at a depth discontinuity
(platform edge against sky) that fixed point may not exist and the iteration straddles the edge, alternating
platform depth and sky. The old hard validation (copy within 10% depth mismatch, else probe/environment
fallback) then flipped neighbouring pixels between the copy's wood and the fallback's pale sky, drawing the
edge as a straight seam through the ball instead of a refracted, inverted one. Fix: every geometry sample
along the iteration is a candidate weighted by depth mismatch (full within 3%, none past 25%), and the
result blends the best candidate with the sky colour or the fallback, so edge pixels cross-fade. The G-046
sky path is preserved (sky-depth still refracts the visible sky; no candidate, no blend). Pinned by a glass
self test with the backdrop edge through the centre: worst adjacent red jump inside the ball 0.014, against
the backdrop's own ~0.4 jump. Re-playtest wanted: marble at a platform edge, seam gone or softened to a
refracted edge; translucency against sky unchanged.

## Architecture and tooling decisions

### A-001 · 2026-12-10 · C++23, header-based (no C++ modules)
**Decision:** C++23 with clang as the primary compiler (GCC also supported). Headers rather than C++20 modules.
**Why:** The key libraries (SDL3, Vulkan, Jolt, VMA) are C++/C headers; modules still add build and clangd
friction. Rust was considered (memory safety, Cargo), but the renderer would be mostly `unsafe` Vulkan code,
and Jolt and VMA are C++-native. Can revisit modules later.

### A-002 · 2026-12-10 · Custom engine (Kiln) with third-party physics
**Decision:** Write our own small rendering and game engine; use Jolt Physics for physics.
**Why:** The renderer and engine are a goal of the project; physics is a solved problem where a mature library
is better and faster than a custom one.

### A-003 · 2026-12-10 · Library stack
**Decision:** SDL3 (window/input), Vulkan 1.3 core with volk (loader) and VMA (memory), GLM (math),
Jolt Physics (physics), Tracy (profiling, profile builds only), GLSL compiled with `glslc`.
**Why:** Cross-platform, current, widely used. SDL3 over GLFW for gamepad and audio support later.
Vulkan 1.3 features used: dynamic rendering, synchronization2, buffer device address.

### A-004 · 2026-12-10 · Build: CMake + Ninja, dependencies via FetchContent
**Decision:** CMake 4 with presets (`debug`, `release`, `profile`), Ninja, `lld`, `ccache` if present.
Dependencies fetched at configure time, pinned to exact tags, declared `SYSTEM`.
Release and profile builds use LTO (including dependencies). Debug builds use ASan + UBSan.
Our code compiles with strict warnings as errors.
**Why:** Reproducible builds independent of system packages; same flow on all platforms.

### A-005 · 2026-12-10 · Engine/game separation
**Decision:** `kiln` is a static library; `taw` is the executable. Dependency is one-way (game → engine).
Public headers in `kiln/include/kiln/`, implementation in `kiln/src/`. Engine shaders in `kiln/shaders/`,
game shaders in `game/shaders/`.
**Why:** Keeps the engine reusable and the boundaries clear.

### A-006 · 2026-12-10 · Performance and latency strategy
**Decision:** Fixed 240 Hz simulation with input sampled before each tick; render interpolation between ticks;
MAILBOX present mode (FIFO fallback); 2 frames in flight; no heap allocations in the steady-state frame loop;
data-oriented scene; the whole level merged into one draw call; pipelines and IBL data built up front.
**Why:** Responsive controls and efficiency are primary goals. Details in `PLAN.md`.

### A-007 · 2026-12-10 · Lighting as a core engine feature
**Decision:** HDR rendering with tonemapping, PBR (GGX), image-based lighting from a procedural environment
(prefiltered on the GPU at startup), sun shadow map with PCF. The glass marble uses analytic sphere refraction,
Fresnel, absorption, and refraction of the rendered scene through a copy of the HDR buffer.
**Why:** A glass marble is mostly reflection and refraction; lighting quality defines the look of the game.

### A-008 · 2026-12-10 · Logging
**Decision:** `kiln::log` with levels, built on `std::format`. Lines are formatted into a reused per-thread
buffer and written with a single `fwrite`. Default level: Debug in debug builds, Info otherwise.
**Why:** No allocations in steady state, no interleaved lines between threads, no extra dependency.

### A-009 · 2026-12-10 · AI-agent workflow documents
**Decision:** `AGENTS.md` holds the working rules (with `CLAUDE.md` importing it), `PLAN.md` is the live roadmap,
and this handbook is the append-only decision and findings log.
**Why:** The project is largely LLM-driven; decisions and context must survive across sessions.

### A-010 · 2026-12-10 · Platform layer: events-based keyboard, standard clock, automation flag
**Decision:**
- Keyboard edges (pressed/released per tick) come from SDL key events, not from sampling SDL's key-state array
  (which `PLAN.md` originally said). Auto-repeat is ignored; all keys are released on focus loss.
  Keys are physical scancodes (`kiln::Key`, values equal to SDL scancodes, checked with `static_assert`), so SDL
  stays out of public Kiln headers.
- No custom clock wrapper: `std::chrono::steady_clock` is high-resolution and portable.
- `taw --run-for <seconds>` quits automatically, so agents and CI can run the game unattended.
**Why:** Sampling misses taps shorter than a tick; events never do. Reuse the standard library over a wrapper.

### A-011 · 2026-12-10 · Pull requests instead of direct commits to main
**Decision:** All work happens on a branch per step or task and lands on `main` through a PR reviewed and merged
by the user (agents never merge their own PRs). Steps 0 and 1 were committed directly before this rule.
**Why:** Gives a review point for LLM-driven changes and a clean history per step.

### A-012 · 2026-12-10 · Game loop design
**Decision:** `kiln::run_game_loop()` is a template over a `Game` concept (`tick()` + `render()`), not a virtual
interface. Fixed 240 Hz ticks from an accumulator; events pumped right before *every* tick, never between ticks,
so each key press is seen by exactly one tick. Accumulated time is clamped to 24 ticks (100 ms); dropped time is
reported. Render gets `alpha` for interpolation; `kiln::Scene` keeps previous + current transforms
(structure of arrays) and `teleport()` skips interpolation. While minimized, rendering stops and the loop sleeps
until the next tick. Frame cap: display refresh rate until Vulkan presentation paces frames (Step 3);
`--max-fps` overrides (0 = uncapped).
**Why:** Zero-overhead dispatch; input latency of at most one tick plus the frame; no missed taps.

### A-013 · 2026-12-10 · Deferred: per-frame linear allocator and non-transform components
**Decision:** The frame allocator planned for Step 2 moves to Step 4, where command recording first needs scratch
memory; it will use `std::pmr::monotonic_buffer_resource` over a preallocated buffer rather than a custom allocator.
Mesh and rigid-body components are added in the steps that introduce them.
**Why:** No speculative code without a consumer; reuse the standard library.

### A-014 · 2026-12-10 · CodeRabbit reviews on every PR
**Decision:** CodeRabbit reviews all PRs to `main`, with the thorough (`assertive`) profile. The config
(`.coderabbit.yaml`) was generated and validated with the `coderabbit config` CLI (v0.9.9).
**Why:** A second, automated reviewer for a largely LLM-written codebase with performance goals.

### A-015 · 2026-12-10 · Game loop pacing revised (supersedes the pacing part of A-012)
**Decision:** Ticks keep their own schedule independent of the frame cap: each loop iteration runs due ticks,
renders only when a frame is due, then sleeps until the next tick *or* frame deadline, whichever is first.
`ActionMap::axis()` uses `active()` (held, or pressed this tick), so a tap that starts and ends between two ticks
still moves for one tick. Profile builds default to debug-level logging so frame stats are visible.
**Why:** CodeRabbit review on PR #2: with the old pacing, a low frame cap slowed the simulation
(`--max-fps 1` gave 24 ticks/s) and bunched input sampling before each frame; short taps were lost.
Verified: `--max-fps 1` now holds 240 ticks/s at 2 fps.

### A-016 · 2026-12-10 · vk-bootstrap for Vulkan setup
**Decision:** Use vk-bootstrap (`v1.4.363`, matching the pinned Vulkan headers) for instance, physical-device,
device and swapchain creation. It is linked privately into Kiln and never appears in public headers; Kiln stores
plain Vulkan handles. Per-frame code is raw Vulkan through volk (device functions loaded per device).
**Why:** Setup is boilerplate that a well-maintained library does well (AGENTS.md: don't reinvent the wheel);
the per-frame path, where performance matters, stays ours.

### A-017 · 2026-12-10 · Renderer frame structure
**Decision:**
- `GpuContext` (instance, surface, device, queues) → `Swapchain` → `Renderer` (frames in flight); heap-allocated
  where others hold references. Validation + synchronization validation in Debug; messages counted and summarized.
- 2 frames in flight, each with a transient command pool, fence, acquire semaphore and a 2-entry timestamp query
  pool. "Render finished" semaphores are **per swapchain image**, since presentation may still use one after
  its frame slot is reused.
- The frame fence is waited right before recording (as late as possible); it is reset only after a successful
  acquire, so an out-of-date swapchain can't deadlock the slot.
- Swapchain: `B8G8R8A8_SRGB`, preferred present mode with FIFO fallback, rebuilt (with `oldSwapchain`) after
  `vkDeviceWaitIdle` on resize, out-of-date or suboptimal. Resizes are rare, so the full wait is acceptable.
- Rendering uses dynamic rendering and synchronization2 barriers. GPU frame time comes from timestamps read
  after the slot's fence, so reading never stalls.
- Default present mode: mailbox, frame cap at the display refresh rate (mailbox doesn't throttle).
  `--present-mode mailbox|fifo|immediate` and `--max-fps 0` for measuring.

### A-018 · 2026-12-10 · Renderer error policy
**Decision:** Out-of-date / suboptimal swapchains are recovered by rebuilding; the rebuild stays pending until
*every* dependent resource (swapchain, views, present semaphores) is recreated, and partial results are cleaned up.
A failed swapchain rebuild destroys the old, already-retired swapchain so the retry starts fresh.
Any other failure of fence wait, acquire, submit or present (device lost, out of memory) is treated as fatal:
`Renderer::failed()` becomes true, no further frames are rendered, the game quits and `taw` exits with code 1.
The swapchain must be 8-bit sRGB (`B8G8R8A8_SRGB` or `R8G8B8A8_SRGB`); anything else is rejected at startup.
GPU timings are consumed with `take_gpu_time()` so each measurement is counted once.
**Why:** CodeRabbit review on PR #3: continuing after a failed submit would present an unsignalled semaphore and
deadlock the frame slot; a UNORM fallback would display colors too dark.

### A-019 · 2026-12-10 · GPU memory: VMA through volk, intent-based buffers, self-test mode
**Decision:**
- One `VmaAllocator` in `GpuContext`, created with `VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT` and function
  pointers imported from volk (`vmaImportVulkanFunctionsFromVolk`). The VMA implementation is compiled in one file
  (`kiln/src/render/vma.cpp`); public headers only forward-declare VMA handles.
- `kiln::Buffer` / `kiln::Image`: move-only RAII. Callers choose a memory *intent*
  (`GpuOnly`, `Upload`, `Dynamic`, `Readback`) and VMA picks the memory type; mapped intents are persistently
  mapped. Buffers with `SHADER_DEVICE_ADDRESS` usage expose `device_address()`. Render-target images get dedicated
  memory. Images are 2D with a default view for now (cube maps come with Step 5).
- Debug names (`VK_EXT_debug_utils` + VMA allocation names) when validation is on.
- `GpuContext` logs per-heap usage/budget and reports leaked allocations at shutdown.
- `taw --self-test` runs render self tests on the real GPU and exits 0/1; later sub-steps add checks to it.
**Why:** VMA is the standard allocator; intents keep call sites simple and portable across discrete, integrated
and ReBAR systems. A self-test mode gives agents a quick, scriptable verification on real hardware.
### A-020 · 2026-12-10 · Memory-safety rules and `tools/verify.sh`
**Decision:** AGENTS.md gains a "Memory safety and leaks" section (single-owner RAII, paired create/destroy,
destruction order, what detects which leak) and `tools/verify.sh`, which must pass before every PR: Debug + Release
builds, GPU self test (Debug and Release) and a short Debug game run, checking exit codes, sanitizer reports, the
VMA leak check and Vulkan validation output. AGENTS.md also documents waiting for PR reviews with
`gh event listen` and reading them with `coderabbit pullrequest`.
**Why:** Low-level C++/Vulkan code makes leaks easy to introduce; one scripted check keeps every session honest.

### A-021 · 2026-12-10 · CI: GitHub Actions in an Arch Linux container
**Decision:** `.github/workflows/ci.yml` builds every PR to `main` and every push to `main` in an `archlinux:latest`
container on `ubuntu-latest`, as a matrix: clang Debug, clang Release, GCC Release. Configure forces
`KILN_WARNINGS_AS_ERRORS=ON` and `KILN_SANITIZE=ON`. ccache and FetchContent sources are cached per job. Actions
are pinned to full commit SHAs; the workflow token is read-only; outdated PR runs are cancelled.
**Why:** Ubuntu runner images ship an older clang than our C++23 code needs; Arch matches the development
toolchain (F-001). Pinning by SHA protects against retagged actions.
### A-022 · 2026-12-10 · Development on Linux and Windows interchangeably
**Decision:** Taw is developed on both Arch Linux and Windows, by people and agents. Planned as Track X in
PLAN.md: clang-cl + Ninja + CMake + Vulkan SDK on Windows (one compiler front end on both systems), LF line
endings via `.gitattributes`, verification through CTest with `.sh`/`.ps1` wrappers, Windows presets, and a
Windows CI job.
**Why:** the user will also work on a Windows PC. Using clang on both systems keeps warnings and C++23 support the
same, so a change that compiles cleanly on one system is very likely to compile cleanly on the other. Runtime
checking is *not* equivalent (below).
**Exception (UBSan):** Linux Debug builds run ASan + UBSan; the Windows plan enables only ASan. UBSan with clang-cl
is untested and not part of Windows verification, so undefined-behaviour coverage comes from Linux runs (X.2
records what works on Windows).
**Exception (LSan):** LeakSanitizer doesn't exist on Windows, so a Windows verification run doesn't check for host-memory
leaks (GPU leaks are still checked by VMA and the validation layers). Host-leak coverage comes from Linux runs,
and later from Linux runtime CI (Track C.3, planned). Windows build CI (X.4) and Windows runtime CI (X.5) are
planned too; until they exist, nothing in CI covers Windows.
**Status:** toolchain approved by the user on 2026-12-10.

### A-023 · 2026-12-10 · Static analysis: clang-tidy and CodeQL
**Decision:** clang-tidy with a curated `.clang-tidy` (Clang Static Analyzer, bugprone, concurrency, misc,
modernize, performance, selected cppcoreguidelines and readability checks, and our naming rules), findings as
errors, run by `tools/tidy.sh`, `tools/verify.sh` and a CI job. CodeQL (`security-and-quality`) runs as a second,
independent analyzer in CI on PRs, pushes and weekly, analyzing only our code. Accepted findings use `NOLINT` with a
reason; disabled checks carry a reason in `.clang-tidy`.
**Why:** low-level C++/Vulkan code needs automated checks for leaks, lifetime bugs and misuse beyond compiler
warnings; enforcing the naming rules mechanically keeps agent-written code consistent.
### A-024 · 2026-12-10 · CodeRabbit review pauses: keep them, request reviews manually
**Decision:** when CodeRabbit pauses automatic reviews on a PR (`auto_pause_after_reviewed_commits`), keep the
pause; agents comment `@coderabbitai review` after each later fix round so every commit still gets reviewed.
One commit per review round keeps the count low.
**Why:** chosen by the user over raising the limit, which the `coderabbit config` CLI can't change.

### A-025 · 2026-12-10 · Runtime leak checks in CI on lavapipe
**Decision:** a `runtime (lavapipe, sanitizers)` CI job runs `tools/verify.sh --debug-only --no-tidy 3` on every PR:
Debug build with ASan + LSan + UBSan, Mesa's lavapipe (`VK_DRIVER_FILES`) and SDL's offscreen video driver, with
validation and sync validation on. Logs are uploaded as `runtime-logs` when a check fails. This makes the
"Linux runtime CI (Track C.3, planned)" in A-022 real.
**Why:** catches host and GPU leaks, undestroyed Vulkan objects and validation errors on every PR, without a GPU.
lavapipe isn't the real driver, so GPU-specific bugs and performance still need local runs on hardware.

### A-026 · 2026-12-10 · CodeQL split into read-only build and analyze jobs; full analysis
**Decision:** `codeql.yml` has two jobs. `codeql-build` (`contents: read` only) runs the PR's build and creates the
CodeQL database with the CodeQL CLI from a pinned, SHA-256-verified bundle (cached), then uploads it as an artifact.
`codeql-analyze` (`security-events: write`) runs no repository code: it analyzes the database with
`.github/codeql/cpp-queries.qls` (security-and-quality minus four noise rules, each with a reason), drops results
located in third-party headers under `build/`, and uploads the SARIF. The check name stays `CodeQL (c-cpp)`.
**Why:** PR build code never holds a token that can write code-scanning results (CodeRabbit, PR #11), a C.4
prerequisite. Using the CLI directly also means every run analyzes all of our code (F-016), as built
by the Debug preset without sanitizers or profiling. Code behind other configurations is preprocessed out and not
analyzed: the sanitizer-only `dlclose` stub in `kiln/src/core/sanitizer_support.cpp` (F-005), `KILN_PROFILE`
branches (`profile.hpp`, `log.cpp`) and `NDEBUG` (Release-only) branches such as in `gpu_context.hpp`. Accepted:
these are small and mostly debug or tooling paths; a second database per configuration would cover them if that
ever changes. GitHub annotates PRs only for alerts on changed lines; the full list is under code scanning alerts.

### A-027 · 2026-12-10 · Required checks on `main`
**Decision:** a repository ruleset on the default branch (set up by the user) requires every CI and CodeQL check:
the three builds, `clang-tidy`, `runtime (lavapipe, sanitizers)`, `CodeQL build (c-cpp)`, `CodeQL (c-cpp)` and
`CodeQL` (code scanning's verdict on new alerts). It also blocks force pushes and deleting `main`. CodeRabbit is
not required: its reviews pause after many commits (A-024), and its comments are handled by the review rules.
Branches don't have to be up to date with `main` before merging (not strict), to avoid rebase churn; agents rebase
when a PR conflicts.
**Why:** completes Track C: no change reaches `main` without passing builds, static analysis and runtime leak
checks. Required checks are matched by job name, so renaming a job needs a ruleset update (AGENTS.md).

---

### A-028 · 2026-12-10 · Upload path: UploadBatch and OneShotCommands
- `OneShotCommands` (RAII: transient command pool, one command buffer, fence) records, submits to the graphics
  queue and waits: the shared primitive for load-time GPU work (uploads, readbacks in tests, later one-time setup).
- `UploadBatch` copies source data into a host-side `std::vector` as uploads are added (callers can free their data
  at once), with offsets aligned to 16 bytes (valid `bufferOffset` for every uncompressed format up to 16-byte
  texels). `submit()` creates one staging buffer sized to that vector, writes it with a single copy, records all
  copies, then one barrier (COPY → ALL_COMMANDS, memory read/write) and the images' final layout transitions.
  The fence only makes writes available to the host, so the barrier is what makes the data visible to later
  submissions on the queue.
- Images: mip 0 only, color formats with a known texel size (small table in `UploadBatch::texel_size`; no new
  dependency for a format table). Uploads are load-time only: they allocate and block, so they stay out of the frame
  loop (Step 4 decision). Measured (RADV, 780M, 264 KiB, 2 buffer copies + 1 image): ~1.2 ms Release, ~2.4 ms Debug
  with validation, including staging creation and the wait.
- **Fail-stop when completion is unknown** (CodeRabbit, PR #19): if the fence wait fails, `submit_and_wait()` falls
  back to `vkQueueWaitIdle`; if that fails too without device loss, it aborts. A submit that returns
  `VK_ERROR_DEVICE_LOST` takes the same path: unlike out-of-memory results, it doesn't guarantee the work had no effect. Returning would let the pool and the
  caller's staging/readback buffers be freed while the GPU may still read them, and there is no safe way to continue.
- `Image` now records its usage flags, so `add_image()` rejects images without TRANSFER_DST and final layouts the
  usage doesn't allow (e.g. the default SHADER_READ_ONLY_OPTIMAL without SAMPLED) before any GPU work.

### A-029 · 2026-12-10 · Shaders, pipelines and the pipeline cache
- `ShaderModule::load(gpu, "tonemap.frag")` reads `<base path>/shaders/<name>.spv` (`kiln::base_path()`, SDL's
  `SDL_GetBasePath`), where `kiln_add_shaders` already writes them. Paths from SDL are UTF-8 and converted through
  `std::u8string` so they also work on Windows. New `kiln/core/file.hpp`: `read_file`, `write_file_atomic`
  (a uniquely named, exclusively created temp file + rename, so concurrent writers, e.g. Debug and Release runs
  saving the shared pipeline cache, each publish a complete file; CodeRabbit, PR #20).
- `GraphicsPipeline::create(gpu, cache, GraphicsPipelineDesc{...})` instead of a fluent builder: a designated-
  initializer struct with defaults (back-face culling, reverse-Z `GREATER` depth when a depth format is given, no
  blending, one interleaved vertex binding or none) reads the same at the call site and needs no builder state.
  Viewport and scissor are dynamic; one push-constant range for the vertex and fragment stages. Descriptor set
  layouts (push descriptors) come with Step 4.4.
- `PipelineCache` lives in the renderer, loaded from `kiln::pref_path("Taw")/pipeline_cache.bin` at startup and
  saved atomically at shutdown. The file's header (vendor, device, pipeline cache UUID) is checked before it reaches
  the driver: drivers must validate it too, but some have crashed on corrupt caches. Without a preference
  directory the game runs with an unsaved cache.
- Creation logs the time and cache hit/miss via `VkPipelineCreationFeedback` (core in 1.3).
- If a swapchain recreation changes the format and the pipelines can't be rebuilt, the renderer fails (A-018 policy:
  the game exits 1) instead of retrying the recreation every frame without presenting.
- The renderer's `clear()` now draws the placeholder tonemap pipeline (fullscreen triangle, pushed color, slight
  vertical gradient) instead of a clear, so the pipeline path runs every frame; Step 4.4 replaces it with AgX.

### A-030 · 2026-12-10 · Listen for check suites too, not only reviews
**Decision:** The PR listener in AGENTS.md also subscribes to
`com.github.pull_request.check_suite.status.changed.v1`. After each event the agent restarts the listener, waits
until it has attached (events before that are lost), then reads `gh pr checks` and the reviews, until every check
has finished; a reconnect (the status line printed again) also triggers a fresh read. `gh event` needs GitHub CLI 2.106+; with an older `gh`, the fallback now polls `gh pr checks` as well
as `gh pr view --json reviews,state` every few minutes.
**Why:** On PR #19 and #20 the listener (reviews + merge/close only) never reported the final state: when CodeRabbit
finds nothing new it submits no review, it only completes its check and edits its summary comment, and CI
completion wasn't subscribed at all. The agent then waited silently until the user merged.

### A-031 · 2026-12-10 · HDR scene pass, AgX tonemap pass, per-pass GPU timings
- **Frame API:** `begin_frame()` → `begin_scene(frame, hdr_clear)` → scene draws → `end_scene()` → `end_frame()`.
  The scene pass renders into renderer-owned `RGBA16F` color (linear Rec.709) and `D32_SFLOAT` depth (cleared to
  0, reverse-Z; not stored). `end_frame()` transitions HDR to SHADER_READ_ONLY and the swapchain image to
  COLOR_ATTACHMENT in one barrier, draws the tonemap fullscreen triangle, then presents. Asserts catch a missing
  or doubled scene pass.
- **One HDR and one depth target for all frames in flight.** The barriers at the start of each frame wait for the
  previous frame's tonemap reads and scene writes on the queue, so frames don't overlap on the GPU in these
  targets. At 0.3 ms of GPU per frame that costs nothing measurable; per-slot targets later only if profiling
  shows a stall. Targets are recreated with the swapchain (after the existing `vkDeviceWaitIdle`); the old pair is
  released right after the wait, before the swapchain itself is rebuilt, so neither the swapchain nor the new pair
  competes with it for memory (CodeRabbit, PR #22).
- **Push descriptors** (`VK_KHR_push_descriptor`, now a device requirement): the tonemap pass pushes one
  SAMPLED_IMAGE descriptor per frame; the shader uses `texelFetch` (`GL_EXT_samplerless_texture_functions`), so
  there's no sampler object: source and destination have the same size. New `DescriptorSetLayout::create_push`
  and `GraphicsPipelineDesc::set_layouts`.
- **AgX** (base look) in `tonemap.frag`: Troy Sobotka's design with the polynomial fit and matrices of Benjamin
  Wrensch's minimal implementation (iolite-engine.com blog), followed by `pow(2.2)` because the sRGB swapchain
  re-encodes. A push-constant exposure multiplies the input. The self test runs the real pipeline offscreen
  on 0 / 0.18 / 1 / 16 and matches a CPU copy of the same math (0, 128, 202, 254), at exposure 1 and 0.5 (which
  must change the output), so shader and push-constant regressions show up in CI (lavapipe). ACES stays a possible comparison option; not implemented.
- **Timings:** three timestamps per frame (start, after scene, after tonemap) → `GpuFrameTimes{total, passes}`;
  `FrameStats` logs `gpu avg X ms (scene a, tonemap b ms)`, formatting into a fixed buffer (no allocation).

### A-051 · 2026-12-12 · Kinematic bodies in kiln::physics (Step 10.2a)
**Decision:** `World` gains `add_kinematic_body(shapes, material, position, rotation)`,
`move_kinematic(body, position, rotation, dt)` and `point_velocity(body, point)`. Kinematic bodies take the
same `StaticShape` list as static ones, in body space; a single shape placed off the body origin is wrapped
in Jolt's `RotatedTranslatedShape` (a `StaticCompoundShape` needs two or more), so the body's position is
always the caller's pivot. They live on the moving layer with `EMotionType::Kinematic`.
`move_kinematic()` is Jolt's `MoveKinematic()`: the body gets the velocity that reaches the pose at the end
of the step, so contacts see a real surface velocity and friction carries what rests on it. A body not
moved keeps that velocity, so a mover must be moved (to its own pose, when dwelling) every tick. A teleport
(restart) uses `reset()`, which now applies to kinematic bodies too.
**Why:** movers, lifts and spinners (Step 10.2) need bodies the game drives along a deterministic path
while the marble interacts with them physically. Setting positions directly would give contacts zero
velocity (the marble would not be carried, and would be hit by penetration recovery instead).
`point_velocity()` is what the marble's rolling resistance and brakes need in 10.2b to act relative to a
moving surface.

### A-052 · 2026-12-12 · Follow camera frames by velocity; the heading stays fixed
**Decision:** `kiln::FollowCamera` gains two velocity-driven framings, both off by default and smoothed by
critically damped springs solved exactly per tick (tick-rate independent, like the focus): a look-ahead
along the target's horizontal velocity (`lead_time`, capped at `max_lead`), and a backing-up framing that
blends pitch and offset to `back_pitch`/`back_offset` as the target moves towards the camera, full at
`back_speed`. `update()` takes the target's velocity. Taw uses 0.5 s / 2 m look-ahead and, from 1.5 m/s
towards the camera, a 49° pitch (from 27°) at a slightly longer distance.
**Why:** the user found the fixed-heading camera blind when rolling back towards it (playground playtest).
Turning the camera would change what the arrows mean mid-roll (G-014), so the heading stays and only the
framing changes. Of the options weighed (keep it and design around it; velocity framing; 90° heading
snaps; a free orbit), the user chose velocity framing. Heading snaps and orbiting stay open (GAME_DESIGN
§12, question 3).

### A-053 · 2026-12-12 · Kiln conductors: anisotropic GGX, F82-tint Fresnel, a third BRDF LUT channel
**Decision:** metals with a measured color and a brushed or turned finish get their own model in Kiln, next to
the metallic/roughness `Material` (which stays as it is, so nothing that uses it changes):
- `brdf.glsl`: `Conductor {f0, f82_tint, roughness, anisotropy}`, anisotropic GGX D and the matching
  height-correlated anisotropic Smith visibility (Burley 2012, Heitz 2014; alphas α(1 ± anisotropy), Kulla and
  Conty 2017), and F82-tint Fresnel (Hoffman 2019): Schlick minus a μ(1 − μ)⁶ term fitted so the reflectance
  at μ̄ = 1/7 (82°) is tint × Schlick's. It follows the exact conductor Fresnel within 0.019 (steel) and 0.022
  (brass) over every angle, against up to 0.06 for Schlick near grazing, at the cost of a few multiplies.
- `brdf_lut.comp`: the LUT's free blue channel now integrates μ(1 − μ)⁶ (μ = v·h) with the same weights, so the
  split sum stays exact for F82: f0 A + B − a C. The multiple-scattering compensation uses F82's
  hemispherical average f0 + (1 − f0)/21 − a/126 (exact integrals). A white conductor (f0 1, tint 1) is
  unchanged, so the white furnace still reflects everything.
- `lighting.glsl`: `shade_conductor(m, position, n, t)` shares the sun's shadowing (`sun_light()`, factored out
  of `shade_surface()`) and adds `image_based_light_conductor()`: the prefiltered cube is isotropic, so
  anisotropic reflections read it along a bent reflection vector (McAuley 2019, as in Filament).
- `lit_conductor.frag`: a uniform conductor for the self tests (games write their own shader on the functions).
- The self tests check on the CPU that anisotropic D is normalized (∫D cos θh dω = 0.9995 over the slopes
  sampled, the rest in the tail), that a white anisotropic conductor's albedo stays ≤ 1, F82's three anchor
  properties and the white furnace; and on the GPU, through a custom material, every case against the CPU
  reference (≤ 1e-3), tint 1 against `lit.frag`'s metal, and that anisotropy > 0 stretches the highlight along
  the tangent.

**Also:** `procgen::cylinder()` (a lathe with quarter-circle rims and radial normals; a `rounded_prism()` of a
polygon would be faceted, which turned steel would show) and `StaticShape::Kind::Cylinder` (Jolt's
`CylinderShape`; a rim rounder than the radius or half height is rejected rather than silently lowered, like
F-027). The physics self test probes cap, rims and side: collision and rendered surface agree within 0.01 mm.

### A-054 · 2026-12-12 · Local reflection proxies: the frame's glass spheres and a ground plane
**Decision:** sharp reflections (conductors, for now) don't read only the environment cube, which holds the sky
and not the scene (G-030). `lighting.glsl`'s `local_reflection()` traces the reflection ray against analytic
proxies, nearest first:
- the frame's sun occluders, glass spheres already in the frame data (no new data): a smooth dielectric ball
  with exact Fresnel, the sun's glint (GGX at the minimum roughness, shadow-mapped), the environment or ground
  mirrored in it, and what lies behind it (straight through; the ball's lens inversion isn't traced) tinted over
  the refracted chord like its shadow;
- a horizontal `GroundProxy` given by the material (height, Lambertian albedo, reach): lit by the sun through
  the shadow map and the sun occluders (so shadows and the marble's caustic appear in the reflection) and the
  ambient irradiance; faded back to the environment between half the reach and the reach, since the real floor
  may end.
The spheres' sharp image fades out between roughness 0.25 and 0.6, where a blurred ball would barely show.
`shade_conductor()` takes the ground (`kNoGround` for none). Taw's `metal.frag` puts the floor through the
object's origin (a peg's base), maple at wood.frag's average over its rings (0.9 × the early wood albedo), reach
3 m (`kFloorReach`). Cost: a ray against at most 4 spheres and one plane per conductor pixel, only on metal.
Alternatives not taken: screen-space reflections (the floor under a peg is mostly visible, but the marble and
anything off screen wouldn't be; much more machinery) and drawing metal in the transparent pass to sample the
scene copy (then the marble's refraction, taken before that pass, wouldn't show the pegs). The self test renders a
face turned down to the ground, with and without a glass sphere on its reflection ray, and matches the CPU
reference exactly.

### A-055 · 2026-12-12 · Local reflections: the ground's reach counts from a reflected sphere
**Decision:** amends A-054. In `glass_sphere_radiance()` the ground seen in or through a sphere fades by the distance
from the sphere, not from the reflecting surface: a marble rests on the floor, so what lies behind it is near even when
the reflecting peg uses a short reach (G-033). The CPU reference matches.

### A-056 · 2026-12-12 · Local reflections: reach from the sphere's exit; neutral spheres skipped
**Decision:** refines A-055 (after review). The ground seen through a reflected sphere fades from the ray's exit point,
not counting the chord inside the ball (the mirrored ray starts from its entry point), so the floor behind a resting
marble stays within a short reach. Optically neutral sun occluders (index 1, untinted) are skipped by
`local_reflection()`: they are invisible, so they never change what a reflection shows. The CPU reference matches.

### A-058 · 2026-12-13 · Windows builds with clang-cl: compiler and front end keyed separately (Track X.2)
**Decision:** Windows presets `windows-debug/release/profile` use **clang-cl** (LLVM 23.1.7, the same major
version as Linux) with the MSVC STL/Windows SDK from Visual Studio Build Tools, Ninja, and the Vulkan SDK
1.4.363.0 (for `glslc` and the validation layers). `cmake/KilnOptions.cmake` now keys toolchain choices off
the compiler (`CMAKE_CXX_COMPILER_ID`: Clang vs MSVC) and the front end
(`CMAKE_CXX_COMPILER_FRONTEND_VARIANT`: GNU vs MSVC) separately, because clang-cl is a Clang compiler with an
MSVC front end and CMake sets `MSVC` for both. clang-cl gets `/W4 /permissive- /utf-8 /WX` plus our explicit
Clang warning list (without `-Wall`, whose MSVC-front-end expansion is far larger than GNU `-Wall`; `/W4` is
that front end's `-Wall`), with `-Wno-c++98-compat{,-pedantic}` silenced (`-Wpedantic` maps onto those groups
under clang-cl; `/permissive-` is the pedantic mode) and the `-Wno-missing-...` suppressions placed after
`/W4`, which otherwise re-enables them. LTO is on as on Linux; `KILN_PROFILE` adds `/Zi` (no `/DEBUG` at link, F-038);
`KILN_NATIVE_ARCH` passes `-march=native` (accepted by clang-cl).
**Sanitizers:** Windows Debug runs **AddressSanitizer only**. UBSan with clang-cl is untested, so
undefined-behaviour coverage comes from the Linux Debug build; LeakSanitizer does not exist on Windows, so
host leaks are caught on Linux (locally and in CI) while GPU leaks are still caught on Windows by the VMA
check and validation layers in the ctest runs. Three clang-cl/CMake quirks shaped the implementation:
CMake's Debug flags select the debug CRT (`/MDd`), which ASan refuses, so ASan builds set
`CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL` build-wide; ASan's `annotate_string` mismatch
(`/failifmismatch`) cannot link instrumented and non-instrumented objects, so dependencies are instrumented
too in that build; and CMake links clang-cl executables through `lld-link` directly, bypassing the driver,
so `-fsanitize=address` as a link option is dropped and `CMAKE_LINKER_TYPE=LLD` must not be set on this front
end. The ASan runtime libraries (dynamic + thunk archives from the compiler's resource directory) are linked
explicitly, incremental linking is disabled, and the ASan DLL is copied next to `taw.exe` by
`game/CMakeLists.txt`.
**Verified (2026-12-13, this machine):** `tools/verify.ps1` passes in full (Debug + Release build
warning-free, clang-tidy clean, both ctest suites pass: self tests, game run, playground run; Debug
validation clean, Release zero steady-state heap allocations), and `windows-profile` builds and passes its
ctest suite. Two Windows-only engine bugs were fixed along the way (F-034, F-035), plus one printf
attribute guard (`__GNUC__` → also `__clang__`), two exception-escape tidy fixes (F-037) and the
loader-layer issue in F-036.

### A-059 · 2026-12-13 · Conventions for working on both systems (Track X.3)
**Decision:** AGENTS.md gains a "Cross-platform" section: no platform APIs outside `kiln/src/platform/`
(SDL covers windowing, input, user paths and timing), `std::filesystem` with joined paths everywhere,
no platform `#if` or POSIX/Win32 headers elsewhere without a HANDBOOK entry, everything through CMake
presets and CTest, project scripts in `.sh`/`.ps1` pairs with the same behaviour (flag spelling may
follow each shell's idiom, documented in the script header) or as CMake scripts, `cmake -E` over shell
utilities in CMake, no hard-coded path separators, no file names differing only in case, LF line endings,
and the same major LLVM version on both systems with versions recorded in PLAN.md's Toolchain section.
The Verification section (and the memory-safety rules and Don'ts that referenced only `tools/verify.sh`)
now give both shells' commands.
**Audit (2026-12-13):** the code already complies. The only platform `#if`s outside `platform/` are the
two documented exceptions — `sanitizer_support.cpp` (`__linux__`, F-005) and `new_delete.cpp`
(`_WIN32` `_aligned_malloc`, A-032) — so both are named in AGENTS.md as the known exceptions a new `#if`
must be justified against. No POSIX/Win32 headers anywhere else, paths already go through
`std::filesystem` (`platform.cpp` joins SDL's UTF-8 paths), no case-only filename collisions in the
tree, and the `verify`/`tidy` script pairs are behaviour-matched (X.1).
**Verification rule until X.5:** a change is done when it passes on the OS used and CI is green. Windows
CI coverage is phased — none at all until X.4, then build-only until X.5 lands runtime checks — so until
X.5 rendering/platform/startup changes must be run on the other OS's real machine too (and until X.4,
anything that could affect the Windows build must at least be built there), and the PR/commit must say
which systems were actually run. CI's lavapipe job covers the Linux runtime, leak and validation checks
on a software driver, but not hardware-specific rendering behaviour, so a rendering change still needs
a real Linux GPU run; Windows runtime remains the manual `verify.ps1` run.

### A-060 · 2026-12-13 · Docs-only PRs skip build and CodeQL jobs in CI
**Decision:** a PR that changes only documentation (`*.md` anywhere, or `docs/`) does not run the
`build`, `clang-tidy` or `runtime` jobs in `ci.yml`, nor the CodeQL jobs in `codeql.yml` (and the X.4
Windows jobs join the same gate when they land). Each workflow gains a small `changes` job — no checkout,
no repository code executed, just a `gh api` compare of base...head — whose `code` output gates the rest
with `if: needs.changes.outputs.code == 'true'`. Pushes to `main` and the weekly CodeQL schedule always
run everything; so does any PR touching a workflow file, a level `.toml` or anything else non-docs.
**Why not a workflow-level `paths` filter:** a workflow that never triggers leaves its required checks
unreported and the PR unmergeable; jobs skipped by `if` inside a triggered workflow are reported as
skipped, which branch protection treats as passing. That is the whole design.
**Failure modes default safe:** a failed compare API call, or a compare truncated at the API's 300-file
limit, classifies as "code" and runs everything; renamed files classify by *both* paths (a code file
renamed into `docs/` is still a code change, a docs-to-docs rename still skips), always against complete
filename strings in jq rather than decoded lines (a crafted newline inside a filename must not make
every line look like documentation); and if the `changes`
job itself fails or times out, the gated jobs' status-aware condition
(`!cancelled() && (result != 'success' || code)`) makes them run rather than skip — a gate failure can
only waste minutes, never skip verification silently. The classification logic was tested locally against
docs-only, mixed, workflow-only, level-file and empty file lists (2026-12-13). To *watch* it skip, look
at the first docs-only PR after this lands: `changes` green with `code=false`, every other job skipped,
mergeable. CodeRabbit is a separate service with its own review triggers (`.coderabbit.yaml`); this gate
covers only our workflows.
**The `CodeQL` verdict check is not required** (ruleset change by the repo owner, flagged in the PR):
that check is produced by the SARIF upload in `codeql-analyze`, which docs PRs skip, so it would stay
"waiting to be reported" and block the merge forever. The two CodeQL jobs remain required, so a code PR
still merges only when analysis ran and uploaded; new-alert verdicts no longer block merges (alerts
still appear in the Security tab and as PR annotations).

### A-061 · 2026-12-13 · Windows CI build jobs: pinned tools, sccache, PCH off (Track X.4)
**Decision:** `ci.yml` gains a `build-windows` matrix job (`build (windows debug)`, `build (windows
release)`) on `windows-latest` (Server 2025 + VS2026, supplying the MSVC STL and Windows SDK clang-cl
drives), gated by the same docs-only `changes` job (A-060). The image's LLVM is 20.x, so the job installs
pinned, SHA256-verified tools matching the dev machines: LLVM 23.1.7 (official `tar.zst` toolchain,
extracted with 7-Zip, F-039), CMake 4.4.4, Ninja 1.13.2, sccache 0.21.0 and Vulkan SDK 1.4.363.0 (for
`glslc` and the validation layers). Configure forces `KILN_WARNINGS_AS_ERRORS=ON` and `KILN_SANITIZE=ON`
like the Linux jobs; dependency sources are cached per preset. Build-only: no `gpu` tests on the runners
(X.5 investigates runtime checks); the Linux runtime job covers leaks and validation meanwhile.
**Compiler cache:** sccache with `-DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON`, passed as
`-DCMAKE_CXX_COMPILER_LAUNCHER=sccache` (KilnOptions only overrides the launcher when ccache is found,
and the runner image has none). ccache cannot cache our clang-cl builds at all and sccache cannot cache
MSVC-style PCH compiles, so PCH stays off in these jobs (F-039, mirroring the GCC job's precedent).
The preset build paths are identical on every run, which sccache's hashing needs for cross-runner hits.
**Verified (2026-12-13):** first green runs (cold caches, run 49054037658): windows debug 5m25s, windows
release 5m39s, both warning-free with sanitizers on Debug. The two job names are listed as required in
AGENTS.md; adding them to `main`'s ruleset is the maintainer's step (flagged in the PR), since GitHub
matches required checks by job name.

### A-062 · 2026-12-13 · Screen-space reflections: a reflective pass, a depth copy, confidence blending
**Decision:** polished metal mirrors the scene around it (Step 10.2f, G-034) through a third material pass,
`MaterialPass::Reflective`: depth test and write like opaque, drawn after the scene capture and before
transparent, with the scene inputs bound. `Renderer` tracks the pass from the captures (opaque → reflective →
transparent); the second capture, which puts the pegs into the copy the marble refracts, is recorded only when a
reflective draw was actually recorded, so frames without metal pay for one copy as before.
**Depth copy:** the capture now copies the depth target as well as the color, and resumes with the depth
attachment writable. Reflective draws write depth while sampling `scene_depth`; sampling the attachment itself
would be a feedback loop, so the sampled depth is the copy (one more full-screen copy per capture, D32). The
transparent pass reads the same copies, so its depth is the copy's, refreshed by the second capture.
**March:** `kiln/shaders/screen_reflection.glsl` marches the reflection ray in view space against the copied
depth: steps growing with distance (32, to 12 m), bisection refinement at a crossing, and a thickness test so a
ray that jumps behind a thin object reports no hit instead of a false one. Confidence fades near the screen
edges, for rays heading back towards the camera, with distance, and with roughness (fully off above 0.35: the
copy has no blur chain). Where confidence is below 1, `lighting.glsl`'s existing path fills in — the analytic
glass-sphere proxy first (a nearer sphere beats the screen hit, since the marble isn't in the copy), then the
environment. The flat-colour ground proxy is gone for metal; it stays in `lighting.glsl` for the conductor self
tests and any future material that wants it. Reflective draws aren't in the copy they sample, so metal doesn't
reflect metal; peg-to-peg reflections would need another pass and aren't worth one yet.
**Cost:** the march runs only on reflective pixels; the captures add a depth copy each. The target is under
0.3 ms at 1080p on the 780M for a screen full of pegs, to be measured with GPU timestamps on the user's machine
(the "transparent" GPU pass now covers both captures and the reflective draws).
**Alternatives:** keeping the ground proxy with a longer reach (rejected in G-034: it reads as a tint, not a
reflection); planar reflections per peg (a render per reflector); ray tracing (no RT pipeline in Kiln, and the
scene is small enough that screen space covers the floor a peg actually mirrors).

### A-063 · 2026-12-13 · Windows runtime checks in CI run on lavapipe through a Win32 surface (Track X.5)
**Decision:** `ci.yml` gains a `runtime (windows, lavapipe)` job (single non-matrix job, docs-gated like
the Linux runtime job, F-040's pattern): pinned tools as in X.4, then pinned Mesa lavapipe 26.3.2
(mmozeiko/build-mesa, SHA256-verified) driven through SDL's windows driver, running
`tools\verify.ps1 -DebugOnly -NoTidy 3` — exit codes, ASan, the VMA leak check and validation messages
(no LeakSanitizer on Windows). Dependency sources share the windows-debug build job's cache; there is no
compiler cache because `verify.ps1` forces its own configure flags without a launcher.
**Why Win32 surface:** Windows lavapipe has no `VK_EXT_headless_surface` in either downloadable build,
so SDL's offscreen driver cannot be used (probed drivers in F-041); lavapipe's Win32 surface works and
hidden-window creation works in the runner session (verified by the first green run).
**Elevated-loader registry registration:** GitHub's Windows runners execute steps elevated, and the
loader ignores `VK_DRIVER_FILES` for elevated processes, so the job also registers the ICD under
`HKLM\SOFTWARE\Khronos\Vulkan\Drivers` (F-041). Required-checks list in AGENTS.md includes the new job;
adding it (and X.4's two) to `main`'s ruleset is the maintainer's step, flagged in the PRs.
**Verified (2026-12-13):** local worktree rehearsal of the exact job commands (Debug build + lavapipe
ctest: self-test, game and playground runs clean), then green on the runner after the registry fix.
### A-065 · 2026-12-13 · Dynamic reflection probe planned for metal (PLAN 10.2g)
**Decision:** plan a single dynamic cubemap reflection probe for conductors, rendered from an anchor offset
from the marble (1.6 m toward the camera, 0.8 m up, spring-smoothed -- never at the marble centre, which is
inside the marble mesh and would cull it from its own probe), with fixed level-bounds box projection
(centre + per-axis half extents in frame data), ping-ponged so reflective draws in the probe sample the
previous capture, with box-mip roughness LOD matching the specular cube's mapping. Capture draws reflective
and transparent passes through a no-scene-input path (dummy 1x1 scene copies bound, capture-mode flag in
frame data; SSR early-outs, glass traces the environment), since `record_mesh_draws()` otherwise rejects
those passes without scene copies. It replaces the environment/ground-proxy/contents-average fallback in
`image_based_light_conductor()`; SSR (A-062) stays as the nearer-hit layer, and the analytic glass-sphere
proxy's shading (A-054) is dropped for conductors while the probe is enabled -- it would win at contact
distance and show flat tint/contents colour instead of the swirl the probe now contains -- but its
intersection test is kept for distance arbitration: the marble is absent from the SSR copy, so without it an
SSR floor hit behind the marble would outrank the probe image. A-063 on main names the Track X.5
runtime-CI decision (merged via #67/#69 before this entry), so PR #66's reflection entries (its A-063/A-064,
G-037/G-038) renumber to the next free identifiers (A-066/A-067; its F-041 to F-042) when its branch updates;
G-039/A-065 here are unaffected. (Entry revised 2026-12-13 in plan review, before merge: anchor offset,
no-scene path, analytic-sphere shading drop with distance test kept, box fields, marble-move staleness
(displacement + capture travel beyond 0.10 m, plus a per-hit rim guard on the disc shrunk by travel; probe state is flags, not a mode
enum) falling back to the contents proxy.)
**Why:** G-039 — off-screen reflection rays have no image to sample, so SSR plus proxies cannot meet 10.2f's
done-when at low camera angles. Planar reflection was rejected (multiple floor heights; no blocks/pegs/marble),
static per-level probe rejected (movers, spinner and marble frozen or absent), per-peg probes rejected (cost).
**Cost:** budget under 0.5 ms/frame amortised at 256² faces on the 780M, separate from 10.2f's 0.3 ms SSR
target; 128² fallback. Known approximations: box mips are not GGX prefiltering (fine at steel's 0.06
roughness, revisit for brushed brass), peg-in-peg reflections one capture old, marble in the probe without a
scene copy to refract. Full plan, slices and open questions in PLAN 10.2g; implementation starts only after
the user reviews it (AGENTS.md plan-first rule).

### A-068 · 2026-12-13 · CodeRabbit profile relaxed: assertive to chill (supersedes A-014's profile choice)
**Decision:** `.coderabbit.yaml` profile changed from `assertive` (thorough) to `chill` (balanced), made only
through the `coderabbit config` CLI (inspect, generate `--profile chill`, dry-run apply, apply, validate;
CLI 0.9.9). AGENTS.md's review-workflow note updated to match. CodeRabbit still reviews every PR to `main`;
the paused-review handling in AGENTS.md is unchanged.
**Why:** user decision 2026-12-13. The assertive profile produced repeated rounds of Minor findings on plan
documents (the 10.2g rim/staleness rounds took three review cycles to close two specification gaps),
slowing PRs down; chill keeps the second reviewer with fewer and faster rounds. Revisit if real defects
start slipping through reviews.

### A-066 · 2026-12-13 · Reflection fallback and occluder receiver: horizon extension, orientation fade, march jitter
**Decision:** three fixes for the G-037 playtest, all in the fallback paths around the screen-space march,
not the march's hits. (1) Where a downward reflection ray has no ground proxy and the march misses or leaves
the screen, `ground_or_environment()` now extends the horizon downwards (`environment_below_horizon()` in
`lighting.glsl`): the environment blends towards its horizon value as the ray dips, instead of the cube's
near-black lower hemisphere. That is the near-peg darkness and the dark marble oval (the sphere proxy's
behind-ray takes the same path). It is not the flat floor tint G-034 rejected: that was the primary
reflection, flat and warm everywhere; this is only the miss fallback under any screen-space hit, it keeps the
sky's colour and gradient, and mid pegs still mirror the real planks. Materials passing a ground proxy are
unchanged. (2) `sun_occlusion()` takes the receiver normal and fades out as the receiver turns vertical
(`smoothstep(0, 0.6, n.y)`): the caustic/shadow rings land on a sun-facing plane, exact for floors, a solid
blob on a peg's side. Vertical surfaces lose the marble's dimming entirely rather than getting a wrong one;
the marble is not a shadow-map caster (`casts_shadow = false`), so nothing else paints it. The sun-occluder
self test's receiver rotated with it: its face is now a floor under an overhead sun (the geometry the model is
exact for, all tint/core/ring/pattern assertions unchanged), plus a vertical-receiver case asserting full sun. (3) The march's
steps are scaled per pixel by interleaved gradient noise (0.9–1.1, growth raised to 0.17 so the smallest
scale still reaches 12 m) and the thickness test fades confidence instead of hard-rejecting, so the
hit/fallback boundary dithers and softens instead of staircasing. The scene copy has no mip chain, so no
LOD sampling; building one is a bigger change than the boundary now needs.
**Cost:** one extra environment sample on downward fallback rays, the jitter hash per reflective pixel; no
new passes or copies. GPU cost against the 0.3 ms target is still to be measured on the user's machine.

### A-067 · 2026-12-13 · Reflection fallback corrected: floor, not sky (supersedes A-066 part 1)
**Decision:** A-066's horizon extension is removed (G-038: pale matte pegs). Downward reflection rays now
read as floor, in two layers under any march hit. (1) A march leaving the screen through the bottom edge on
a downward ray samples the copy clamped to that edge (where the bottom row has scene, not sky), at 0.9
confidence, and hits near the bottom edge no longer fade out: the near peg mirrors the real planks just
below the frame, smeared vertically but with their colour and variation. (2) `metal.frag` passes the maple
ground proxy again (plane through the piece's origin, reach 3 m in `params.w`), so other downward misses
land on warm lit wood fading to the environment; this is the G-034 flat tint only as the miss fallback,
never the primary reflection where the march hits. Upward rays keep the sky, so tops stay blue and sides
warm -- the contrast that reads as polished steel. The marble proxy also gains contents: `SunOccluder`
carries the swirl palette's average colour (`marble_contents()`, in `occluder_lens.yzw`), and
`glass_sphere_radiance()` mixes it at fixed 0.6 coverage into what shows through the ball, lit like a
diffuse surface. The shadow/caustic keep the glass transmittance, so the caustic colour is unchanged; the
proxy still has no orientation, so no ribbons, just a recognisably coloured marble. A-066's occluder
receiver fade and march jitter/thickness fade stand.
**Cost:** a clamped sample on bottom-exit rays, the ground proxy's sun/ambient on downward misses; no new
passes. Risks: bottom-row smear where the frame's bottom isn't floor (gated on scene depth there), flat
warm tint where the march misses far from the piece (bounded by the 3 m reach fade).

### A-069 · 2026-12-13 · Fullscreen: SDL borderless toggle (F11 / Alt+Enter) and --fullscreen start
**Decision:** `kiln::Window::set_fullscreen()` wraps `SDL_SetWindowFullscreen` (borderless desktop
fullscreen: native display size, no mode switch, no exclusive mode), with the settled state queried live
via `SDL_GetWindowFlags`. A request stays pending in `Window` until SDL's enter/leave-fullscreen event
confirms it (a late event for a superseded request does not clear a newer pending reversal);
`fullscreen_wanted()` toggles from the pending target meanwhile, so a second quick press during
the async configure reverses correctly and a window-manager exit is taken as the settled state. `F11`
toggles through the action map; `Alt+Enter` is latched by the event pump at the Return-down event (the
action map binds single keys, and Alt may be released again before the tick reads it).
`--fullscreen` sets `WindowDesc::fullscreen` at creation; a refusal there logs a warning and continues
windowed rather than failing startup. The size change arrives as the usual pixel-size event, so the
swapchain/target recreation path is the one resize already exercises — no new renderer code.
**Why borderless:** one SDL call behaves the same on Wayland, X11 and Windows (clang-cl included), keeps
the desktop resolution and refresh, and avoids exclusive-mode switching delays and restore bugs.
**Verified:** Linux (Wayland, Radeon 780M): `--fullscreen --run-for 4` recreates the swapchain at the
display size (1920×1200), validation clean, no leaked allocations; offscreen SDL run also clean.
`tools/verify.sh` passes. The in-game F11/Alt+Enter toggle from a windowed start, and the Windows run,
still want the user's manual check on the other machine (AGENTS.md cross-platform rule).
### A-070 · 2026-12-13 · Reflection probe capture (10.2g slice 1): mirrored face views, per-slot face data
**Decision:** Slice 1 landed as planned (A-065), with three implementation choices worth recording. (1) Cube
face bases are right-handed as axis triples (for +X: right (0,0,−1), up (0,1,0), right × up = forward
(1,0,0)); the view is mirrored because its rows are right, up, −forward (camera convention: view space
looks along −Z), which is what Vulkan's cube sampling convention requires. `record_mesh_draws()` therefore
takes a `mirrored_view` flag that flips its front-face pipeline choice, since the mirrored view reverses
triangle winding on screen. The capture self test pins the face placement with coloured boxes on known
faces and the in-face axes with off-centre boxes on +X (centre samples alone would not: a 180° roll
preserves forward and winding). (2) The per-face frame data lives in
two mapped buffers, one per frame in flight, each holding all six faces: the host must not rewrite the
buffer a still-running frame's capture is reading. (3) Nothing samples the probe yet, and reflective draws
inside the capture do not read the previous cube (that needs slice 2's binding 7); they shade through the
existing fallback with the march early-out on the capturing flag, and glass through the environment. The
ping-pong pair, dummy 1×1 scene inputs, box-mip chain and "probe" GPU timestamp are in place for slice 2.
**Cost:** two RGBA16F cubes with mips plus a D32 face depth, created once; capture itself is not called by
the game yet, so no per-frame cost until slice 3 wires the anchor and cadence.

### A-071 · 2026-12-13 · Reflection probe sampling (10.2g slice 2): binding 7, fallback order, stale/rim guard
**Decision:** Slice 2 landed as planned (A-065). Binding 7 joins the lit set (`kLitBindings` 7 → 8) and is
pushed for every pass, opaque included (the opaque lit_conductor reaches `image_based_light_conductor()`);
`record_mesh_draws()` takes a `ProbeInput` and binds the environment specular cube in its place when no
capture exists yet, so the descriptor is always valid and the probe-disabled flag alone decides sampling.
Inside a capture, binding 7 is the previous capture (the environment before the first), so reflective draws
mirror each other one capture old; the face frame data therefore carries the previous capture's anchor
(the probe records it, `capture_position()`), since box projection interprets the sampled cube from where
it was taken, and before the first capture enabled stays clear so the environment stand-in is sampled
plainly, not box-projected with the probe's box and LOD scale. The marble metadata switches with the cube
the same way (recorded centre, travel; the renderer rewrites the main view's after a capture, so freshness
recovers on recapture), except the stale flag inside a capture is recomputed against where the marble is
now -- displacement from the previous recorded centre plus its travel past the 0.10 m limit
(`kProbeStaleLimit`) -- since the recorded flag alone misses movement between captures. After a capture the
renderer rewrites the main view's probe anchor/enabled to the new capture. `probe_reflection()` box-projects against the frame's fixed box and samples
at `roughness * probe_box_centre.w` (0 reads the LOD scale from the cube's mip count). In
`local_reflection_detail()` the probe replaces the environment/ground/contents fallback; a glass-sphere hit
nearer than the ground plane keeps the probe radiance sampled from the capture anchor towards the hit point
while fresh and inside the travel-shrunk recorded disc, and the analytic contents proxy when stale or outside
it (rim guard), reporting its distance either way so an SSR floor hit behind the marble never wins; a nearer
validated SSR hit still wins over the probe fill. Probe disabled, the old proxy path is unchanged (#64's
environment-fallback test passes unmodified, and a new check reads identical pixels with the probe or the
environment bound). The game does not capture or set the enabled flag yet (anchor/cadence, slice 3), so play
is unchanged; `metal.frag` needed no code change, only its comment, since `shade_conductor()` owns the order.
Glass inside a capture now refracts the previous capture instead of the environment (same binding).
**Verified:** debug build zero warnings; self test green on lavapipe including the new
`test_reflection_probe_sampling` (mirror through the probe with SSR forced to miss and box projection pinned
against a blue box on the uncorrected ray, opaque conductor on binding 7, marble colour through the probe vs
contents proxy disabled, SSR arbitration with and without the marble, stale 0.30 m proxy vs 0.05 m probe, rim
hit outside the recorded disc, per-face travel-shrunk disc, reflective-in-probe previous capture and capture
determinism, marble moved 0.30 m between captures reading the proxy inside the next capture vs stationary
reading through the previous one, CPU box-projection reference), validation clean, no leaked allocations.
**Cost:** one more pushed descriptor per lit pass and one cube sample per conductor fragment where the probe
replaces the proxies, plus a second probe sample on trusted glass-sphere hits (the anchor-direction lookup
for the marble, blended over the base sample); capture cost is slice 3's measurement.

### A-072 · 2026-12-13 · Analytically-drawn visible sky (gradient + clouds), environment cubemap untouched
**Decision (spec, PLAN 10.2h):** `sky.frag` stops sampling the environment cube and computes the visible
background analytically: gradient (`sky_background_radiance()` in `sky.glsl`, pale below the horizon) plus
fbm clouds from a new Kiln `noise.glsl` (integer-hash value noise, CPU-mirrorable for `test_sky`), drifted
by `FrameData.time.x`, faded at the horizon, sun disk attenuated by coverage toward the sun. The cube
binding drops out of the sky pipeline (`record_sky` loses its `Environment` parameter; callers are the
renderer, the 10.2g probe capture and the tests). The environment cubemap generation does not change.
**Why:** the panels/dark ground read wrong as a visible sky but are load-bearing for reflections (G-040);
splitting visible sky from lighting environment gives a clean background and keeps every reflection path
exactly as tuned. Clouds in the sky shader cost a few ALU per background pixel (horizon early-out, sun
coverage gated to a cone around the sun) against a billboard system's draws and sorting, and they appear
in probe reflections for free.
**Cost:** to be measured before/after in PERF.md (scene pass, 780M, the F-043 views); target under
0.5 ms added at 1080p-class sizes.

### A-073 · 2026-12-13 · Fullscreen confirmed working in-game (follow-up to A-069)
**Finding:** after A-069 merged (#71), the user confirmed fullscreen working in-game on the laptop (toggle
from a windowed start included). The Windows-machine run (`tools\verify.ps1`) is still outstanding; CI's
Windows build and lavapipe runtime jobs pass, but per AGENTS.md that does not cover real-GPU behaviour there.

### A-074 · 2026-12-14 · Cloud-sea sky implementation: planar layers, separate cloud include, lattice_ noise (amends A-072)
**Decision:** as A-072, `sky.frag` is fully analytic and the sky pipeline has no descriptor set
(`record_sky(cmd, sky, frame_data)`); `ReflectionProbe::capture` keeps its signature, so 10.2g's callers don't
change. Amended in the implementation:
- **Planar layers, not dir-space noise.** For the cloud sea (G-042) each layer is a plane one unit from the
  viewer along y (deck below, high layer above), at infinity; the direction projects onto it (`dir.xz / |dir.y|`),
  so cells shrink toward the horizon (the perspective cue of being above a layer), and the clouds never move with
  the camera's position. Detail fades into the haze as `exp(-distance / fade)`; below 0.004 the fbm is skipped,
  so the horizon band costs no noise. The high layer covers the sun disk through the same composite, with no
  separate sample toward the sun.
- **`sky_clouds.glsl`, included only by `sky.frag`.** Taw's lit game shaders include `sky.glsl` through
  `lighting.glsl`, so clouds in `sky.glsl` would compile noise into every lit shader.
- **`lattice_noise.glsl` with `lattice_` names** (PCG3D hash, value noise, fbm) instead of `noise.glsl`: the first
  build failed with "'value_noise': function already has a body" in `metal.frag`, because Taw has its own
  `game/shaders/noise.glsl` (`value_noise` in −1..1 on its seed hash, mirrored by `game/src/hash.hpp`). The two
  stay separate; unifying them would change the wood and steel patterns.
- **`environment_sample_test.frag` (test only).** `test_sky`'s "at the window" and "ground straight down" checks
  were the only proof that the environment cube's faces are oriented as the hardware samples them (the
  environment and IBL tests read texels). They move to `test_environment_sampling`, a fullscreen pass sampling
  the cube by direction.
**Testing:** the CPU mirror matches to ~2e-4 relative (integer hash: identical lattice values on both sides). Its
independent checks read only the GPU image: the level centre is the haze colour; looking down shows sunlit
tops (green channel > 1) and gaps (< 0.5); looking up shows both cloud and clear sky; both layers drift over
60 s; the sun disk survives the clouds over it.
### A-075 · 2026-12-14 · Reflection probe in the game (10.2g slice 3): anchor spring, every-frame cadence
**Decision:** Slice 3 landed as planned (A-065), with the open defaults chosen as follows. The anchor
(`game/src/probe_anchor.hpp`) targets the marble centre + 1.6 m horizontally towards the camera (against
the level's fixed heading) + 0.8 m up, chased by a critically damped spring per simulation tick and
interpolated for rendering, snapped on respawn/teleport like the follow camera. Its stiffness is 16/8
(horizontal/vertical), stiffer than the follow camera's 10/4: anchor lag is 2 v / stiffness, so at the
marble's ~6 m/s top speed 10 would leave the anchor 1.2 m behind its target and shrink or stretch the
1.6 m anchor-to-marble offset by most of itself depending on roll direction; 16 keeps the lag to 0.75 m.
Swimming against lag is still to be judged in motion. Cadence is every frame at 256², as a
`ReflectionProbeDesc::capture_interval_frames` field (1 = every frame; forced recaptures on level load,
respawn/teleport and marble look change ignore it), so the playtest can compare cadences and face sizes
against the 0.5 ms budget without recompiling shaders. The game fills the frame data every frame: fixed
parallax box from the level geometry bounds (test-scene constants there), LOD scale from the probe's mip
count, and anchor/marble metadata describing the cube the main view samples -- on a capture frame the
marble where it is now with travel 0 (all six faces record in one submission) and fresh by construction,
on other frames the last capture's metadata with the stale flag recomputed from the marble's displacement
plus travel past the 0.10 m limit. `Renderer::capture_reflection_probe` now returns whether it recorded,
so a failed capture stays due (and forced) next frame instead of being silently dropped.
**Verified:** debug build zero warnings; self test green on lavapipe including new CPU checks for the
anchor target/spring/snap/interpolation, cadence and staleness computation; playground and test-scene
runs under Xvfb/lavapipe capture every frame (the "probe" pass appears in the frame stats; lavapipe timing
is meaningless) with no leaked GPU allocations. Those runs exit non-zero in this VM on a pre-existing
present-after-write sync-validation hazard of the extracted-mesa/Xvfb environment, reproduced identically
on main without this change; the self test's validation is clean. Not verified: the look (low/high camera pegs, marble reflection, swimming), the probe's GPU
cost on the 780M against the 0.5 ms budget, and the Windows real-GPU run -- 10.2g is not done until the
user has looked and the cost is recorded (PLAN 10.2g done-when).
**Cost:** six 256² face renders plus mip blits per frame at the default cadence, timed as the "probe" GPU
pass in the frame stats; CPU cost is the anchor spring per tick and 6× draw recording of a tens-of-draws
list, no steady-state allocation.

### A-076 · 2026-12-14 · SSR stays layered for downward rays: bottom-exit floor over the probe (G-044)
**Decision:** PLAN 10.2g's open question -- keep SSR layered on the probe or drop the march -- is answered
for downward rays by the G-044 playtest: keep it. `screen_reflection()`'s towards-camera confidence fade no
longer applies to downward rays (exempted by `smoothstep(-0.05, -0.35, direction.y)`), so a peg's
camera-facing side can march to the floor in front of it or exit the frame's bottom; and lighting.glsl's
gate on the unvalidated bottom-exit fallback over the probe (slice 2) now applies only to non-downward
rays, so that floor sample blends over the probe where the probe's own floor image is self-occluded by the
reflecting peg. Sphere arbitration is unchanged (any sphere hit still wins over the fallback), as is the
probe-disabled path. The march's cost stands against its 0.3 ms budget (F-043); dropping SSR entirely
would re-open the pale band, so the saving is not taken.


### A-077 · 2026-12-14 · Downward SSR misses are floor exits: ground proxy over the probe (G-045)
**Decision:** `ScreenReflection` gains `floor_exit`. `screen_reflection()` reports it, with no radiance,
when a downward ray marches without a validated floor hit: out of the frame's bottom over sky (bottom row
depth 0), at the near plane (close camera), out a side edge, or the full march distance. The bottom-exit
clamped sample stands where the bottom row has scene. `image_based_light_conductor()` substitutes the
material's ground proxy at the ray's analytic plane crossing, faded by the proxy's reach (3 m for metal),
only with the probe enabled and only downward; sphere arbitration and the horizontal gate are unchanged,
and probe-disabled the floor exit contributes nothing (the local reflection already is the ground proxy),
so that path is byte-for-byte the old miss. A floor far past a platform edge keeps the probe's cloud sea
through the reach fade. Also from review: the towards-camera exemption's reversed-edge `smoothstep` is
written `1.0 - smoothstep(-0.35, -0.05, direction.y)` (reversed edges are undefined in GLSL), and a failed
probe frame-data publication now reports capture failure instead of success.

## Findings

### F-001 · 2026-12-10 · Toolchain baseline
All current at project start: GCC 16.2, clang/lld 23.1, CMake 4.5, Ninja 1.13, shaderc/glslc 2026.4,
SPIRV-Tools 1.4.363, Vulkan loader/headers/validation layers 1.4.363, Mesa RADV 26.3 (AMD Radeon 780M),
SDL3 3.4.22, gdb 18.1, RenderDoc 1.46, ccache 4.14. Session type: Wayland.
Pinned dependency tags: SDL `release-3.4.22`, Vulkan-Headers/volk `vulkan-sdk-1.4.363.0`, VMA `v3.5.0`,
GLM `1.0.3`, Jolt `v5.7.0`, Tracy `v0.15.0`.

### F-002 · 2026-12-10 · Jolt 5.7 builds GPU compute shaders by default
Jolt 5.7 added GPU compute backends (DX12, Vulkan, Metal, CPU compute) for its hair simulation and tries to
compile HLSL shaders with `dxc`, which fails when `dxc` isn't installed (exit 127).
**Fix:** `JPH_USE_DX12`, `JPH_USE_VK`, `JPH_USE_MTL`, `JPH_USE_CPU_COMPUTE` set `OFF` in
`cmake/KilnDependencies.cmake`. We don't use hair simulation.

### F-003 · 2026-12-10 · Jolt build defaults worth knowing
- Jolt compiles with AVX2 (`USE_AVX2` ON) by default, so x86 builds need a CPU from roughly 2015 or later.
  Revisit before distributing builds.
- Jolt's `INTERPROCEDURAL_OPTIMIZATION` option only enables LTO for its Release configs; Debug is unaffected.
- RTTI and object streams are disabled (`CPP_RTTI_ENABLED`, `ENABLE_OBJECT_STREAM` OFF); Jolt's debug renderer
  and profiler are off.

### F-004 · 2026-12-10 · SDL warnings come from its own sources
SDL 3.4.22 emits a few `-Wunused-but-set-global` warnings when compiling its own `.c` files with clang 23.
Declaring the dependency `SYSTEM` only silences warnings from its headers in our code, not its own sources.
Harmless; our targets build warning-free.

### F-005 · 2026-12-10 · LeakSanitizer false positives from SDL's runtime-loaded libraries
SDL `dlopen()`s system libraries (Wayland, xkbcommon, GL/Vulkan drivers while probing) and `dlclose()`s some
of them, even before shutdown. Memory referenced only from an unloaded library's static data is then reported
as leaked from `<unknown module>`, which can't be suppressed by name. Confirmed by running with `dlclose`
disabled: the reports disappear.
**Fix (Debug + sanitizer builds only):** `kiln/src/core/sanitizer_support.cpp` overrides `dlclose` with a no-op
so libraries stay loaded until exit, and suppresses one real but foreign leak: `wl_proxy_create_for_id`
(libwayland-client proxy for a compositor-announced object that SDL never destroys, ~96 bytes, seen on KDE).
The file is compiled into each executable via an `INTERFACE` source on `kiln`, because a static-library object
that only overrides a libc symbol is never pulled in by the linker.

### F-006 · 2026-12-10 · Wayland doesn't show a window until something is presented
On Wayland (KDE Plasma here), a window with no attached buffer is never mapped: no window, no keyboard focus.
**Workaround until Step 3:** `Window::present_placeholder()` fills the window through SDL's software framebuffer
(`SDL_GetWindowSurface`). It must be removed when the Vulkan swapchain takes over (the two can't be mixed).
X11 behaves the same way with the placeholder; both verified.

### F-007 · 2026-12-10 · Game loop baseline (Debug + ASan, software placeholder present)
Measured with `taw --run-for 3 --max-fps N` on the Radeon 780M laptop, KDE Wayland:
- Simulation held **240 ticks/s** at every frame cap tested (uncapped, 30, 144, default).
- Uncapped: ~800 fps, ~1.2 ms per frame, almost all of it the SDL software placeholder present; occasional
  ~50 ms stalls from that present path (compositor). Not representative of Vulkan; re-measure in Step 3.
- Display refresh reported by SDL: 60 Hz, so the default cap is 60 fps.

### F-008 · 2026-12-10 · Clang 23 warns on partial designated initializers
`-Wextra` in clang 23 includes `-Wmissing-designated-field-initializers`, which flags the idiomatic Vulkan style
`VkFenceCreateInfo{.sType = ..., .flags = ...}` (remaining fields zero-initialized, which is well-defined).
Disabled (`-Wno-missing-field-initializers`, `-Wno-missing-designated-field-initializers`) in
`cmake/KilnOptions.cmake`; all other warnings stay errors.

### F-009 · 2026-12-10 · Vulkan bootstrap baseline (Radeon 780M, RADV, KDE Wayland, 1280x720)
- Swapchain: 4 images, mailbox supported. Graphics and present share queue family 0. timestampValidBits = 64.
- Debug + validation + sync validation, clear-only frame: GPU **~0.014 ms** per frame; CPU work ~0.8–0.9 ms per
  frame at 60 fps (mostly validation layers); 240 ticks/s held.
- Uncapped immediate: ~3400 fps in Debug. Zero validation errors or warnings in mailbox, FIFO and immediate.
- Note: in zsh, `$args` isn't word-split; use `${=args}` when scripting runs with options in a variable.

### F-010 · 2026-12-10 · Memory heaps on the Radeon 780M (UMA)
RADV reports two heaps: heap 0 host (~2.4 GiB budget) and heap 1 device-local (~4.7 GiB budget, carved from system
RAM). `Dynamic` buffers (host-visible, prefer device-local) land in the device-local heap, as intended for
per-frame data on UMA/ReBAR systems.
### F-011 · 2026-12-10 · Leak detectors verified with a planted leak
A deliberately leaked `kiln::Buffer` (heap object never deleted) was caught by every layer: in Debug, VMA's own
assertion aborts in `vmaDestroyAllocator` (exit 134) right after `GPU memory: 1 allocations (4096 bytes) still
alive`; in Release the leak check line appears and `tools/verify.sh` fails. Because the abort happens first, LSan's
report doesn't print in that case; the exit code still fails the run. Clean code: `tools/verify.sh` passes in ~10 s.

### F-012 · 2026-12-10 · GCC builds have no LTO with lld
With GCC 16, CMake's IPO check fails because lld can't link GCC LTO (GIMPLE) objects, so `check_ipo_supported`
reports LTO unsupported and the build continues without it. Release builds with GCC are therefore a
portability check, not the shipping configuration (clang + lld with LTO). GCC 16 builds Kiln and Taw with
zero warnings.

### F-013 · 2026-12-10 · ccache and precompiled headers (Jolt)
Jolt builds with a precompiled header, and by default ccache refuses every PCH compile ("could not use precompiled
header"): 95% of CI compile calls were uncacheable. Measured locally (release, 16 cores, fresh build directory):

| Configuration | Cold | Warm (ccache) |
|---|---|---|
| clang, PCH, `-Xclang -fno-pch-timestamp` + `CCACHE_SLOPPINESS=pch_defines,time_macros,include_file_mtime,include_file_ctime` | 17 s | 5 s (100% hits) |
| GCC, PCH, same sloppiness | 22 s | 20 s (~1% hits: GCC PCH files differ between builds) |
| GCC, PCH disabled (`CMAKE_DISABLE_PRECOMPILE_HEADERS=ON`) | 46 s | 6 s (100% hits) |

Disabling PCH everywhere would slow cold clang builds (13 s → 23 s without ccache), so CI keeps PCH for clang with
the settings above and disables it only for the GCC job.
In CI (warm re-run, every compile a ccache hit): Build step 3 s (clang Debug), 21 s (clang Release, LTO link),
28 s (GCC Release); whole jobs 61–84 s, down from 2.5–5.5 min cold. Configure (~20 s) and package installation
are now the largest parts of a job.

### F-014 · 2026-12-10 · First clang-tidy pass
27 unique findings on the existing code: one real issue (`Renderer::fail()` is `noexcept` but built a
`std::string` via `vk_error()`, which could throw), small fixes (an `int` multiplication widened to
`VkDeviceSize`, a member initialized in the constructor body, a nested `if`, `typedef` → `using`, a constant named
`g_` instead of `k`, 7 places without designated initializers) and false positives that led to config changes:
`misc-misplaced-const` (flags `const VkDevice`), `bugprone-signed-bitwise` (every Vulkan flags OR is signed by C
enum rules), and one `missing-std-forward` in `log::write` (`std::make_format_args` needs lvalues; `NOLINT`).
clang-tidy's auto-fixes ignore our formatting (`.width=x`) and once added a duplicate include: review `--fix`
diffs. Planted bugs: a leak is reported by `clang-analyzer-cplusplus.NewDeleteLeaks` and
`cppcoreguidelines-owning-memory`, a use-after-move by `bugprone-use-after-move` and `clang-analyzer-cplusplus.Move`.
Full run: ~8 s on 16 cores. CMake 4's module scanning (on by default for C++20+) put `.modmap` response files into
`compile_commands.json`, breaking clang-tidy on an unbuilt tree; disabled with `CMAKE_CXX_SCAN_FOR_MODULES OFF`.
CI confirmation (2026-12-10): a throwaway draft PR (#15) with the same planted leak and use-after-move failed the
`clang-tidy` CI job (run 48469847099) with all four findings above.

### F-015 · 2026-12-10 · Running Kiln headless: SDL offscreen driver + lavapipe
- SDL 3.4's `offscreen` video driver creates Vulkan surfaces (headless), so the self test and game run need no
  display server or Xvfb; verified with RADV locally and lavapipe in CI.
- Arch's `vulkan-swrast` installs the ICD as `/usr/share/vulkan/icd.d/lvp_icd.json` (no `.x86_64` suffix); a wrong
  `VK_DRIVER_FILES` path makes SDL report "Installed Vulkan doesn't implement the VK_KHR_surface extension".
- In CI lavapipe reports `llvmpipe (LLVM 23.1.5, 256 bits)`; the job takes ~3 min (1 min of it package install).
  Validation and ASan/LSan/UBSan report nothing from Mesa, so no suppressions were needed.
- Planted-leak test (throwaway PR #16, run 48470209450): the job fails (6 checks), with
  `GPU memory: 1 allocations (4096 bytes) still alive at shutdown` in both runs; as in F-011, VMA's assertion aborts
  before LSan prints.

### F-016 · 2026-12-10 · The CodeQL action only reported alerts on the PR's diff
GitHub's CodeQL action runs diff-informed analysis on pull requests (log: "created diff range extension pack"), so
all earlier runs reported 0 results: they only looked at changed lines. The first full analysis (CLI, PR #17)
found 443 alerts: 434 in third-party headers (395 `cpp/unused-static-variable` in Vulkan-Headers) and 9 in our code.
3 were valid (`cpp/loop-variable-changed`, argument parsing modified a `for` counter; rewritten with a cursor); 6 were
false positives for our code (`unused-local-variable` on empty parameter packs in `log.hpp`, `commented-out-code` on
a usage example, `irregular-enum-init` on the HID-mirroring `Key` enum) and those rules are excluded. After the fix:
13 results in total, all in third-party headers and dropped; 0 in Kiln/Taw; 176 rules. Both jobs take ~6 min together.

### F-017 · 2026-12-10 · Copies in one command buffer race without a barrier, even if they look ordered
The first upload self test wrote a whole buffer, then patched a sub-range in the same batch, expecting the second
copy to win. Synchronization validation reported `WRITE_AFTER_WRITE hazard` on `vkCmdCopyBuffer`: transfer commands
in one command buffer may execute in any order without a barrier between them. `UploadBatch` now rejects overlapping
regions of the same buffer (and the same image twice) in one batch as a programmer error instead of inserting barriers.

### F-018 · 2026-12-10 · Pipeline cache timings and Debug/Release misses (RADV, Radeon 780M)
- Tonemap pipeline: first ever creation 5.7 ms (Debug) / 3.4 ms (Release); from our cache 0.45 ms / 0.07 ms.
  Without our cache, but after RADV's own on-disk shader cache has seen the shaders, a miss costs ~0.45 ms (Debug),
  so our cache matters most on drivers without a built-in disk cache and for the first run after a driver update.
- Debug and Release share the cache file, but miss each other's entries: Debug shaders are compiled with `-g`, so
  their SPIR-V differs. Each build re-adds its pipelines on its first run; harmless.

### A-032 · 2026-12-10 · Heap allocation tracking with counting operator new/delete
- **Decision:** Kiln replaces all forms of the global `operator new`/`operator delete` (plain, array, sized,
  aligned, nothrow) with versions that count allocations in one relaxed atomic and forward to `malloc`/`free`
  (`aligned_alloc` for over-aligned types; `_aligned_malloc`/`_aligned_free` on Windows, whose `free` can't release
  aligned blocks). Defining every form keeps each allocation paired with the matching deallocation.
  `new_delete.cpp` is compiled into each executable, like `sanitizer_support.cpp`: replacement functions must be
  linked into the program, and the linker wouldn't pull them out of the static library.
- **Builds:** `KILN_TRACK_ALLOCATIONS` (CMake option, on) enables it everywhere except Debug with sanitizers,
  where ASan provides its own `operator new`. That includes Release: the cost is one uncontended atomic increment
  per allocation, and the frame loop should make none, so the number that matters is measured in the build that
  ships. Turn the option off for distribution builds if it ever shows up in a profile.
- **Reporting:** the game loop samples the count around each iteration (ticks, render, stats). Frame stats show
  allocations per interval ("n/a" when not tracked) and warn when allocations happen after a 1 s warm-up
  (`LoopConfig::warmup`). At exit the loop logs the steady-state total; `tools/verify.sh` runs the Release game and
  fails unless it is 0. A self test checks that allocations are actually counted, so a broken tracker can't
  report a false 0.
- **Scope:** C++ allocations only. C libraries and drivers calling `malloc` directly (SDL, the Vulkan loader,
  Mesa) aren't counted; per-frame driver allocations would show up as growth in a long run instead.
- **Why:** "no heap allocations in the frame loop" (AGENTS.md) needs a detector, or it silently regresses. A
  counting `operator new` is the standard, dependency-free way; heaptrack and Tracy's memory profiling remain for
  finding where allocations come from.
- **CI:** the runtime job runs Debug with sanitizers, so it doesn't check allocations; the Release check runs in
  `tools/verify.sh` before every PR.

### A-033 · 2026-12-10 · Per-frame data through a buffer device address; camera conventions; arena deferred
- **Per-frame data:** one `sizeof(FrameData)` (320 bytes) mapped `Dynamic` buffer per frame in flight, written
  after `begin_frame()` waited for that slot's fence. `Buffer::write()` flushes the range (needed when `Dynamic`
  memory isn't host-coherent; a no-op otherwise), and the queue submit makes the host write visible to the GPU, so
  no pipeline barrier is needed. Shaders get the address in push constants and read it as a `buffer_reference` block
  (std430). Every member is a `mat4` or `vec4`, so C++ and GLSL layouts match without padding rules; a
  `static_assert` pins the size. Chosen over a uniform buffer descriptor: no descriptor sets or updates, and the
  same mechanism will serve per-draw and scene data (PLAN, Step 4 design decisions).
- **Camera conventions:** right-handed, +Y up, cameras look along local -Z. Projection: reverse-Z with an
  infinite far plane (depth = near / -z: 1 at the near plane, → 0 at infinity), matching the depth target cleared
  to 0 with GREATER. Vulkan's clip space has +Y down; the projection flips Y (`m[1][1] = -f`) rather than using a
  negative viewport height, so every viewport stays standard. `yaw_pitch_orientation()` builds a roll-free
  orientation.
- **Sky:** `Renderer::draw_sky()` draws a procedural gradient + sun disk as the scene background, unprojecting each
  pixel with the inverse view-projection. It is the visible proof that camera data reaches the GPU, and the
  background until Step 5's lighting brings a proper sky.
- **Frame scratch allocator deferred to 4.7:** nothing in 4.5 needs per-frame scratch memory (the frame loop makes
  no allocations at all), and its planned first consumer, the draw list, arrives with the cube in 4.7. Per A-013:
  no speculative code without a consumer.

### F-019 · 2026-12-10 · Allocation counts in the frame loop
- Release, uncapped, 5 s (21 465 frames, Radeon 780M): **0** heap allocations in steady state and 0 during the
  first second. Nothing in the current loop allocates (Release doesn't print the per-second stats line, which is
  debug level; its formatting reuses a per-thread buffer anyway).
- A window resize allocates **16 times** per swapchain rebuild (swapchain creation through vk-bootstrap and the
  image/view vectors; not traced individually); the tracker reports it as a steady-state warning. Acceptable: resizes are rare and already stall on
  `vkDeviceWaitIdle`.
- The sky pass adds ~0.03 ms to the scene pass at 1280×720 (0.137 ms, was ~0.11 ms with only the clear); tonemap
  0.09 ms.

### F-020 · 2026-12-10 · A CodeRabbit check can hang when posting its review fails
On PR #23, CodeRabbit finished a review, but GitHub timed out while it posted the two inline comments. The
`CodeRabbit` check run stayed "Review in progress" (38 min and counting), no review was submitted, and no check suite
event fired, so the PR listener (A-030) never woke up. CodeRabbit had instead posted an issue comment "Review comment
publication is unconfirmed" listing the findings. A pushed fix plus `@coderabbitai review` started a fresh review that
completed normally. AGENTS.md now says to look for that comment when `CodeRabbit` is the last pending check for more
than ~15 minutes.

### A-034 · 2026-12-10 · Mesh pool: one vertex format, shared buffers, meshes as ranges
- **Vertex:** position, normal (vec3 each), UV (vec2), color (RGBA8 unorm, R in the lowest byte): 36 bytes,
  interleaved, one binding. Tangents wait until normal maps need them.
- **MeshPool:** one device-local vertex buffer and one 32-bit index buffer, sized at creation (default 256 Ki
  vertices + 1 Mi indices = 13 MiB). `add(upload, mesh)` validates the mesh (non-empty triangle list, every index in
  range, fits the pool), reserves a range and queues the data into the caller's `UploadBatch`, so several meshes
  share one staging buffer and submit. Bump allocation without per-mesh free: levels are loaded as a whole, and
  `reset()` drops everything. Indices stay relative to their mesh (`vertexOffset` in the draw), so meshes are
  position-independent in the pool. Capacity is capped at `INT32_MAX` vertices because `vertexOffset` is signed.
- **Why shared buffers:** binding once per frame and drawing ranges is what static-geometry merging and
  indirect/multi-draw need later (PLAN performance strategy); per-mesh buffers would mean per-draw binds and many
  small allocations.
- **Ownership:** the `Renderer` owns the pool (it will bind it for mesh draws, starting in 4.7); games fill it at load time through
  `renderer.meshes()` and `renderer.gpu()`. Pool buffers also allow TRANSFER_SRC, for readback in self tests and a
  later compaction.
- **Winding:** generators emit counter-clockwise front faces seen from outside (checked by the self test). Whether
  the pipeline's `VK_FRONT_FACE_COUNTER_CLOCKWISE` matches after the projection's Y flip is verified in 4.7, when
  the first mesh is drawn.

### A-035 · 2026-12-10 · Forward lit meshes, frame arena in the game loop, MeshRenderer
- **Lit pipeline:** `mesh.vert` + `lit.frag`, one pipeline for all pool meshes. Push constants (88 bytes): model
  matrix, color, frame-data address (`mesh_push.glsl` mirrors `MeshPushConstants`). Normals use the inverse-transpose
  of the model matrix in the vertex shader. Lighting is a placeholder until Step 5: Lambert (albedo/π) and normalized
  Blinn-Phong (n = 64, F0 = 0.04) from the sun, plus `albedo × sky_radiance(n)` as ambient, which is what a diffuse
  surface receives from a uniform sky. `sky.glsl` holds the sky function for both the background and the ambient.
- **Sun units:** `FrameData::sun_color` is the sun's irradiance on a surface facing it. The sky draws the disk
  `kSunDiskScale` (15) times brighter, so it reads as a light source without a physical ~10⁴ ratio.
- **Winding:** counter-clockwise front faces (procgen) with `VK_FRONT_FACE_COUNTER_CLOCKWISE` are correct with the
  projection's Y flip (A-033). Verified by a self test that fails if the front face is flipped (it then sees an
  inside face without direct light), if depth testing is off (the far box drawn last wins), or with LESS.
- **Frame arena:** owned by `run_game_loop` (`LoopConfig::frame_arena_bytes`, 1 MiB), reset before each
  `render()`, passed as `FrameContext::arena`. A `std::pmr::monotonic_buffer_resource` over a preallocated buffer;
  the upstream counts heap fallbacks and `reset()` warns with the size to configure. `release()` rewinds to the
  initial buffer (C++20 semantics; checked by a self test that gets the same pointer after reset).
- **MeshRenderer:** stored densely (entity list + components, index-aligned) with a per-entity slot index, so draw
  list building iterates only drawable entities. `MeshRange` moved to its own header so `scene.hpp` doesn't include
  Vulkan. `append_mesh_draws(scene, alpha, draws)` builds `MeshDraw`s (model matrix from the interpolated
  transform) into a `std::pmr::vector` on the frame arena.

### A-036 · 2026-12-10 · Mirrored and singular mesh draws; shared draw recording; fixed placeholder camera
- **Mirrored models:** a model matrix with a negative determinant (e.g. scale −1 on one axis) reverses the
  screen-space winding, so the counter-clockwise pipeline would cull its outside faces. `create_lit_pipelines()`
  builds a second pipeline with clockwise front faces, and `record_mesh_draws()` picks one per draw by the sign of
  `determinant(mat3(model))`, rebinding only when it changes. Chosen over dynamic front-face state because it keeps
  every other pipeline's dynamic state unchanged; it costs one extra pipeline at startup.
- **Singular models:** draws with |determinant| < 1e-12 (an axis scaled to zero, e.g. while interpolating a scale
  through 0) are skipped: they cover no area, and the shader's inverse normal matrix would be undefined.
- **Shared recording:** pipelines and draw recording live in `kiln/render/mesh_draw.hpp`, used by
  `Renderer::draw_meshes()` and by the lit self test, so the test exercises the production path (CodeRabbit, PR #25).
- **Draw list growth:** `append_mesh_draws()` grows the list geometrically; an exact reserve per call would
  reallocate on every append, and the arena only reclaims memory at the next reset.
- **Camera:** the slowly orbiting camera from 4.5 (proof that the sky follows the view) made the lit cube hard to
  read, since highlights moved with both the spin and the orbit. The sky and lit self tests cover view dependence
  now, so Taw's camera keeps a fixed orientation, following the marble, with the sun behind it and to the right.

### A-037 · 2026-12-10 · Physically based direct lighting; material in push constants; icosphere
- **BRDF** (`kiln/shaders/brdf.glsl`): Cook-Torrance with GGX D, height-correlated Smith visibility (Heitz 2014,
  folded with 1/(4 n·l n·v)), Schlick Fresnel; Lambert diffuse times (1 − metallic); F0 = mix(0.04, albedo,
  metallic). Perceptual roughness is clamped to ≥ 0.045 (alpha ≈ 0.002 keeps D finite in fp32) and squared into
  alpha. Chosen as the common real-time reference model (Filament, UE4), so the IBL split-sum (5.3) can match it.
  n·v is clamped to 1e-4 rather than culled, since interpolated normals at silhouettes can face slightly away.
- **Sun lobe width:** the sun is a directional light with the same 1.8° disk the sky draws (`kSunCosRadius`, now in
  `sky.glsl`), and a disk can't make a highlight narrower than itself, so the sun term uses
  alpha = max(alpha, sin(radius) = 0.0316). Simpler than a representative-point area light and enough for a
  distant sun; it removes the sub-pixel, flickering highlight of a perfectly smooth surface under a point light.
- **Material per draw:** `MeshDraw` and `MeshRenderer` gain `roughness` (default 0.5) and `metallic` (0), passed in
  push constants after the color (96 bytes, within the guaranteed 128). Per-draw push constants rather than a
  material buffer: there are few materials, and Step 6's wood and glass get their own shaders anyway.
- **Ambient until 5.3:** diffuse only, albedo × (1 − metallic) × sky radiance along the normal. No specular ambient,
  so smooth metals are black away from the sun's highlight; that's what IBL fixes.
- **Icosphere** (`kiln/procgen/icosphere.hpp`, moved from Step 6): shared vertices, normal = position, CCW;
  equirectangular UVs with seam-crossing triangles using u + 1 copies (u up to 1.5, sample with repeat) and a pole
  copy per triangle with the average u of its neighbours. Capped at 6 subdivisions (41k vertices); the self test's
  cap check took 0.6 s at 7 in Debug with sanitizers.
- **Test scene:** Taw shows spheres in two rows (blue plastic, gold; roughness 0 → 1) on a floor, with the cube, until
  levels exist. The placeholder camera moved higher, further back and pitched further down so the cube doesn't hide the spheres
  and stays fully in view. Its offset is in camera space (rotated with the camera), so the cube's place on screen
  depends on the offset's direction, not on the pitch: a first try at (0, 2.5, 5) cut off the cube's bottom
  (CodeRabbit, PR #26); (0, 1.1, 6.7) with pitch −0.47 puts the marble 9° below the view centre.

### A-038 · 2026-12-10 · Environment cube generated at startup; compute pipelines, samplers, image views
- **Environment** (`kiln/render/environment.hpp`, `kiln/shaders/environment.glsl`): the sky gradient plus three
  soft rectangular "workshop" panels (an overhead softbox, a window to the left, a warm strip light front right),
  defined by a centre direction, an up hint, half sizes on the plane at distance 1 (a gnomonic projection, so they
  stay rectangles in reflections) and an edge softness. The sun stays out of it: it is the analytic light that
  also casts the shadow (5.4), so including it would count it twice.
- **Generation:** at renderer creation, in one `OneShotCommands` submission: `env.comp` writes mip 0 of a 256²
  RGBA16F cube through a 2D-array storage view (one invocation per texel, z = face), then blits build the full mip
  chain (linear filter at exactly half size = 2×2 box average), and one barrier leaves every mip in
  SHADER_READ_ONLY. GPU time from two timestamps, logged with the CPU time. The compute pipeline, its layout and
  the storage view are released after the wait; only the cube and its sampler are kept. Mip 0 at 256² is coarser
  than the screen, but it is only seen directly as the skybox (magnified, bilinear); 5.3 derives the lighting from
  its mips.
- **Cube face convention:** `cube.glsl` follows the Vulkan spec's face selection table (layer order +X, −X, +Y, −Y,
  +Z, −Z). The self test checks it against hardware sampling with a view straight at the window panel; a texel
  readback alone would only compare the shader with its own CPU copy.
- **Skybox:** `sky.frag` samples the cube at LOD 0 (always magnified at screen resolution; explicit LOD also avoids
  derivative-based mip selection in tiny test targets) and adds the sun disk analytically. Pipeline and recording
  are shared code (`sky_draw.hpp`), as with the lit meshes. `lit.frag` keeps the analytic sky gradient as diffuse
  ambient until 5.3.
- **New engine types:** `ComputePipeline` (+ desc), `Sampler` (+ desc), `ImageView` (extra views of mips/layers),
  `ImageDesc::array_layers` and `::cube` (cube-compatible, default view CUBE), `full_mip_count()`.
  `UploadBatch::add_image` rejects layered images: its copy and transitions cover layer 0 only.
- **Graphics queue supports compute:** compute work is recorded on the graphics queue, so `GpuContext` picks the
  first family with both graphics and compute instead of vk-bootstrap's first graphics family, and gets its queue
  directly (vk-bootstrap creates one queue per family by default). Vulkan only guarantees such a family on some
  device of the implementation, not on every one, so it is a device selection criterion: the most preferred of
  vk-bootstrap's suitable devices (`select_devices()`) that has one. Same family on all GPUs seen so far
  (CodeRabbit, PR #27).
- **Size:** a power of two up to `maxImageDimensionCube`, checked before creation, so every mip is exactly half its
  parent and each blit is the documented 2×2 average (a size of 6 would blit 3 → 1 by point sampling).
- **Timing:** the first barriers use ALL_COMMANDS as source stage so the generation waits for the start
  timestamp; otherwise the dispatch may start before it and the logged GPU time would be too short.

### F-021 · 2026-12-10 · Bilinear cube sampling rounds off the sky gradient's kinks
- Comparing the skybox (cube, 256², bilinear) with the analytic environment per pixel: below 0.8% relative error
  everywhere except at the gradient's two slope discontinuities: right at the horizon (`sqrt(up)`, infinite slope:
  8%) and 14.5° below it, where the ground blend saturates (`sqrt(min(-4 up, 1))`: 2.2% on small values). It is
  correct filtering, not a bug. The sky test allows 3%, and 12% within ~1.2° of the horizon (still on every
  channel, so a broken channel there is caught); the cube's texels are checked exactly (2e-3) by a readback test. If the horizon line ever looks too soft, give the gradient
  a smooth (C¹) shape rather than raising the cube resolution.
- First suspect was the strip light's thin soft edge (0.04, ~5 texels), but softening it changed nothing; the debug
  log of the worst pixels pointed at y = −0.249. Rule of thumb kept anyway: panel edges should span several cube
  texels, or they alias in the skybox.

### A-039 · 2026-12-10 · Image-based lighting: irradiance, prefiltered specular, BRDF LUT
- **What:** ambient light in `lit.frag` comes from three maps derived from the environment cube (A-038), all owned
  by `Environment` and generated in its startup submission after the environment's mips: an irradiance cube
  (`irradiance.comp`, 32², stores E/π so a Lambert surface reflects albedo × texel and a uniform radiance L gives
  exactly L), a GGX-prefiltered specular cube (`specular.comp`, 128², 6 mips, mip m = perceptual roughness
  m / 5, n = v = r assumed, weighted by n·l; roughness 0 is the environment read at the matching mip) and the
  split-sum BRDF LUT (`brdf_lut.comp`, 128², (A, B) per n·v and roughness, with brdf.glsl's GGX and
  height-correlated Smith, so the ambient specular matches the direct BRDF). Sizes and the specular mip count are
  `EnvironmentDesc` fields; `uniform_radiance` replaces the procedural environment (white furnace tests).
- **Sampling:** Hammersley sequences (cosine-weighted for irradiance, 1024 samples; GGX for the LUT, 1024, and for
  specular 256 at mip 1, ×4 per mip down to 4096, so every mip costs about the same) with filtered importance
  sampling (Křivánek & Colbert 2008): each sample reads the environment mip matching its solid angle, so few
  samples give smooth maps. No mip bias (the usual +1 biases the result, F-022). The helpers live in `ibl_sampling.glsl`, mirrored on the CPU by the self tests.
- **Shading:** diffuse irradiance plus split-sum specular (prefiltered radiance × (f0 A + B)) with
  multiple-scattering energy compensation (Fdez-Agüera 2019): single-scattering GGX loses the energy of light that
  bounces between microfacets (1 − A − B, large on rough surfaces); the compensation adds it back tinted by the
  average Fresnel, for a few ALU ops. Diffuse gets
  what neither specular term reflects. No specular occlusion or horizon fading yet: objects don't occlude the
  environment (shadows in 5.4 cover the sun only), so a smooth sphere on the floor reflects the environment's
  ground under it rather than the floor.
- **Binding:** the lit pipelines get a push-descriptor set (irradiance, specular, LUT; one sampler for all), pushed
  once per `record_mesh_draws()` call, which now takes the `Environment`. Normal and mirrored pipelines share the
  set layout, so the set stays bound across pipeline switches.
- **Format:** the LUT is RGBA16F (A, B, 0, 1), not RG16F: `rg16f` storage images need the optional
  `shaderStorageImageExtendedFormats` feature. 128 KiB, negligible.
- **Cost:** generation 5.5 ms GPU on the 780M (Release and Debug alike), once at startup (not broken down per
  pass); 2.4 ms with 256 specular samples everywhere, which biased the rough mips (F-022). Per
  pixel: three texture fetches; scene pass 0.298 → 0.339 ms at 1280×720 (Debug, uncapped).

### F-022 · 2026-12-10 · Filtered importance sampling blurs the horizon into the ground's irradiance
- With the +1 mip bias and 512 samples, the irradiance of the ground-facing (−Y) direction came out 12% too blue
  against a fine CPU integration of the analytic environment: grazing samples (low pdf) read very coarse mips,
  and a cube's box-filtered coarse mips average across the horizon (a whole face's sky and ground), so sky leaks
  into the ground. Dropping the bias for irradiance (it guards the specular against aliasing; the cosine lobe is
  smooth) and doubling the samples to 1024 brought it to 2.2% (≤ 1% on the other faces); the test allows 3.5%.
- The specular cube had the same problem, worse: with the +1 bias and 256 samples, the roughest mip was 37% off
  on the ground-facing face (3–8% on the others) against a CPU evaluation of the same estimator on the analytic
  environment (CodeRabbit asked for a check of the rough mips, PR #28). No bias: 15%; no bias and 1024 samples:
  4.2%, at 4× the cost. Scaling the samples with the mip (256 at mip 1, ×4 per level, capped at 4096): within 1%,
  for 5.5 ms instead of 2.4 ms GPU at startup. The test allows 2.5%.
- If bias shows up again, cap the lod for grazing samples, or use more samples, before suspecting the shader.

### A-040 · 2026-12-10 · Sun shadow map: one orthographic map, bounds in the frame data, PCF
- **What:** `ShadowMap` (`kiln/render/shadow.hpp`) owns a D32 2048² map, a comparison sampler and a depth-only
  pipeline (`shadow.vert`, no fragment shader). `record_shadow_pass()` clears it, draws the scene's draw list from
  the sun and leaves it readable; the renderer calls it from `draw_shadows()` (before `begin_scene()`, its own
  `shadow` GPU pass), the self tests call it directly. One map for all frames in flight, like the HDR target:
  the pass's first barrier waits for the previous frame's fragment reads.
- **Projection:** one orthographic view of a bounding sphere given by the game, reverse-Z like the main view
  (depth 1 on the sun's side of the sphere, cleared to 0). The bounds travel in the frame data
  (`make_frame_data(..., ShadowBounds)`; `FrameData::sun_view_projection` and `shadow.x` = radius, 0 = no
  shadows) rather than through a `set_shadow_bounds()` call as planned: the matrix depends on the sun, which is
  frame data already, and tests build frame data directly. Bounds are static in Taw, so the map doesn't shimmer;
  moving bounds would need texel snapping. No cascades: levels are small (a 9 m radius gives 8.8 mm texels).
- **Acne vs peter-panning:** rasterizer bias −1 constant, −2 slope (negative pushes stored depth away from the sun
  in reverse-Z) plus a normal offset of 0.75 texels facing the sun to 1.5 texels at grazing angles. No culling in
  the shadow pass: meshes are closed, and mirrored models need no second pipeline. The self test checks a receiver
  at 45° to the sun comes out fully lit.
- **Filtering:** `sampler2DShadow` with compare GREATER_OR_EQUAL (lit when the surface is at least as near the sun
  as the stored occluder), bilinear where the format supports it (hardware 2×2 PCF per tap; a warning and point
  taps otherwise), 4×4 taps one texel apart: edges blur over ~5 texels. Border depth 0: lookups beside the map (outside
  the bounds' x and y) are lit. The reference is clamped to [0, 1]; a receiver beyond the far side of the bounds
  compares as depth 0 and is shadowed by any occluder above it, which is right, but casters beyond the near side
  are lost: every caster and receiver must be inside the bounds (camera.hpp). The shadow pass's first barrier
  waits for all earlier commands, including the frame-start timestamp, and holds the pass's vertex stages as well
  as its depth tests, so the `shadow` GPU time covers the whole pass (CodeRabbit, PR #29).
- **Scope:** only the sun's direct light is shadowed; ambient (IBL) is not (no ambient occlusion yet). The glass
  marble's lighter, tinted shadow comes with the glass shader (Step 6).
- **Engine changes:** `GraphicsPipelineDesc` gains depth bias and allows no fragment shader; `SamplerDesc` gains
  compare and border color; `record_mesh_draws()` takes the shadow map (binding 3 of the lit set).
- **Cost (780M, 1280×720, Debug, uncapped):** shadow pass 0.12 ms (~62k triangles); scene pass 0.339 → 0.385 ms
  for the 16 taps.

### A-041 · 2026-12-10 · Bevelled pieces as sphere-swept convex prisms
- **What:** `procgen::rounded_prism(profile, depth, radius, segments)` (`kiln/procgen/rounded_prism.hpp`) sweeps a
  convex, counter-clockwise 2D profile along Z and rounds every edge and corner by `radius`: the Minkowski sum of the
  prism shrunk by `radius` with a sphere. `bevelled_box()` (rectangle profile) and `ramp()` (quadrilateral profile,
  turned a quarter turn about Y so it rises towards -Z) wrap it. Step 6 plan: PLAN.md "Design decisions for Step 6".
- **Why one generator:** faces, edge cylinders and corner sphere patches all follow from one formula (surface point =
  core point + radius × unit normal), so the box, the ramp and any later convex piece share the code and the tests.
  The shape is exactly what Jolt simulates for a box or convex hull with that *convex radius* (Step 8), so render and
  collision geometry agree.
- **Mesh layout:** rings of columns around the shrunken outline, from the -Z pole to the +Z pole; a corner's arc has
  ceil(segments × angle / 90°) steps, so no step turns more than 90° / segments. At the poles a corner's columns
  collapse into one vertex and their quads into triangles (zero-area triangles are dropped); the caps are fans over
  the pole outlines. Vertices are shared, so normals are continuous (flat on faces). The first column is repeated at
  the end, so u (distance around the outline) doesn't wrap inside a triangle; v is the distance along the surface
  between the caps. Per-face UVs would need split vertices, i.e. hard normals, which is what the bevel avoids; the
  wood shader (Step 6.2) works from object-space position instead.
- **Ramp lip:** rounding an acute edge pulls it back from the sharp tip by r (1 / sin(θ/2) − 1), ~6.7 r for a 15°
  slope, so a sharp wedge would not meet the floor. The ramp keeps a vertical lip of `low_height` (≥ 2 r) at its low
  end instead, matching a plank's thickness.
- **Preconditions** (strictly convex CCW profile, radius small enough that no edge vanishes, depth ≥ 2 r) are
  programmer errors and asserted; `segments` is clamped to 1..16.
- **Cost:** a 1.5 cm-bevelled plank with 3 segments is 110 vertices / 204 triangles (a plain box: 24 / 12).

### A-042 · 2026-12-11 · Material pipelines, shared lighting and the clear coat
- **What:** a material is a fragment shader that runs on the shared vertex shader (`mesh.vert`), pipeline layout and
  lighting descriptor set. `Renderer::add_material(MaterialDesc)` builds its two pipelines (counter-clockwise and
  mirrored front faces) at load time and returns an index; `MeshDraw::material` / `MeshRenderer::material` select it,
  material 0 being `lit.frag`. `record_mesh_draws()` binds a pipeline only when it changes. `MeshDraw::params` is a
  `vec4` push constant for per-draw material data, and `mesh.vert` also outputs the object-space position.
- **Shared lighting:** the sun (GGX, PCF shadow) and image-based ambient light moved from `lit.frag` into
  `lighting.glsl` (`shade_surface(Material, ClearCoat, position, normal)`), so every material is lit the same way
  and the self tests' `lit_reference()` still covers them all.
- **Clear coat** (varnish, lacquer): Filament's model. A dielectric GGX lobe (F0 0.04, own roughness) on top; its
  Fresnel `strength × F_schlick(v·h)` takes that share of the direct light from the base layer. For ambient light the
  coat reflects `strength × (0.04 A + B)` of the prefiltered environment at its roughness (BRDF LUT) and passes the
  rest to the base. Strength 0 equals the uncoated BRDF exactly. `lit_coated.frag` exposes it as a Kiln material.
- **Game shaders:** `kiln_add_shaders(<target> SOURCES ... INCLUDE_DIRS ${KILN_SHADER_INCLUDE_DIR})` lets a game
  shader include Kiln's GLSL. All shaders share one output directory, so names must be unique across Kiln and the game.
- **Why:** game looks (wood, glass) need their own surface code but must not duplicate the lighting; one layout and
  one vertex shader keep pipelines cheap to create (cache hits) and draws compatible.
- **Self tests:** a custom material pipeline (`lit_coated.frag`) draws through the production path and matches the
  CPU clear-coat reference; `lit.frag` still matches `lit_reference()`.

### F-023 · 2026-12-11 · Real-world wood feature sizes vanish at game scale
- **Finding:** with real ring spacing (~6 mm), the grain covered only a narrow stripe along each plank: the rings were
  finer than a pixel at the camera's distance, so `wood.frag`'s anti-shimmer fade turned them into flat color
  everywhere except where the rings run nearly parallel to the face and get wide.
- **Cause:** Taw's pieces are oversized compared with real wood (a 0.5-0.6 m wide plank, a 1 m cube for a marble),
  seen from several metres.
- **Fix:** feature sizes are scaled to the game's world: rings ~2.5 cm apart (40 per metre), fibres 140 per metre
  across and 3 along the grain, ring wobble 3× larger. With that the grain covers whole planks and still fades in the
  distance. The floor's planks also became realistic boards (0.6 m × 3.25 m, staggered joints) instead of
  13 m strips.

### A-043 · 2026-12-11 · Scene color copy and the transparent material pass
- **What:** materials have a pass (`MaterialDesc::pass`): opaque (depth test and write) or transparent (depth test
  only, no blending: the shader writes the final color). `Renderer::capture_scene_color()` ends the scene pass, copies
  the HDR target into `scene_color_` (`vkCmdCopyImage`, same size and format, recreated with the swapchain), moves
  depth to `DEPTH_READ_ONLY_OPTIMAL` and resumes rendering with load ops (depth store op `NONE`). `draw_meshes()`
  draws the opaque materials' draws before a capture and the transparent ones after it, so the game passes the same
  list twice. The lit set grows bindings 4 (scene color, bilinear) and 5 (scene depth, `texelFetch`), declared in
  `scene_inputs.glsl` with helpers (world → screen, reverse-Z depth → view distance); only the transparent pass pushes
  them. The copy and the transparent draws are timed as a GPU pass `transparent` (0 without a capture).
- **Shared code:** `record_scene_color_capture()` (`kiln/render/scene_color.hpp`) records the barriers, copy and
  resumed pass for the renderer and the self tests. `kiln/render/test_support.hpp` makes the self tests' check counter,
  readback and offscreen rendering helpers public, so Taw tests its own shaders through the production pipelines.
- **Synchronization:** the copy waits for the previous frame's sampling of `scene_color_` (write-after-read); the
  depth target's per-frame barrier now also waits for fragment shader reads. The scene pass stores depth (it was
  `DONT_CARE`) because a capture reloads it. Sync validation clean.
- **Why:** refraction needs what lies behind the glass; one full-resolution copy per frame is simple and cheap
  (0.135 ms at 720p, G-007), and keeping depth bound read-only lets glass be depth-tested against, and read, the
  opaque scene in the same pass.
- **Self test:** a transparent material that writes the copy at its own pixel reproduces the opaque image exactly and
  reads the opaque depth (near box distance, sky); transparent markers show the depth test without depth writes.

### F-024 · 2026-12-11 · Schlick's Fresnel doesn't vanish for matched indices; thin vanes alias in a coarse march
- **Schlick:** with F0 = 0 (IOR 1) Schlick still gives (1 - cos θ)⁵ at grazing angles, so an "invisible" IOR 1 sphere
  showed a bright rim (self test: 0.5 error on the rim pixels). `glass.frag` uses the exact unpolarized dielectric
  Fresnel (Walter et al. 2007) instead: 0 at every angle for IOR 1, 0.04 at normal incidence for 1.5, a few more ALU
  ops. The opaque BRDF keeps Schlick (F0 ≥ 0.04 there, where it is accurate).
- **March aliasing:** with 24 steps a step (up to 0.083 object units) was longer than a vane is thick (0.05-0.14 at
  first), so per-pixel jitter turned the vanes into visible speckle. 48 steps (≤ 0.042) and soft vane edges fixed it.

### F-025 · 2026-12-11 · Glass rim and blurry vanes: environment fallbacks and soft edges (refines G-007)
- **Finding:** the marble showed a thick grey outline, and its swirl looked blurry where a vane faced the camera.
- **Causes:** (1) The rim is mostly reflection (Fresnel → 1 at grazing angles), and reflections read only the
  environment cube, whose lower half is a dull procedural ground, not the wood floor. (2) Refracted rays near the rim
  failed G-007's occlusion test (a scene surface nearer than the marble's front), which also rejected valid floor
  hits close to the marble, and fell back to the same environment. (3) Vane boundaries faded over 0.1-0.3 of the
  radius (reach and pole fades, soft side profile): seen face-on, a vane's outline is exactly those fades.
- **Fix:** one `trace_scene(origin, direction, start)` for both reflection and refraction: project the ray point,
  correct its length three times against the scene depth there, and use the copy only if the ray then lies at that
  depth (within 10%); otherwise (off screen, sky, hidden behind nearer geometry) the environment. Reflections start
  one radius along the ray, so rays turning towards the camera (the lower rim mirroring the floor in front) converge.
  Vane edges: reach fade 0.03, pole fade 0.72-0.8 of the height, side profile over half the thickness; 48 steps keep
  edge-on vanes clean. Self tests unchanged and passing (IOR 1 still exactly invisible); checked visually by the user.

### A-044 · 2026-12-11 · Sun occluders: glass spheres shade the sun analytically, with a sun transmittance map
**Decision:** transparent spheres stay out of the shadow map (`MeshDraw::casts_shadow = false`, also on
`MeshRenderer`) and are passed in `FrameData` as up to `kMaxSunOccluders` (4) `SunOccluder`s (centre, radius,
transmittance per diameter, IOR, `max_focus`; count in `shadow.y`). `lighting.glsl`'s `sun_occlusion()` multiplies
the sun in `shade_surface()` by the light each sphere lets through to the receiver point, per channel:
- direct light outside the sphere's disc, with a penumbra as wide as the sun disc at the sphere's distance d;
- refracted light through a **paraxial ball lens** (focal length f = nR / (2(n − 1)) from the centre): light that
  entered at impact parameter b lands at ρ = bRm, m = |1 − d/f|, spread over m² the area, so a receiver at ρ gets
  T(ρ/(Rm)) / m² with T = (1 − F)² × tint^(chord/diameter) (exact Fresnel, `fresnel_dielectric()` now in brdf.glsl).
  The sun disc floors m at its angular radius × d / R (and blurs the spot's edge), so the focus stays finite;
  `max_focus` can floor it further.
- times the **sun transmittance map** where that light entered the sphere (lateral offset / signed m, so the pattern
  is shrunk and, past the focus, flipped as a lens projects it). The map is owned by `ShadowMap` (RGBA8, default half
  the shadow map's size, same sun view), cleared to white after the depth pass, and multiplied by materials'
  optional `sun_transmittance_shader` (drawn from the sun through `sun_mesh.vert`, no culling, multiply blend) for
  draws that don't cast a shadow. Lit set binding 4 is the map; scene color and depth moved to 5 and 6 (A-043).
  `GraphicsPipelineDesc::blend` (none, premultiplied alpha, multiply) replaces `alpha_blend`. `discard` needs
  `shaderDemoteToHelperInvocation` (glslc targets Vulkan 1.3; the feature is required by 1.3), now enabled.
- Taw: `glass_shadow.frag` marches the straight sun ray through the ball (48 steps, the interior shared with
  glass.frag in `marble_look.glsl`): vanes pass their own color, the core scatters light away; the glass tint stays
  with the occluder. The marble caps its focus at 1.5 (`kMarbleShadowFocus`).
**Why:** a shadow map stores one depth, so glass would cast a solid disc; an analytic sphere is exact for the shape
the game has, costs a few ALU per pixel, and gives a ball lens's look (a dark rim, a tinted, focused centre). The
first version (no map, uncapped focus) was physically right but looked disconnected from the marble (user review):
at the game's sun angle the floor lies near the ball's focus, ~90× as bright, a saturated spot no pattern survives.
The map carries the swirl into the shadow, and the cap spreads it over most of the shadow so it stays readable.
**Limits:** paraxial, so approximate towards the rim; the map's ray through the ball is straight, not refracted;
the map is shared, so where occluders overlap as seen from the sun their contents filter each other's light (PLAN
Later: per-occluder layers);
glass doesn't shadow itself or other glass; light reflected off the ball isn't added; only `shade_surface()` users
receive it (the glass shader's own sun highlight doesn't).
**Measured** (Debug, 1280×720, uncapped, clock not pinned): shadow pass 0.165 ms (marble in the shadow map) → 0.144
(analytic only) → 0.191 ms (with the 1024² transmittance map: clear plus the marble's march); scene pass ~1.02 ms,
unchanged within noise.
**Tests:** `test_sun_occluders`: a glass sphere above a lit face; every pixel matches the CPU mirror
(`sun_occlusion_reference()` in `lit_reference()`). IOR 1 gives the tint inside the disc and full sun outside; IOR 1.5
at m = 0.5 a centre of (1 − F0)² / m² = 3.61 and a dark ring; a pattern material (`sun_transmittance_test.frag`, its
-X half tinted) projects flipped (right of the axis tinted 0.251 against 0.25, left clear); `max_focus` 1.5 caps the
centre at 0.9216 × 1.5. The shadow map test checks that a draw with `casts_shadow = false` stays out of the map.

**Tuned after review (2026-12-11):** with `max_focus` 1.5 the shadow was too light and its sharp pattern looked
wrong; photos of real ribboned marbles show a diffuse dark shadow around a brighter spot in the ribbons' blended
colour. So the spot's pattern is blended towards the map's average over the disc (7 taps) as m shrinks (near the
focus each spot point gets light from the whole disc), `SunOccluder::softness` widens the shadow's and the spot's
edges beyond the sun disc's (the light's real spread, sky and bounce, isn't modelled otherwise), and the marble uses
`max_focus` 5 and softness 0.25.
Then (same review): the softness made the marble's outline blurrier than every other shadow's, so the marble uses
softness 0 (the sun disc's ~2.6 cm blur, close to PCF's ~2.2 cm); the parameter stays for softer light setups.Last (same review): the spot read as a magnifying glass's and the ribbons' colour was faint, so the marble uses
`max_focus` 2.5 (a spot over ~60% of the shadow at ~2.3× the sun), and glass_shadow.frag makes its ribbons 3× as
dense and passes their colour cubed: spread over the shadow, true-to-density ribbons barely tinted it.

**Revised (2026-12-11, same review, supersedes the paraxial lens above):** the user found the spot too large, too
sharp and too much like a magnifying glass's, and asked for realism. A real glass sphere has strong spherical
aberration (rim rays focus far nearer than central ones), which the paraxial model can't show: it gave a uniform
disc that `max_focus` and the disc averaging only patched. `sun_occlusion()` now traces the refracted light: 48 rings
of impact parameter b are followed exactly (refraction in, the chord, refraction out: `sphere_landing()`) to where
they cross the receiver's plane, and each ring's light, (1 − F)² × tint^chord × the transmittance map where it
entered, is spread over its landing ring blurred by a 2D Gaussian of the sun disc's width (or the softness, or the
rings' spacing where wider; the exact ring-blur density uses the scaled Bessel I0). Light is conserved per ring, and
the look follows from the physics: a dark shadow with a small bright core and a soft halo, flecked with the ribbons'
colours where rays carry them. `max_focus`, the averaging and the shadow pass's denser, saturated ribbons are gone;
the marble uses softness 0. Only receivers within 3 R of the axis trace (48 rings each). Debug, uncapped: scene pass
~1.02 → ~1.10 ms, shadow pass 0.193 ms. Tests: IOR 1 tint at the centre (1%), IOR 1.5 core 3.2× and a dimmer ring,
the half-tinted pattern carried to the far side; GPU/CPU compared except where a ring enters within two texels of
the pattern's edge (the map filters it).


**Review fix (2026-12-11):** CodeRabbit found that clear glass of index 1 with softness darkened its rim (~0.5 of the
sun at ρ = R): the direct light's smoothstep and the refracted rings' Gaussians didn't blur alike. The direct light is
now 1 minus the disc's coverage, summed from the same rings unbent, so the two are complementary. Two findings came
with it: the Gaussian width of a disc of radius r seen across its edge is r/2, not r (the old edge was twice as soft
as the sun makes it); and with that width the 48 rings' sum overshoots 1 near the axis by up to 1.5% (sampling), so
both terms are divided by the coverage where it exceeds 1. Clear glass now passes 1 within 2e-4, a tint is exact
within 0.1%. New self test: IOR 1, clear, softness 0.25 passes all the sun, the rim included.

**Review fix (2026-12-11):** two more CodeRabbit findings. Receivers far behind a sphere (d ≈ 6 R) get rim light out
to the trace's 3 R extent, so stopping there left a hard circle (~2% step); the occluder's effect now fades out
between 2.5 R and 3 R. And the direction off the axis for a receiver on it crossed l with (1, 1, 1), zero for a sun
along that diagonal; it now crosses with Y, or X when l is near vertical.

**Review fix (2026-12-11, second round):** three more CodeRabbit findings on the traced model, each with a fix in
lighting.glsl and the CPU mirror:
- A receiver beside the ball (its plane cutting the sphere before rim rings exit) lost the rejected rings' light
  while the direct term still subtracted their coverage: clear IOR-1 glass with softness 1 gave 0.61 of the sun.
  Such rings now land unbent (b), so the two terms stay complementary (self test: 1.000).
- A rejected ring's sentinel landing went into the next ring's spacing, giving it an enormous width (its light
  lost). Spacing now comes from the previous valid ring only; a ring after a gap gets the blur floor.
- One map lookup per ring was wrong near the axis, where a blurred ring's light reaches the receiver from all
  around it: the tint jumped from 0.76 to 1.00 (green/red of the test pattern) across the axis. The receiver gets
  the ring's light weighted exp(κ cos φ), κ = ρ r / w² (the Bessel argument); for κ < 32, `ring_transmittance()`
  averages 8 lookups around the ring with those weights, beyond it one (the pattern stays sharp). Self test: both
  sides of the axis converge (0.9514 and 0.9519).

### A-045 · 2026-12-11 · toml++ for level files
**Decision:** Level files are TOML, parsed with toml++ v3.5.1 (header-only, MIT), fetched like the other
dependencies (`SYSTEM`, pinned tag; its tests and examples only build as the top-level project). Only
`game/src/level.cpp` includes it. The `taw` target defines `TOML_EXCEPTIONS=0` (parse errors come back as a
`toml::parse_result`, matching our no-exceptions rule) and `TOML_ENABLE_FORMATTERS=0` (we never write TOML).
**Why:** Levels are edited by hand, so the format needs comments and readable nesting: TOML has both and maps
directly onto arrays of pieces (`[[platform]]`). JSON has no comments; a custom format would be a parser to write,
test and document. toml++ reports the line and column of every key and value, which the loader uses for its
error messages (G-008).
**Rejected:** nlohmann/json and glaze (JSON: no comments), our own line format (reinventing a parser).

### A-046 · 2026-12-11 · Level geometry: one merged mesh, collision shapes from the same numbers
**Decision:** `taw::build_level()` generates every piece with the bevelled generators (A-041), paints it for
wood.frag (`paint_wood()`: species, grain axis and a plank seed per vertex, each piece the next seed) and merges it
into one `MeshData` in level space with Kiln's new `procgen::append(dst, src, transform)` (positions by the matrix,
normals by its inverse transpose, winding flipped for mirroring transforms). The level is one entity and one draw.
Next to the mesh it returns one `CollisionShape` per platform, ramp and block (box or ramp, centre, rotation, sharp
extents, convex radius = bevel), plus each shape's rendered vertex bounds, which the self test compares with the
sharp shape. A platform's planks (0.5 m wide, rows of planks up to 3 m long with joints staggered by thirds, as on
the test floor) and a ramp's planks are several render pieces but one collision shape. The goal is a 6 mm walnut
pad on the surface with no collision (a placeholder look; Step 9 makes it a trigger).
Plank cuts are whole thirds of a plank (the last one ends exactly at the platform's end), so float residue can't
leave a sliver thinner than the bevel. The loader caps a level at 1000 planks and blocks, counted before any
geometry is generated, so an oversized level fails with a message instead of exhausting memory before the mesh
pool (1 Mi indices) could reject it.
Level files are copied next to the executable at build time (`<build>/levels/`, like shaders); the lighting test
scene moved behind `--test-scene`. The shadow map covers the level's bounds plus 1 m.
**Why:** one draw call and one upload for all static geometry (PLAN: merge static geometry); wood.frag already works
in object space with per-vertex plank seeds, so merged pieces keep distinct grain without per-draw data. Generating
collision from the same numbers keeps render and physics geometry in agreement by construction.
**Measured:** level 1 is 5188 vertices, 9456 triangles, 4 collision shapes, 3.0 × 2.1 × 16.5 m. The shadow bounds'
radius is 9.8 m (test scene: 9 m), so the 2048² map's texels are ~0.96 cm (0.88 cm): no change to the shadow map was
needed yet (PLAN Step 7); longer levels will need fitted bounds or a larger map.

### A-047 · 2026-12-11 · Keyboard fly camera
**Decision:** `kiln::FlyCamera` is a yaw/pitch camera (no roll; pitch clamped short of ±90° so the view never flips)
updated once per simulation tick from axis values (`FlyInput`: move right/up/forward, turn, look, fast). Forward
follows the view, strafing stays horizontal, up is world up; diagonals are normalized. It keeps the previous tick's
pose and `interpolated(alpha)` blends the two like scene transforms, so it is smooth at any frame rate. Yaw isn't
wrapped, so the blend never takes the long way round. Taw maps keys in its ActionMap: `F` toggles, `WASD` move,
`Q`/`E` down/up, the arrow keys turn (they don't roll the marble while flying), `Shift` is 4× faster (4 m/s base).
Toggling on starts at the follow camera's pose, so the view doesn't jump.
**Why:** a debug aid to inspect levels from any angle (PLAN 7.2) while keeping keyboard-only controls (G-003's
control decision); the generic part sits in Kiln, the bindings in the game.

### F-026 · 2026-12-11 · Straight edge in the glass shadow beside the ball (refines A-044)
**Finding:** On level 1 the marble's shadow ended in a straight edge next to the ball, where the floor runs into it
(reported by the user). The cause was `sphere_landing()`: where a receiver's plane cuts the sphere before a ring of
sunlight leaves the glass, the ring was placed unbent (at b), as if its light reached the receiver straight. Just past
the plane of the ring's exit, it was traced properly and landed near the axis, so the light at a receiver beside the
ball jumped from lit to dark across a plane perpendicular to the sun about one radius behind the centre. Where that
plane meets the floor it drew a straight line. Plank joints, the marble's ribbons and the `d <= 0` skip were ruled
out first (screenshots with the marble moved, two seeds, the skip disabled).
**Fix:** a ring still inside the glass at the receiver's plane is placed where its refracted ray is there,
b - tan(θi - θt) (cos θi + d), which equals its exit point at the exit plane, so it moves on continuously into its
landing. With n = 1 that is b, so the IOR 1 checks (direct + transmitted light = 1 beside the ball) still hold.
A new self test walks a receiver 0.8 R off the axis from 0.65 R to 1.3 R behind the centre (IOR 1.5): the largest
change between neighbouring receivers 1.6 mm apart is 0.0006 (it was 0.85 with the old placement). A GPU/CPU comparison
with the lit face 0.8 R behind the centre (cutting the ball) runs the shader's in-glass branch: worst difference
0.46% (216% with the old shader).

### A-048 · 2026-12-11 · `kiln::physics`: a thin Jolt wrapper, single-threaded, one static body per level
**Decision:** Physics lives in `kiln/include/kiln/physics/physics.hpp`, with Jolt included only by
`kiln/src/physics/*.cpp` (pimpl), so the public API is GLM types and a `BodyId` handle. `physics::Runtime` (one
RAII object, declared first in `main.cpp`) installs Jolt's allocation, trace and assert hooks and owns its factory and
registered types. `physics::World` owns a `PhysicsSystem` with two object layers (static, moving; static never collides
with static) and one broadphase layer each, a preallocated 1 MiB `TempAllocatorImplWithMallocFallback` (a step that
needs more takes it from the heap, which the allocation tracker reports, instead of aborting), fixed body/pair/contact limits
from `WorldConfig`, and a `JobSystemSingleThreaded`. `add_static_body()` makes one immovable body from boxes, spheres
and rounded convex hulls (a `StaticCompoundShape` when there are two or more), so a level's pieces are one body and
the marble's enhanced internal edge removal smooths the seams between them. `add_dynamic_sphere()` creates a sphere with
continuous collision (`LinearCast`) and Jolt's angular speed cap raised (its default 15π rad/s would limit a rolling
ball's speed). `step(dt)` runs one collision step; queries are `cast_ray()` (flat faces) and `collide_sphere()`
(rounded edges, see F-027). `procgen::ramp_corners()` gives the ramp's sharp hull, from the same numbers as `ramp()`.
Jolt's asserts are on in Debug builds (`USE_ASSERTS`), reported like `KILN_ASSERT`.
**Why:** PLAN Step 8. A thread pool would cost more in wake-ups than one sphere's step (measured: 1.5 µs per step in
Release, 39 µs in Debug with sanitizers, for a sphere rolling on a box); it's a one-line change if the body count
grows. Keeping Jolt out of public headers keeps build times down (AGENTS.md).
**Tests** (`kiln/src/physics/self_test.cpp`, run by `--self-test`): a dropped glass sphere's mass is density × volume,
it bounces 0.106 m from a 1 m drop (restitution 0.3 predicts 0.09 m) and rests at exactly its radius (0.5000 m); on a
10° slope it accelerates at 1.2178 m/s² against 5/7 g sin θ = 1.2168 and spins at v / r (rolling without slipping);
rounded box and ramp collision surfaces match the rounded shape within 0.01 mm and the rendered meshes within their
chord error (≤ 0.05 mm), including the ramp's acute high edge; a 200 m/s sphere stops on a 2 cm plank with continuous
collision and passes through without it; 1000 steps make zero heap allocations (Release).

### F-027 · 2026-12-11 · Jolt caps convex radii at 5 cm, and its casts see rounded shapes sharp
**Finding:** Jolt clamps every convex radius to `cDefaultConvexRadius` (0.05 m) when it builds the support function
used for contacts (`ScaleHelpers::ScaleConvexRadius`), without an error: a box given 0.1 m collides as if rounded by
0.05 m, up to 37 mm outside the rendered corner. Separately, ray casts and shape casts (`CastRay`, `CastShape`) use the
sharp shape (`IncludeConvexRadius` support), so they can't check rounded edges; contact queries (`CollideShape`) and
the simulation use the rounded shape.
**Consequence:** `add_static_body()` rejects convex radii above `physics::kMaxConvexRadius` (static-asserted equal to
Jolt's constant) so render and collision can't silently disagree; our bevels are 1.5 cm (planks) and 3 cm (blocks).
`World::collide_sphere()` exposes contact queries for tests and gameplay that need the rounded surface.
**Also:** `ConvexHullShapeSettings` treats the radius as a maximum and lowers it where shrinking the hull moves a corner
more than `mMaxErrorConvexRadius` (0.05 m), e.g. a 45° ramp's acute top edge (to ~0.028 m, found by review). Where three
faces meet, as at every corner of procgen's prisms, the shrunk hull is exact and is what `rounded_prism()` renders, so
Kiln lifts that limit and checks the created hull's radius equals the requested one (an error otherwise). A
1 m-rise-over-1 m ramp is in the self tests.

### F-028 · 2026-12-11 · Jolt's broadphase allocates on every step while a body moves; Jolt's small blocks are recycled
**Finding:** With the allocation tracker, Release stepping made exactly one heap allocation per step. gdb (breaking on
`malloc`, since LTO inlines the counting `operator new`) showed `QuadTree::UpdatePrepare` allocating `new NodeID[n]`:
whenever a moving body's bounds grow past its node's, the tree is marked dirty and rebuilt next step, which allocates
and frees a small array. A rolling marble does this every tick, which would break the zero steady-state allocations
rule (AGENTS.md) in the game.
**Fix:** Jolt's `Allocate`/`Free` hooks keep a bounded cache of freed small blocks: power-of-two size classes from
16 B to 16 KiB (the array is 4 bytes per moving body, so up to 4096 moving bodies), up to 32 blocks each, behind a
mutex (uncontended; ready for a thread pool). A 16-byte header holds the
block's class, since `Free` isn't given the size. Larger blocks and blocks beyond a full class go back to the heap;
`Runtime`'s destructor drains the cache. 1000 steps now make 0 allocations, and so do steps with 300 moving spheres
(past the first version's 1 KiB limit, found by review). Blocks still come from `operator new`, so
the tracker counts them when first allocated and ASan/LSan cover them.

### F-029 · 2026-12-11 · Jolt turns LTO on by itself, which broke the GCC Release link
**Finding:** The `build (gcc release)` CI job failed to link with undefined `JPH::` symbols once Kiln called into Jolt
(until Step 8.1 only Jolt's version macros were used). Kiln's `check_ipo_supported()` fails for GCC with lld (lld
can't read GCC's LTO objects), so Kiln and the other dependencies build without LTO there; but Jolt runs its own check
and its `INTERPROCEDURAL_OPTIMIZATION` option (default on) enabled `-flto` for Jolt alone, leaving an archive of GCC
LTO bytecode that lld couldn't resolve.
**Fix:** `cmake/KilnDependencies.cmake` sets Jolt's `INTERPROCEDURAL_OPTIMIZATION` to Kiln's `KILN_IPO_SUPPORTED`, so
Jolt uses LTO exactly when the rest of the build does (clang: on, GCC + lld: off). Checked with a local GCC Release
build: it links and the physics self tests pass.

### F-030 · 2026-12-11 · GCC omits the allocation of an unescaping new-expression; the heap tracking test calls operator new
**Finding:** In a GCC Release build, the self test "operator new calls are counted" failed: its
`std::make_unique<std::vector<int>>(1000)`, created and destroyed in one scope, made no counted allocation. Since C++14
([expr.new]) an implementation may omit or merge the allocations of new-expressions, and GCC does when the memory never
escapes; clang didn't here. The tracker itself works (the physics self test counts Jolt's allocations in the same
build). CI's GCC job only builds, so this wasn't caught there.
**Fix:** the test stores its pointers through `volatile` globals, which makes the allocations observable, so they can't
be omitted. (Calling `::operator new`/`delete` directly would work too, but CodeQL follows the call into our replacement
`operator new`, sees `malloc`, and reports a malloc/delete mismatch.)

### A-049 · 2026-12-11 · CI runs the Release self tests for clang and GCC
**Decision:** The `build (clang release)` and `build (gcc release)` jobs run `taw --self-test` after building, on Mesa's
lavapipe with SDL's offscreen driver (as the runtime job does). Job names are unchanged, so the required checks stay
the same.
**Why:** Release-only behaviour was only tested locally, on clang: allocation tracking (off in Debug with sanitizers)
and compiler-specific optimizations. F-030 (GCC omitting a test's allocation) slipped through because the GCC job only
built. The Debug self tests keep running in the runtime job with sanitizers and validation.

### F-031 · 2026-12-11 · Jolt: activating an awake body resets its sleep timer
**Finding:** `BodyInterface::AddForce()`/`AddTorque()` with `EActivation::Activate` call `ActivateBodies()`, which calls
`ResetSleepTimer()` on every non-static body passed in, awake or not (`BodyManager.cpp`). A body that gets a small force
every few steps therefore never falls asleep. It showed up with G-012's rolling resistance: a stopped marble crept at
4 mm/s, its rolling speed hovering around the 0.01 rad/s threshold below which no resistance torque is applied, and each
torque restarted Jolt's 0.5 s sleep countdown, so it stayed awake indefinitely. **Fix:** `World::add_force()` and
`add_torque()` pass `Activate` only when the body is asleep (`DontActivate` otherwise), so a sleeping body is still
woken but an awake one's timer keeps running. The marble now falls asleep after stopping (self test).

### A-050 · 2026-12-11 · `kiln::FollowCamera`: a critically damped spring, solved exactly per tick
**Decision:** The follow camera is a generic Kiln type (`kiln/render/follow_camera.hpp`): fixed yaw, pitch and
camera-space offset from a focus point that chases the target through a critically damped spring, with its own
stiffness horizontally (10/s in Taw) and vertically (4/s), and a floor height the focus doesn't go below (Taw: the
level's lowest surface, so a fall is watched from above, not chased down). Updated per tick and interpolated per frame
like `FlyCamera` (A-047); a respawn `place()`s it (a cut instead of a sweep across the level).
**Why:** a spring settles as fast as it can without overshooting and smooths sudden moves (a collision, a hop at the
top of a ramp), while exponential smoothing alone jerks when the target starts moving. The spring is solved in closed
form for each tick (x(t) = target + (c1 + c2 t) e^(-ω t), for a target that holds still during the tick) rather than
integrated, so it is stable at any stiffness and the motion is the same at 50 Hz and 240 Hz (self test: 0 m apart after
1 s). The cost is a trailing distance of 2 v / ω for a moving target: 1.2 m at 6 m/s in Taw, which reads as speed
rather than lag; a velocity look-ahead could remove it if playtests want a tighter camera.

### F-032 · 2026-12-11 · SDL copies the window title on every change
**Finding:** `SDL_SetWindowTitle()` frees the old title and `SDL_strdup()`s the new one (and the video backend sends it
to the compositor), unless the text is unchanged, which it checks first. A live timer in the title bar is therefore
one small `malloc` (outside our allocation tracker, which counts `operator new`) up to 10 times a second while a run
is on. **Handling:** `Window::set_title()` no longer builds a `std::string` (a stack buffer instead), and `TawGame`
formats the title into a fixed buffer each tick and calls `set_title()` only when the text changed. SDL's copy is
accepted until the on-screen HUD (PLAN "Later") replaces the title bar display; it never happens while the run is
Ready or Finished, so the steady-state allocation checks in `tools/verify.sh` see none.

### F-033 · 2026-12-12 · A free rolling sphere is not carried by an accelerating platform
**Finding:** the kinematic self tests match rigid-body theory: when the surface under a solid sphere that
rolls without slipping accelerates, the sphere's centre accelerates at only 2/7 of it (the rest goes into
rolling, 2/5 m r² of inertia). From rest, an eased 1.5 m shuttle carries a free sphere 0.43 m; the
sphere rolls 1.07 m back across the platform. On a turntable a free sphere does not fly off: it orbits at
2/7 of the table's spin on a circle (0.863 rad/s measured against 0.857 expected at 3 rad/s).
**Consequence for 10.2b:** the marble would roll off a shuttle unless something resists rolling *relative
to the surface*. The game's release brake and rolling resistance must therefore use the velocity relative
to `point_velocity()` under the marble, and shuttle accelerations must stay within what the brake can hold
(about 1 m/s² plus 0.4/s × v today, so a 3 m shuttle in 2 s, peak 4.5 m/s², is far beyond it). Options
for 10.2b, to decide by playtest: longer, gentler travel; a stronger brake on movers; or a grip term that
damps rolling relative to the surface while no push is given. Recorded here so that tuning starts from the
physics, not from "the marble slides off".

### A-057 · 2026-12-12 · Verification checks are CTest tests through one driver (Track X.1)
**Decision:** The log checks `tools/verify.sh` used to grep for are CTest tests now, registered in
`game/CMakeLists.txt` (`self-test`, `run`, `playground-run`, label `gpu`), each running the game through
`cmake/run_check.cmake` (`cmake -P`, every OS): non-zero exit, sanitizer patterns (`ERROR: AddressSanitizer`,
`ERROR: LeakSanitizer`, `runtime error:`), the required `GPU memory: no leaked allocations` line, the
`Vulkan validation: no errors or warnings` line in Debug, and in Release game runs the zero steady-state
heap-allocation summary (self tests exempt, as before). Run length is `KILN_VERIFY_RUN_SECONDS` (default 5);
the wrappers pass their seconds argument there. `tools/verify.sh` and the new `tools/verify.ps1` are thin
wrappers with the same steps and flags (forced `KILN_SANITIZE`/`KILN_WARNINGS_AS_ERRORS`/
`KILN_TRACK_ALLOCATIONS`, tidy, build, `ctest --preset`), plus `tools/tidy.ps1` as `tidy.sh`'s pair.
`CMakePresets.json` gains matching test presets. `.gitattributes` (`* text=auto eol=lf`) and `.editorconfig`
keep working trees LF on Windows (where `core.autocrlf=true` converted the whole checkout to CRLF).
**Why:** one definition of the checks, run identically on Linux and Windows (`ctest --preset <preset>`),
instead of two scripts re-implementing the greps. Exit codes could not be left to CTest's
`PASS_REGULAR_EXPRESSION` (it ignores them), which is why the driver owns the checks.
**Windows note:** `verify.ps1` sets `SEM_NOGPFAULTERRORBOX` for its children: a CRT abort in a test run
otherwise shows a modal Debug Error dialog and hangs verification on an interactive desktop (seen in the
first Windows ctest run, 2026-12-12; the underlying Jolt assert is an X.2 finding). A clean Windows run
still waits for X.2 (windows presets, clang-cl flags, and the fixes it needs); Linux behaviour is covered
by the `runtime (lavapipe, sanitizers)` CI job, which drives `verify.sh`.

### F-034 · 2026-12-13 · MSVC's monotonic_buffer_resource::release() does not rewind into the initial buffer
**Finding:** On Windows (MSVC STL), `std::pmr::monotonic_buffer_resource::release()` after allocating from the
initial buffer does not return to the buffer start: probing clang-cl/MSVC shows allocations continuing at
offsets 0, 256, 512, 768, then upstream chunks (offset 5152) forever. `FrameArena::reset()` relied on
`release()` rewinding, so on Windows the arena consumed its buffer within a few frames and then allocated
through the counting upstream on the heap every frame (and the self test "the arena reuses its buffer after
reset()" failed). libstdc++ rewinds, which is why Linux never showed it.
**Fix:** `FrameArena::reset()` still calls `release()` (returns upstream blocks) and `upstream_.clear()`, then
destroys and reconstructs the monotonic resource over the same buffer and capacity, guaranteeing the rewind
on every standard library. The self test passes and Release steady-state heap allocations stay zero on
Windows.

### F-035 · 2026-12-13 · alignof(max_align_t) is 8 on Windows; Jolt's allocation hooks need default-new alignment (16)
**Finding:** Kiln's Jolt allocation hooks sized their block header with `alignof(std::max_align_t)`, 8 on
Windows, while `__STDCPP_DEFAULT_NEW_ALIGNMENT__` (and `operator new`'s guarantee) is 16. Jolt sees the
default alignment as 16 and therefore assumes plain `Allocate()` results are 16-byte aligned — its
`LockFreeHashMap` stores 16-byte-aligned bucket arrays and asserts `IsAligned(start, 16)` in `Clear()`. With
an 8-byte header every payload sat at offset 8, tripping that assert (a CRT abort dialog in Debug) on the
first Windows runs. (`malloc(64)` itself is 16-aligned on Windows; only our header offset was wrong.)
**Fix:** `kHeaderBytes` and the aligned-alloc floor in `physics.cpp` use
`__STDCPP_DEFAULT_NEW_ALIGNMENT__` instead of `alignof(std::max_align_t)`. Payloads are 16-aligned on both
systems; Linux behaviour is unchanged in alignment terms (its default new alignment is also 16).

### F-036 · 2026-12-13 · Stale implicit-layer registry entries make the Windows Vulkan loader log errors our validation check counts
**Finding:** The Windows Vulkan loader enumerates every layer manifest registered under
`HKLM\SOFTWARE\Khronos\Vulkan\ImplicitLayers`/`ExplicitLayers` on each instance creation — including
unrelated overlays (Steam, Epic, Rockstar). Two stale values on this machine pointed at deleted files
(Epic Online Services overlay, Rockstar Social Club), so every run logged two
`loader_get_json: Failed to open JSON file …` errors, which Kiln's validation summary counts, failing the
Debug ctest check for reasons unrelated to our code. `VK_LOADER_LAYERS_DISABLE` does not help: the loader
reads those manifests before name filtering (probed with `*` and `implicit`).
**Fix (machine state, not code):** delete the stale registry values (they are leftovers of uninstalled
overlays; Steam's entries remain and are fine because their files exist). After that, Windows Debug runs are
validation-clean. CI runners are unaffected (no such entries).

### F-037 · 2026-12-13 · Windows clang-tidy flags exception escape in log::vwrite and main (MSVC STL throwing paths)
**Finding:** The first full Windows `tools/verify.ps1` run failed clang-tidy with two
`bugprone-exception-escape` errors that Linux tidy does not report: `kiln::log::detail::vwrite` (noexcept) and
`main`. Through the MSVC STL headers the analyzer can see throwing paths Linux's do not expose the same way.
Both were real, if minor: `vwrite`'s catch handler assigned to a `std::string` (which can throw again, out
of a noexcept function), and `main` let allocation failures from STL calls escape as std::terminate.
**Fix:** `vwrite` writes its fallback literal directly with `fwrite` from the catch handler (no string
operations), and `main` became a function-try-block whose catch-all logs and returns 1. Linux tidy/builds are
unaffected (the same code paths compile there; CI's tidy job re-checks). Lesson: run tidy on Windows too;
`tools/tidy.ps1` exists for that.

### F-038 · 2026-12-13 · lld-link's full PDB merge over LTO objects does not finish in reasonable time
**Finding:** The first `windows-profile` build (Release + LTO + Tracy + `/Zi` + `/DEBUG`) compiled everything
and then spent over 800 CPU-seconds in `lld-link` without finishing the link; it was killed. The Release
build (LTO, no `/DEBUG`) links in minutes, so the full PDB generation over LTO objects is the problem.
`/DEBUG:FASTLINK` is unsupported in lld-link (falls back to full, probed).
**Fix:** the Windows profile keeps `/Zi` (CodeView in the objects) but drops `/DEBUG` at link. Consequence:
no PDB is produced by default, so Tracy on Windows gets no symbols from the profile build unless linked
manually with `/DEBUG`. Linux profile builds keep `-g` (no PDB merge there).

### F-039 · 2026-12-13 · Windows CI caching/extraction: ccache rejects clang-cl `-clang:` options; sccache cannot cache MSVC PCH; inbox tar refuses LLVM's zstd frame
**Finding (measured on the Windows dev PC with pinned ccache 4.14.4 / sccache 0.21.0, then confirmed in CI):**
- **ccache + clang-cl is unusable for our build:** 449/449 compile calls uncacheable. CMake generates
  `-clang:-std=c++23` and `-clang:-MD/-MT/-MF` depfile options for the MSVC front end, and ccache logs
  "Compiler option -clang:-std=c++23 is unsupported" and executes the real compiler uncached (by design
  since 4.14.1). Without those options ccache caches fine (direct hit on the second identical compile).
- **sccache handles `-clang:`** (0 non-cacheable on a minimal pair) **but not MSVC-style PCH:** with PCH
  on, 395 dep TUs went non-cacheable for `/Fp` (3 more `/Yc`), leaving only our own 51 non-PCH TUs
  cacheable — the F-013 problem in MSVC form. With `-DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON` the whole
  build is cacheable, and a same-build-path warm rebuild measured **100% hits** (316/316 cacheable
  calls; build 14 s vs 42 s cold, 16 cores, self-tests passing from the cached build). Using a different
  build directory defeats the hashing entirely (~3% hits) — CI's fixed preset paths avoid that.
- **Inbox bsdtar cannot extract LLVM 23.1.7's `tar.zst`:** "Zstd decompression failed: Frame requires
  too much memory for decoding" (reproduced identically locally and on the runner). 7-Zip (present on
  the runner image) extracts it in two passes (`.tar.zst` → `.tar` → tree; ~4.3 GB) and the resulting
  `clang-cl` runs. The X.4 job uses 7z with the reason in a workflow comment.
- Process note: the first CI attempt also caught a transcription typo in a workflow SHA256 pin (65 hex
  chars). The hash check did its job; pin strings are now also verified programmatically (length +
  digest comparison) before pushing, not by eye.

### F-040 · 2026-12-13 · A job-level `if` skips a matrix job before it expands: required checks never report
The docs-only gate (A-060) put `if: needs.changes.outputs.code == 'true'` on every gated job. For the two
matrix jobs (`build`, `build-windows`) GitHub evaluates a job-level `if` before expanding the matrix, so a
skipped run reports one check per job under the unexpanded name `build (${{ matrix.name }})`. The required
checks `build (clang debug)`, `build (clang release)`, `build (gcc release)`, `build (windows debug)` and
`build (windows release)` never report, so a docs-only PR stays blocked. Found on PR #62, the first
docs-only PR after the gate landed; non-matrix jobs (`clang-tidy`, `runtime`, the CodeQL jobs) skip under
their real names and pass, as A-060 says. This corrects A-060's "skipped required checks pass", which
holds only for non-matrix jobs.
**Fix:** the matrix jobs keep only `!cancelled()` at job level, so the matrix expands and every entry
reports under its own name. The gate moves to a job-level `RUN_CODE` env and each step's `if`. A docs-only
run then starts the runner, skips every step, and passes. Cost per docs-only PR: runner start-up (and the
Arch container pull on Linux), no build. Skipped cache steps run no post-step, so the warm caches aren't
overwritten. If `changes` fails, `RUN_CODE` is `true` and everything runs, as before.

### F-041 · 2026-12-13 · Software Vulkan on Windows has no headless surface; lavapipe works through a Win32 window
**Finding (probed locally with pinned builds):** for Track X.5 (Windows runtime checks in CI), the
software drivers divide sharply:
- **Mesa lavapipe on Windows advertises no `VK_EXT_headless_surface`** — checked on both downloadable
  builds (mmozeiko/build-mesa 26.3.2 and pal1000/mesa-dist-win 26.3.1, `vulkaninfo` instance-extension
  lists). SDL's offscreen driver therefore fails surface creation ("VK_EXT_headless_surface extension
  is not enabled"), so the Linux CI recipe (offscreen + lavapipe) cannot be copied to Windows.
- **Microsoft dozen (mmozeiko 26.3.2)** also lacks headless surface and reports Vulkan 1.2 only —
  unusable for Kiln (1.3 required).
- **SwiftShader (jakoch/rasterizers 5.0.0.1)** advertises headless surface and a Vulkan 1.3 device, but
  no `VK_KHR_push_descriptor`, so Kiln's device selection rejects it.
- **The working path is lavapipe + SDL's windows driver:** lavapipe on Windows does advertise
  `VK_KHR_win32_surface`, and `taw --self-test` passes on it locally (6 s, Release), as does the full
  Debug ctest suite through `tools\verify.ps1 -DebugOnly -NoTidy 3` with `VK_DRIVER_FILES` pointed at
  the pinned lavapipe ICD (mmozeiko 26.3.2, SHA256-verified) — in a worktree rehearsal of the CI job.
**Consequence:** the X.5 job (`runtime (windows, lavapipe)`) uses the default SDL windows driver with
`VK_DRIVER_FILES` set, no `SDL_VIDEO_DRIVER=offscreen`. The one unknown only CI can answer is whether
hidden-window creation works in the runner's session; if it does not, X.5 falls back to PLAN's rule
(recorded here, keep the manual Windows run) — the manual rule from A-059 applies until then.
**First CI attempt (2026-12-13):** `SDL_CreateWindow failed: Installed Vulkan doesn't implement the
VK_KHR_surface extension`. Loader diagnostics (`VK_LOADER_DEBUG=all` probe step, removed after) showed
the cause verbatim: *"Loader is running with elevated permissions. Environment variable
VK_DRIVER_FILES will be ignored"* (GitHub's Windows runners execute steps elevated; the loader ignores
env-specified drivers and layers for elevated processes), after which the registry fallback found no
drivers. The lavapipe DLL itself loaded fine. **Fix:** the job also registers the ICD in
`HKLM\SOFTWARE\Khronos\Vulkan\Drivers` (REG_DWORD 0, the elevated-supported discovery path the loader
falls back to); `VK_DRIVER_FILES` stays for non-elevated parity.
### F-042 · 2026-12-13 · GLM swizzle operators are off by default: `.yzw` does not compile
**Finding:** Commit `763c88e` (10.2f tuning round 2) read the marble contents colour in the kiln self test's
CPU reference as `frame.occluder_lens[i].yzw`. GLM 1.0 only provides swizzle members when
`GLM_FORCE_SWIZZLE` is defined (the project defines only `GLM_FORCE_DEPTH_ZERO_TO_ONE` and
`GLM_FORCE_RADIANS`), so both uses failed with "no member named 'yzw' in 'glm::vec<4, float>'" under
clang-cl — and the same code cannot compile with Linux clang either. The GLSL `.yzw` in
`lighting.glsl` is unaffected. The same commit also added a nested `std::max` that
`modernize-min-max-use-initializer-list` rejects.
**Fix:** extract the components explicitly (`glm::vec3{lens.y, lens.z, lens.w}`), as elsewhere in the
codebase, and use `std::max({r, g, b})`. `tools\verify.ps1` then passes on Windows (Debug and Release
builds, clang-tidy, ctests). Note: run it under `pwsh` (PowerShell 7); under Windows PowerShell 5.1 a
native command's stderr becomes error records, `Test-NativeOk` sees `$?` false, the build step is
skipped and ctest runs stale executables, so builds are misreported as failing.

### F-043 · 2026-12-13 · SSR cost on the 780M: transparent pass ≈ 0.50 ms (720p) / ≈ 0.85 ms (1920×1142) above baseline
**Finding:** Step 10.2f's deferred GPU-cost measurement, Debug build, uncapped, GPU clocks not pinned, Radeon
780M (RADV, Mesa 26.3.2), laptop. The `transparent` pass covers both scene captures and the reflective draws
(A-062), so a view with pegs can be compared with a no-metal baseline at the same size (one capture — color +
depth — plus the glass draw, and no reflective draws). The difference is a pass difference, not an isolated
march measurement: it also includes the pegs' own shading outside `screen_reflection` and any glass-coverage
difference between the views, so it is an upper bound on march + second capture. At 1280×720: baseline
`transparent` 0.290–0.302 ms (windowed
level 1 samples 0.301/0.296 before a resize, and an 11-sample offscreen repeat of the same view, mean 0.296);
playground fly-camera view of the big peg with the smaller pegs behind it, `transparent` 0.793–0.800 ms over
~29 one-second samples — difference ≈ 0.50 ms, whole-frame GPU avg 2.59 ms. At 1920×1142 (window maximised,
not fullscreen): baseline `transparent` 0.620–0.630 ms (level 1, stable over ~20 samples); regular camera,
marble rolled to the back peg with every peg in view, `transparent` 1.461–1.517 ms stable — difference
≈ 0.85 ms, whole-frame GPU avg 3.97 ms. Neither pair isolates the march + second capture, so neither proves
the 0.3 ms target (stated at 1080p for a screen full of pegs) was missed by those two items alone; the
second capture is another full color+depth copy and the march scales with metal pixels, so peg-dense 1080p
pass totals will exceed either pair here regardless. Caveats: the two views per pair differ (level 1
start vs playground pegs; glass-marble pixels in the baseline, peg coverage in the metal views unquantified),
so the differences are the right order, not a laboratory isolation. Acceptable today — pegs are a small part
of a normal frame and the total stays low — but recorded as a pass difference (an upper bound on march +
second capture), not an isolated cost; the 10.2g probe has its own separate 0.5 ms amortised budget.

### F-044 · 2026-12-14 · Cloud-sea sky cost on the 780M: +0.32 ms (4 octaves) / +0.217 ms (3 octaves) at 720p
**Finding:** scene pass, level 1 start view (mostly sky and deck), 1280×720, Debug build (pass times log at
debug level, as F-043), uncapped, Radeon 780M, laptop, clocks not pinned, same session: 0.520 ms with main's
cube-sampling sky, 0.843 ms with the cloud sea at 4 octaves, 0.737 ms at 3 octaves (means of 8 stable
per-second samples each; 3-octave samples 0.732–0.743). Scaling the 3-octave
delta by pixel count gives ≈ 0.51 ms at 1920×1142, about at the 10.2h target of 0.5 ms (4 octaves ≈ 0.76 ms
would miss it); not measured at that size, since agents can't resize or maximize the window. The sky
draws under every pixel, including those the course covers later; drawing it after the opaque pass with a
depth test would skip covered pixels, if the cost ever matters.

### F-045 · 2026-12-14 · The smooth sky gradient shows 1-level 8-bit banding (no dither before output)
**Finding:** with the sky now a large smooth gradient, a contrast-stretched screenshot shows diagonal
1-level steps across the clear sky; at normal contrast they are barely visible. `tonemap.frag` writes AgX output
to the 8-bit swapchain without dithering. Not caused by 10.2h (the old cube sky had the same gradient); a dither
before quantization fixes it (PLAN Look and lighting, Later).


### F-046 · 2026-12-14 · CI lavapipe does not average textureGrad cube footprints; probe footprint uses explicit taps
**Finding:** PR #81's footprint self test (G-047) passed locally on lavapipe (fast sweep desaturated
(0.244, 0.145, 0.177) against the slow sweep's saturated red) and failed on CI's lavapipe, where the fast
sweep read (0.2019, 0.0680, 0.0510), identical to the slow sweep: `textureGrad` on the probe cube averaged
nothing there, despite `samplerAnisotropy` being a required device feature and the sampler requesting 8x --
so checking anisotropy availability would not have caught it, and an isotropic-LOD fallback keyed on the
reported limit would not have triggered. **Fix:** `probe_reflection()` averages four explicit `textureLod`
taps along the footprint's major gradient at the roughness mip, scaled to cover at least the roughness
blur as before. Same averaging on every driver, including where anisotropy is unavailable or low; the
sampler keeps its anisotropy for each tap's own filtering. Also from the same CI/CodeRabbit round: a
full-distance downward floor exit now reports confidence without the march-distance fade (0 at the full
distance, which zeroed the ground proxy it exists to blend; the proxy's reach fade is the guard), pinned
by a screen-reflection self test.
### G-047 · 2026-12-14 · Rolling sound: a recorded loop whose volume follows speed; synthesis rejected by ear
**Decision:** the marble's rolling sound is a seamless loop of a generated clip (ElevenLabs, "Heavy solid glass
marble rolling on wood", 6 s), with **only its volume** following the marble's speed over the ground; it is silent
in the air and fades out below 0.3 m/s (PLAN Track A). Chosen by the user from rendered WAVs after five rounds of
offline prototypes (scratch code, not kept):
- **Physical modal synthesis** (Hertz contact pulses into modal banks of the peg, wooden box, planks and the glass
  sphere; van den Doel's rolling model): "metallic", "laser / space-theme". Causes found in the spectrograms: sparse
  high-Q modes whose high partials die first (heard as a falling pitch), mode shapes re-weighted as the contact
  moved (a speed-dependent pulsing), and seams added after the contact-patch smoothing (knife-edge knocks). At the
  game's scale the physics is also unhelpful: a 1 m, 1.3 t glass ball has 3–14 ms contacts, so honest sounds are
  thuds below 200 Hz, inaudible on the user's laptop speakers.
- **A noise-and-grain model fitted to a reference recording** (InspectorJ, freesound 429104, CC BY 4.0): matched
  its third-octave levels within 2 dB and its crest factor, yet sounded "like a firecracker" (exponential grain
  sizes put rare large grains in; the crest factor, one peak over the RMS, can't see that). A second fit added
  the reference's 14 Hz rotation wobble and even grains; the user moved on to the generated clip before judging it.
- **The generated clip with pitch, brightness and random read-head crossfades:** "much worse" than the plain clip.
- **The plain loop, three mappings** (volume only; volume and ±4 semitones; volume and rate ∝ speed): the user
  picked volume only.
**Why:** the user judges audio by ear and wants it simple and natural; spectral metrics didn't predict their
verdicts. Later sounds (impacts, goal, movers) start the same way: a clip, minimal live manipulation, 2–3 rendered
variants compared by ear before code.
**Licence:** the clip comes from ElevenLabs' free plan: non-commercial, attribution required. A placeholder,
credited in README.md; it must be replaced (paid-plan regeneration or our own recording) before any release.

### A-078 · 2026-12-14 · Audio module: SDL3 audio stream, atomic gains, voices fixed before start
**Decision:** `kiln/audio` uses SDL3's audio (no new dependency; SDL was picked over GLFW partly for audio, see
the SDL entry). `AudioDevice` owns an `SDL_OpenAudioDeviceStream` stream (mono float at 48 kHz; SDL converts to the
device format) whose callback mixes every voice into a preallocated 1024-sample buffer. The game thread only writes
each voice's target gain (a lock-free `std::atomic<float>`, relaxed); the callback smooths it per sample (one pole,
15 ms) so 240 Hz updates don't zipper. Voices are added while the device is paused and fixed by `start()`, so the
callback never sees the list change and needs no lock. The device's state is heap-pinned (the callback's userdata),
so `AudioDevice` moves freely.
- **Loops are prepared at load** (`prepare_loop`): normalised to an RMS of 0.08, samples beyond 5× that soft-clipped
  with tanh (the clip has one click 23 dB above its RMS at 1.44 s that popped out of the loop), and the last 200 ms
  crossfaded (equal power) into the start.
- **Fails soft:** `SDL_INIT_AUDIO` is initialised by `AudioDevice::open()`, apart from the platform's video init;
  without a device or the clip the game logs a warning and runs silent.
- **Tests without a sound card:** the self test forces SDL's audio backend with an override hint: a nonexistent
  name must fail cleanly, and the `dummy` backend must run the mixing callback. CI therefore exercises the whole
  path without any env var.
- The asset is a 48 kHz mono 16-bit WAV (576 KB, `game/assets/audio/rolling.wav`) loaded with `SDL_LoadWAV`
  (no decoder dependency), copied next to the executable like the level files.

### G-048 · 2026-12-14 · First in-game playtest of the rolling sound: new clip, quieter curve, rate follows speed (amends G-047)
**Finding (user, in game):** the first clip "doesn't fit very well"; the sound "isn't synced to the marble's rolling
speed", "picks up too soon and gets too loud". The mapping explains the last two: the push reaches 3 m/s in under a
second (4 m/s² up to kPushTopSpeed 7 m/s), and the volume was already the clip's full level at 3 m/s and capped at
1.6× from 4.8 m/s, so nearly every roll sounded full; the clip's own tempo never changed with speed.
**Decision:**
- **A new generated clip** (ElevenLabs free plan again, "Heavy glass marble...", 10 s, steady, a body resonance near
  550 Hz). Its loudest ticks are 10× its RMS and belong to the sound, so the game prepares it with the soft-clip limit
  at 12× (untouched) instead of A-078's 5×.
- **Volume over the whole speed range:** 0.7 × (speed / 7 m/s)^1.5, so about 0.04 at 1 m/s (−28 dB), 0.2 at 3 m/s
  (−14 dB) and its maximum only at the push's top speed; the fade below 0.3 m/s stays.
- **Playback rate follows speed** (tempo and pitch together, as the user suggested when the prototypes were judged):
  speed / 4 m/s, clamped to 0.5–1.6×. `LoopVoice` gains a rate (atomic target, the same 15 ms glide, linear
  interpolation). This reverses G-047's "volume only", which was judged on an offline render, not in the game.

### G-049 · 2026-12-14 · Second rolling-sound playtest: much less pitch, later and softer volume (amends G-048)
**Finding (user, in game):** with G-048's mapping there was "too much pitch change, it sounds too synthetic", it "gets
too loud too quick", and "the sound makes it sound much faster than it actually is".
**Decision:** the rate spans 0.85–1.1× (≈ −3 to +1.6 semitones, instead of 0.5–1.6×), linear in speed from rest to
the push's top speed (7 m/s), so the clip only plays at its own tempo near 4.9 m/s and never much faster; the
volume is 0.5 × (speed / 7 m/s)² (0.01 at 1 m/s, 0.09 at 3 m/s, 0.26 at 5 m/s, 0.5 at top speed; was
0.7 × (speed / 7)^1.5).

### A-079 · 2026-12-14 · Impact sounds: detected from the marble's velocity, surface from peg geometry, one-shot voice pool
**Decision (PLAN A.2):**
- **Detection without a contact listener.** Each tick the game compares the marble's velocity before and after the
  physics step, less gravity × dt. Rolling, flying, riding a mover and the push change it by under 0.05 m/s per
  tick; an impact by (1 + restitution) × the closing speed at once (a 2 m/s bump ≈ 2.6 m/s). Above 0.8 m/s it
  knocks, then not again for 80 ms (Jolt can spread one impact over two steps). The velocity before is read after
  any respawn, just before the step, so a respawn never knocks.
- **Surface from geometry:** steel if the marble is against a peg (centre within 5 cm of touching its side, between
  its base and top), else wood. `World::collide_sphere` reports a body, but its deepest contact is often the floor
  the marble rolls on as it hits a peg.
- **Volume** = (impact / 6 m/s)^1.5, capped at 1: ≈ 0.05 at the threshold. Pitch as recorded (G-049).
- **Engine:** `AudioDevice::add_sound()` before start, `play(id, gain)` from the game thread through a 16-slot
  lock-free single-producer queue (`kiln::SpscQueue`, new in core) that the callback drains into `OneShotPlayer`:
  4 sounds at once; a fifth fades out the oldest over 5 ms (two spare voices hold the fading ones); with no free
  voice at all the start is dropped. No locks or allocations on either side.
- **Clips:** the user's two ElevenLabs free-plan clips, leading silence trimmed (0.19 s, 0.07 s: with it every knock
  would lag the hit), tails faded, the steel one raised 6 dB to the wood one's peak (0.53).

### A-080 · 2026-12-14 · Benchmark mode: a level with fixed views, run one-shot by `taw --benchmark`
**Decision (PLAN 10.2i, user request):** performance and visual checks get one repeatable path instead of ad hoc
runs. The 10.2g probe measurement showed why: the probe pass cost 0.60 ms at level 3's start and 1.25 ms at the
playground's peg field with the same settings, and reaching the pegs meant rolling the marble there or flying the
camera by hand, so no two measurements saw the same scene.
- **Scene as a level file** (`game/levels/benchmark.toml`), built only from real pieces, rather than more pieces
  wired into the hard-coded `--test-scene`: it renders and costs what courses do, and new pieces join it with no
  code. The lighting test scene stays for material swatches (sphere rows, brass), with a steel peg field added.
- **Views are data:** `[[view]]` tables (`name`, `camera`, `target`, `marble`) in any level, ignored in normal play.
  A look-at target instead of yaw/pitch angles: easier to write and to check against the layout.
- **The run:** each view is cut to (fly camera placed, marble at rest on its spot, movers and spinners restarted from
  run time 0, probe recaptured), held 4 s, and averaged after a 1 s settle (clock ramp, probe recapture, GPU timings
  still arriving from the previous view). Input is ignored except Quit. One Markdown table at the end in the
  PERF.md format, then exit; uncapped unless `--max-fps` is given. Validation, sanitizers and leak checks apply as
  in any run.
- `--probe-size` / `--probe-interval` set `ReflectionProbeDesc` from the command line, so cadence comparisons need no
  rebuild.
- **Robustness (CodeRabbit on PR #83, several rounds):**
  - GPU times arrive frames after submission, so each frame is begun with a tag (run, view, measured or settling)
    that Kiln hands back with its times (`Renderer::begin_frame(tag)`, `GpuFrameTimes::tag`, generic). A sample
    counts towards the view it was rendered in, only if that frame was past the settle period, and never across a
    restart. After the last view, 4 unmeasured frames collect its last samples; then no further frame is begun.
  - The whole run starts over from view 0 (each view from its run-time-zero setup again, every row at the size the
    report names) when the window is hidden or minimized however briefly (`Window::consume_hidden()`; on Wayland
    only "occluded" is reported, F-048), when the renderer refuses a frame (only rendered frames are counted), on a
    frame longer than 0.5 s (a stall, also while draining) and when the render size changes. So the benchmark
    needs more than 2 fps. Restarts are logged once per burst (a resize drag), with "running again" after 0.5 s.
  - A run stopped before its report (Quit, window closed, `--run-for`, a renderer failure) exits 1 with an error,
    so a script never takes it for a finished run.
  - The marble is put back on its spot every tick (a view on a slope would roll away) and never respawns, even
    below the kill height. Input other than Quit is ignored, fullscreen toggles included.
  - Views are checked at load: at most 64 per level (the tag's view field), names unique and limited to letters,
    digits, `-`, `_` and spaces (they head table rows), at most 85° up or down (the fly camera stops at 1.5 rad
    and would silently show another direction).
- Next (slice 2): the game saves a screenshot per view itself. Desktop screenshots taken during slice 1 drifted
  between views and caught another window once focus moved.

### F-047 · 2026-12-14 · Reflection probe cost by face size and cadence, from the benchmark
780M, Debug, 1280×720, clocks not pinned (rows in PERF.md "Benchmark runs"). Probe pass in ms, lowest to highest
across the six views:

| Probe | probe pass | GPU frame |
|---|---|---|
| 256², every frame (current default) | 0.84–1.06 | 2.74–4.60 |
| 256², every 2nd | 0.44–0.60 | 2.31–4.10 |
| 256², every 3rd | 0.32–0.46 | 2.21–4.01 |
| 128², every frame | 0.43–0.54 | 2.35–4.16 |
| 128², every 2nd | 0.26–0.32 | 2.20–3.96 |

- The probe's cost barely depends on the view (its six faces see much the same level wherever the marble is); the
  0.6 ms at level 3's start (10.2g notes) was a smaller level, not a cheaper view.
- Against the 0.5 ms budget (PLAN 10.2g): the current default misses it in every view by about 2×. 256² every 3rd
  frame meets it everywhere (worst 0.46 ms, `marble-pegs`) and keeps the plank grain sharp; 128² every frame misses it
  in `marble-pegs` (0.54 ms). Amortising costs latency instead: at 3 frames, reflections lag up to 3 frames (about
  12 ms at the ~250 fps measured, 50 ms at 60 fps). The default stays until the user has looked at 256²/3 against
  256²/1 in the views; then 10.2g records the choice.
- Movers don't change it: the `movers` view costs the same as the static ones.

### F-048 · 2026-12-14 · Wayland: a minimized window is reported only as occluded, and keeps rendering
Found while exercising the benchmark's minimize restart (PR #83) on KDE Plasma (Wayland): minimizing the game from
the task bar twice was never seen. SDL3's Wayland backend sends `SDL_EVENT_WINDOW_MINIMIZED` only when the app
minimizes itself (`Wayland_MinimizeWindow`); xdg-shell has no minimized state, so a compositor-minimized window
arrives as `suspended`, which SDL reports as `SDL_EVENT_WINDOW_OCCLUDED` (and `SDL_EVENT_WINDOW_EXPOSED` when it is
shown again). `kiln::Window::minimized()` therefore stays false, the loop keeps rendering (mailbox presentation
doesn't block on the compositor's frame callbacks), and no long frame shows the gap.
- `kiln::Window::occluded()` now tracks OCCLUDED/EXPOSED, and `consume_hidden()` latches any minimize or occlusion
  until it is read, so a hide shorter than a frame (OCCLUDED then EXPOSED in one event pump) is not lost. The benchmark treats occluded like minimized (restarts
  while hidden). The game loop still renders while occluded; skipping those frames to save power is a separate
  decision, not made here.

### A-081 · 2026-12-14 · Review locally (self + CodeRabbit CLI) before every PR push
**Decision (user):** as few review round trips to GitHub as possible, keeping CodeRabbit and every other gate.
PR #83 (benchmark, 10.2i) took eight CodeRabbit rounds; each push waited on the full CI pipeline before the next
review arrived, and several findings were of the same kind (interruption paths, a self test that passed vacuously)
that a full pass over the code would have caught at once. So before every push: a self-review of every touched path,
verify and the GCC build, and `coderabbit review --base main --deep --agent` locally (the full PR policy on the
whole branch; on #83's last round it reported nothing, and GitHub then had only three trivial design notes). Rules in AGENTS.md, Workflow step 6.
- GitHub CodeRabbit stays on for every push. Turning off its automatic incremental reviews was considered and
  dropped: the `coderabbit config` CLI only generates review profiles, so the key can't be set through it
  (AGENTS.md: config changes go through the CLI), and with a clean local review the hosted review costs no extra
  round, only the same wait a requested final review would.

### A-082 · 2026-12-15 · Screenshots by the game: views, any pose, F12; bounded and gitignored
**Decision (PLAN 10.2i slice 2, with the user):** the game writes its own screenshots, so a visual check doesn't
depend on a desktop capture tool, window focus or timing (slice 1's desktop captures caught the wrong window and
drifted between views), and so AI agents can take and review screenshots themselves (user, 2026-12-15).
- **Kiln:** `Renderer::request_capture()` copies the next frame's tonemapped swapchain image into a readback buffer
  after the timed passes; `take_capture()` hands it over once that slot's fence has signalled (as the GPU times are
  read). A host barrier makes the copy visible to the CPU. `kiln::save_png()` / `load_png()` use SDL 3.4's built-in
  PNG support (no new dependency), writing opaque RGB.
- **Taw:** `--benchmark` captures each view after its measured hold (an unmeasured frame, so the copy and the write
  don't skew the numbers); `--screenshots` runs a level's `[[view]]`s for images only (1 s hold, no timings, no
  restarts when hidden: the rendered image is still right); `--screenshot --camera --target [--marble] [--at]` takes
  one image from any pose and exits, so an agent "flies" by running it again with another pose; F12 in play saves the
  frame and logs its pose as those flags and as a `[[view]]` block. `--view` keeps one view.
- **Bounded, in the repo, gitignored** (user direction): `screenshots/<level>/latest/` plus `previous/` (the run
  before, for before/after), `screenshots/<level>/shot.png` overwritten, `screenshots/manual/` the newest 20. Only
  files named as the game names them are deleted; a `previous/` holding anything else, or a file or link where a
  level, `latest/`, `previous/` or `manual/` directory is expected, stops a view run before anything is deleted
  through it (a `--benchmark` warns and times without images; an F12 save into a linked `manual/` is refused, so
  nothing is written or pruned there either, and a shot file that is itself a link is never written through). Level
  and view names become plain file names (letters, digits, `-`, `_`; at most 64 characters), so neither can point
  outside the root. One run per level and root at a time. A view may now look up or down as far as the fly camera
  goes (1.5 rad, 85.9°), superseding A-080's 85°, so every pose F12 logs can be replayed: the logged flags restore
  the level, marble seed (so its look), camera and marble place, the `[[view]]` block only the camera and marble
  place, in the file it is pasted into (the seed comes from the run), and neither restores moving pieces or the
  marble's spin; a level path containing an apostrophe logs a `--level <the level file below>` placeholder in the
  flags, the path itself on the next log line to substitute, shell-quoted. PNGs are encoded in memory (SDL's file
  writer doesn't report a short write, so the stream is checked) and published with `kiln::write_file_atomic`:
  an exclusively-created temporary neighbour renamed over the output, so a failed write keeps the old file and a
  hard-linked other name keeps its contents; rotation recognizes and removes leftover temporaries of view shots, a
  `--screenshot` start removes leftovers of `shot.png`, and `manual/` leftovers are left alone (another session may
  be mid-save in the shared directory).
- **Rejected:** capturing at a view's midpoint (inside the measured window); a pref-path default (outside the repo,
  harder for agents to find); driving a running game from outside (a command channel), left for later.
- **Findings:** vk-bootstrap fails swapchain creation outright when a requested image usage isn't in the surface's
  `supportedUsageFlags`, so `TRANSFER_SRC` is requested only where offered (`Swapchain::readable()`). The PNGs are
  0.3 to 0.7 MB each at 1280×720 (benchmark views); a Debug `--screenshots` run takes about 1.15 s per view.

### G-050 · 2026-12-15 · Grazing-angle filtering: footprint-averaged rings, fading fibre speckle (Step 10.2j; supersedes the fade half of G-006)
**Decision:** rates come from the pattern Jacobian analytically instead of `fwidth` (`game/shaders/noise.glsl`,
shared by wood and metal), and the two pattern kinds are treated differently:
- Wood rings are *averaged*, not faded: 8 taps of the ring profile across the footprint extent along the ring
  normal (cycles per footprint from the Jacobian of the undistorted plank `across` coordinates, tilt included),
  settled to the profile mean by a sinc envelope as the extent spans whole cycles. This is the procedural
  equivalent of mip/anisotropic filtering a texture — there are no textures here, so hardware AF does nothing;
  averaging over the footprint is what keeps lines compressing into bands instead of crawling or vanishing.
- Wood fibres/pores and metal marks/bands keep a point-sample fade (`pattern_contrast`, `smoothstep(0.08, 0.35)`
  to zero): rates from the full 3D pattern-point Jacobian (`footprint_major3`, largest singular value) for
  fibres/pores — at grazing angles the footprint stretches along the grain and stretched noise aliases row-to-row
  even when its across-grain rate is small — and from the profile gradient magnitude for metal. The pore fade
  mixes toward the pore term's measured mean (0.028, sampled offline over the exact hash/noise), so distance
  changes contrast without shifting brightness.
- Two point-sample fade curves for everything (0.05–0.25, then 0.15–0.5 with a floor) were tried first and
  rejected in playtest: the first erased grain at follow-camera distances, the second still shimmered there.
**Findings:** the stripes that survive in the near foreground are the ring grain itself, resolved (diagnostic:
flattening `late` removes them; ~15 px period in the close-up's bottom scanline) — filtering correctly leaves
resolved pattern alone, and the G-006 close-up character is unchanged (an along-grain fibre-frequency experiment
was tried and reverted as out of scope). Deck and ramp-side moiré in the pegs-low/spinner-ramp poses is gone
after; user playtest at follow distance and beyond: shimmer acceptable, ring lines persist. Remaining jagged
edges are geometric/specular aliasing (no MSAA on the HDR target) — a separate anti-aliasing step (Later), not
this one. Scene pass on pegs-low 1.618 → 1.679 ms (780M, Debug, clocks unpinned; PERF.md final row supersedes
the earlier 10.2j after row).

### A-083 · 2026-12-15 · Documentation in docs/; PLAN.md split into the live plan and a completed-steps archive
**Decision (with the user):** `PLAN.md`, `GAME_DESIGN.md`, `HANDBOOK.md` and `PERF.md` move from the repository
root into `docs/` (`git mv`, contents intact apart from link fixes in the live documents), and `docs/README.md`
indexes them. `README.md`, `AGENTS.md` and `CLAUDE.md` stay at the root, where GitHub and agent tooling look
for them. `docs/PLAN.md` keeps the decisions, look-and-lighting notes, performance strategy, architecture and
the work still open (Step 10, Track A, Later, Toolchain); the completed Steps 0–9 and Tracks C and X move
verbatim to `docs/plan-history.md`, which is an archive corrected only to fix errors.
**Why:** PLAN.md had reached 1,866 lines, most of it done history, while the session-start read only needs the
current step and what is still open; the four project documents also sat scattered at the root next to the
build files. References are updated in `README.md`, `AGENTS.md` and the `.md` path mentions in code and CI
comments. Historical text is not rewritten: bare "PLAN Step X" comments and the entries here keep naming the
plan as it was when written, and `plan-history.md` is the verbatim record those names now resolve to.
HANDBOOK.md itself is unsplit: its `G-`/`A-`/`F-` IDs are cited from code and data files, and the append-only
log is cheaper to grep in one file than to route across three.

### A-084 · 2026-12-15 · Anti-aliasing: TAA chosen (Step 10.2k, planned; supersedes the method half of G-050's leftover)
**Decision (user, 2026-12-15):** the remaining geometric aliasing (G-050: "no MSAA on the HDR target — a
separate anti-aliasing step") gets temporal anti-aliasing, planned as Step 10.2k in PLAN.md and handed off
for implementation. Chosen over MSAA 4×, render-scale SSAA and an SMAA post pass.
**Why:** MSAA in this renderer must resolve through the two mid-frame HDR+depth scene captures and would
split the lit pipelines between the main view and the 1-sample reflection-probe faces; SSAA multiplies the
wood shader's fragment cost (the dominant pass, G-006); SMAA softens the 1 px grain 10.2j preserved and
does least for temporal crawl. TAA needs no multisample plumbing or new device support, filters
specular/SSR sparkle as well as edges, and leaves captures and probe untouched. MSAA stays in Later as the
fallback if TAA's ghosting loses the playtest.
**Scope:** slice 1 is camera-motion velocity only (jittered projection + depth-reprojected history +
3×3 neighborhood clipping in a resolve pass before the tonemapper; marble/mover object velocity is a
contingent slice 3, decided by the slice-2 playtest). `--samples <1..16>` (default 4) is the temporal
sample count (1 = off), following the `--probe-size` precedent. Diagnosis that prompted it: at follow
distance the 15 mm plank bevels form a sub-pixel groove that renders as a dotted, crawling seam line
(overview benchmark view, zoomed crop, 2026-12-15).

### A-085 · 2026-12-15 · TAA slice 1 implemented: how the plan's starter changed (Step 10.2k; refines A-084)
**Decision:** the resolve is `kiln/render/temporal_resolve.{hpp,cpp}` + `kiln/shaders/taa_resolve.frag`, recorded by
`Renderer::end_frame()` between the scene and the tonemap (timed in the `tonemap` row). Where it departs from the
PLAN 10.2k starter, and why:
- *Jitter is a clip-space shear*, `J * P` with `J[3][0..1] = jitter` (clip.xy += jitter · w), not an offset added
  to the projection's own `m[3][0..1]`: that column multiplies the point's w = 1, so it adds a constant to clip x and
  the NDC shift would shrink with distance (1 / w). The CPU self test checks the shift at 0.2, 5 and 300 m.
  `apply_temporal_jitter()` (camera.hpp) applies it after `make_frame_data()` and recomputes the inverse.
- *`previous_view_projection` carries this frame's jitter* (`J_now · VP_prev,unjittered`): the history is a
  converged, centred image, and reprojecting with the previous jittered matrix would sample it at the jitter
  difference every frame (a sub-pixel wobble that blurs a still image). A camera at rest then maps every pixel
  onto itself (self-tested).
- *Sky reprojection* uses `inverse_view_projection · (ndc, 0, 1)`, whose w is 0 for reverse-Z infinite depth 0:
  xyz is the view direction, projected as `(xyz, 0)` (the starter's `(ndc, 0, 0)` drops clip w). Self-tested with
  depth 0 and a shifted history; dividing by w there fails the test (mutation run, 2026-12-15).
- *Blend in compressed colour* c / (1 + max(c)) (Karis 2014) for the neighbourhood box and the mix, inverted after:
  in linear HDR a sub-pixel highlight dominates the average and the edge stays stepped after tonemapping.
- *No initialised history images:* on an invalid-history frame the HDR image itself (already shader-readable)
  is bound as the history and the shader does not read it; the output is taken from UNDEFINED every frame. So
  no one-shot clear at creation or resize, and nothing ever reads a history that was never written.
- Halton (2, 3), 16-frame cycle starting at index 1 (index 0 is the pixel corner); resets also on the fly-camera
  toggle (a cut back to the follow camera), besides the plan's sites. Bilinear history fetch and the
  `[min − σ, max + σ]` clip box are kept as planned; Catmull-Rom history and a tighter box are slice-2 options.

### F-049 · 2026-12-15 · TAA resolve cost and look, slice 1 (Step 10.2k)
**Cost** (`--benchmark`, Debug, 1280×720, 780M, clocks not pinned; PERF.md rows "10.2k slice 1"): the resolve is
timed in the `tonemap` row, which goes from 0.068–0.084 ms (`--samples 1`) to 0.234–0.288 ms (default 4): the
resolve costs 0.17–0.20 ms at 0.92 MP, so ≈ 0.37–0.46 ms at 1080p by pixel count (an estimate, not measured:
a fullscreen run would take over the user's work laptop). Inside the plan's 0.5 ms target, but not by much; the
3×3 neighbourhood (9 fetches + depth + bilinear history) is the obvious place to save if needed.
**Look:** overview crops at 4× (before/after, and a pose pair 2 cm apart with `--samples 1` vs 4): the dotted
plank-bevel seams become continuous lines and stay identical between the two poses (no crawl), block and peg
edges are smoothed, and the bright one-pixel specular dashes on seams are gone; the close-up grain in
`marble-pegs` is unchanged (static shots converge to the same image at rest). Motion behaviour (ghosting on the
marble, movers and spinner, which only the neighbourhood clip handles in slice 1) is slice 2's playtest.
**GCC 16 finding:** a `constexpr VkExtent2D` used inside the self test's lambdas crashed GCC (internal compiler
error in `make_decl_rtl`, after a bogus `-Wmaybe-uninitialized`); plain `constexpr std::uint32_t` width and height
compile. clang accepted both.

### G-051 · 2026-12-15 · TAA playtest: marble ghosting at speed; variance clip accepted for now (Step 10.2k slice 2)
**Finding (user playtest, 2026-12-15):** slice 1 looks good overall, but the marble ghosts when it rolls fast,
worst when it rolls *sideways* to the camera. That is where camera-only reprojection is most wrong: the follow
camera lags a sideways roll, so the marble crosses the screen, its pixels fetch the wood that was behind it, and
the trail behind it is widest. Glass shows that wood through it, so the loose `[min − σ, max + σ]` clip kept it.
**Decision:** the clip box becomes the variance clip mean ± 1σ inside the neighbourhood's min/max
(`kClipSigma`, taa_resolve.frag); the user re-tested and accepts the ghosting "for now". At rest the seams are
slightly less smooth than with the loose box, still continuous (overview crop, 2 cm pose pair). The real fix
is the contingent slice 3 (the marble's own motion); its scope (analytic marble motion vs per-object motion
vectors) is open and is planned before implementation.
**Also fixed (local CodeRabbit review):** the compressed-colour inverse floored at 1e-4, capping resolved HDR at
≈ 10⁴ (a 16384 sun-disk value came back ≈ 9999); now 1/65504, the RGBA16F range. And
`apply_temporal_jitter(data, j, data.view_projection)` read the matrix it had just jittered (an aliasing bug,
not hit by the game, which passes a copy). Both have self tests; the bright one fails on the old floor.

### F-050 · 2026-12-15 · TAA resolve: three shader-correctness fixes from PR review (Step 10.2k)
**Finding (CodeRabbit on PR #88):** (1) a point nearer than the previous frame's near plane (camera backing away
from a surface within centimetres) passed the on-screen check: history is now also rejected when the previous
reverse-Z depth z / w exceeds 1 (the sky's z is 0, unaffected). (2) On a flat patch rounding can put the mean
just outside [min, max], so `max(min, mean − σ)` exceeded `min(max, mean + σ)` and GLSL `clamp()` is undefined
for lo > hi: each end of mean ± σ is now clamped into [min, max]. (3) The bilinear history fetch used implicit
derivatives after non-uniform early returns, undefined in Vulkan: now `textureLod(..., 0)`. None was visible in
the shots or tests; all three are spec-correctness, at no measurable cost.

### G-052 · 2026-12-15 · Rolling/impact tuning after the third playtest (amends G-049, A-079)
Condensed from the playtest rounds of 2026-12-15 (per user request; clip swaps between rounds are asset
changes, not separate decisions):
- **Loop speed input:** the faster of the marble's travel across the surface and its rotation's surface speed,
  both relative to the surface under it (`rolling_speed`); tangential travel excludes a hop's normal velocity
  and drilling spin about the normal.
- **Final mapping** (after an intermediate 0.70–1.30× rate span proved too loud/fast/pitchy on the grain clip):
  gain 0.4 × (v/7)^2.25 (0.06 at 3 m/s, 0.19 at 5 m/s), rate 0.80–1.10× (top pitch ≈ +1.6 semitones, clip's own
  tempo near 4.7 m/s).
- **Impact thresholds per surface:** wood 1.5 m/s, steel 0.8 m/s — at a shared 0.8 the wood knock fired on plain
  rolling over ramp feet and bump crests.
- **Clip:** the third user-supplied ElevenLabs loop (low/rough, centroid 330 Hz; steady 4–12 s of the 15 s
  source, converted to mono 48 kHz). Its predecessors stay beside it unloaded as `rolling_backup.wav` (the
  G-048 tonal clip: 82% of power in 400–800 Hz) and `rolling_backup_g053.wav` (broadband grain) — sample
  character, not mapping, was the ceiling all along.
**Pending:** the user's ear on the final combination.

### A-086 · 2026-12-16 · TAA object motion vectors: implementation details (Step 10.2k slice 3)
Slice 3 is implemented as planned in PLAN 10.2k (velocity pass over the dynamic draws only, `MotionHistory`,
identity in alpha, (b) disocclusion and (c) revealed-object rejection, per-frame flags). Where the build
differs from the plan, or the plan left a choice:
- *Push constants:* the current model is pushed as the full `mat4` (the plan had `mat3x4` rows for both), the
  previous one as `mat3x4` rows; with the frame address, identity and the packed target size that is exactly
  128 bytes. The full matrix lets `motion.vert` compute `gl_Position` with the same expression and inputs as
  `mesh_vertex.glsl`, both declared `invariant`, so the pass's depth equals the scene's and GREATER_OR_EQUAL
  keeps the visible part (a +1-unit constant depth bias stays as a guard against drivers rounding the two
  passes differently). The target size is in the push because the motion is stored in pixels.
- *Units and sentinels:* rg is the motion in pixels (this pixel's centre minus the previous position), b the
  own motion in pixels or −2 for an invalid previous projection; an own motion whose camera-only position is
  itself undrawn is written as 60000 (treated as moving). Identity = `renderer_index % 2047 + 1` (exact in
  FP16; levels have a few hundred renderers). The image is cleared to all zeros and identity 0 means "no
  dynamic object", not b = −1 as planned: F-051.
- *Footprint:* the (b)/(c) gather counts only texels the bilinear history fetch actually weights (≥ 1/256, the
  GPUs' sub-texel precision). At an exact texel centre — every pixel under a still camera — a plain 2×2 gather
  also returns the right and lower neighbours at weight 0, which would reject a one-pixel band beside every
  moving object for nothing.
- *Skipping:* the pass is skipped when *this* frame has no dynamic draw (the plan said "this frame or the
  last"): each image is only read under its own frame's flag, so a skipped frame needs neither a clear nor a
  write. `record_temporal_resolve()` takes the two motion images as pointers, null for a frame that drew none,
  and binds the HDR image in their place: a stale image can't be bound at all.
- *Timing:* the pass runs between `end_scene()` and `end_frame()`, so it is timed inside the `tonemap` pass with
  the resolve (kGpuPassNames keeps its shape). The measured delta, against the same build with the
  `draw_motion_vectors()` call disabled, is the pass *plus* the motion-aware resolve (that baseline also clears
  both motion flags, so the resolve skips its motion fetch and footprint gathers); the two weren't timed apart.
- *Jitter:* `FrameData::jitter` (xy this frame's, zw the previous frame's NDC jitter) is filled by
  `apply_temporal_jitter()`, which gains the previous jitter as a parameter (the game keeps it; a reset passes
  this frame's, so no shift).

### F-051 · 2026-12-16 · Motion-vector image: clear to 0, or pay a full-image clear (RADV, 780M; Step 10.2k slice 3)
**Finding:** the first build cleared the motion image to (0, 0, −1, 0) (b = −1: no object) and cost ≈ 0.155 ms per
frame at 1280×720 in every benchmark view, whatever was on screen (the `tonemap` column, which times the pass and the
resolve: 0.389–0.447 ms against a same-build baseline of 0.237–0.288 ms with the pass call disabled; PERF.md,
2026-12-16 rows). A cost that flat is memory traffic, not the one to ten draws. The likely mechanism (not
profiled): RADV fast-clears a compressed (DCC) colour image only to a few values such as all zeros; any other value
is a full write of the image (7.4 MB at 1280×720 RGBA16F), or needs a fast-clear eliminate before it is sampled.
The timings don't measure the traffic itself. Clearing to all zeros, with
identity 0 meaning "no object" (identities start at 1), cut it to ≈ 0.05 ms (0.283–0.340 ms, +0.046–0.053 over
the baseline), within the slice's ~0.1 ms target, so the scissored-clear fallback in the plan isn't needed.
**Rule:** clear render targets that are sampled afterwards to 0 (or 1) where the format allows, and encode
"empty" as 0. Debug build, clocks not pinned (the user's work laptop in use); the three runs were back to back.

### G-053 · 2026-12-16 · TAA object motion vectors playtested: accepted at the default 4 samples (Step 10.2k slice 3)
The user playtested slice 3 (PR #91) at the default `--samples 4` (RendererDesc::taa_samples) and found it looks
good; no `--samples` change or tuning needed. The motion threshold stays at `kMovingPixels = 0.75`. This closes
slice 3's "done when" (the cost was measured before, F-051) and with it Step 10.2k. Still open: the run on the
Windows machine's real GPU that AGENTS.md asks for rendering changes (CI ran Windows on lavapipe only).

### A-087 · 2026-12-16 · Docs-only pushes to a PR skip CI; CodeQL on every core (Track C.5)
**Decision (supersedes A-060 for pushes to an open PR; A-060 still holds for new PRs):** the `changes` job of
`ci.yml` and `codeql.yml` now also classifies a `synchronize` event (a push to an open PR) by its own commits
(`event.before...event.after`). It returns `code=false`, so the build, tidy, runtime and CodeQL jobs skip, only
when all three hold: those commits change only docs (same jq test as A-060: `*.md` or `docs/`, both rename
paths, 300-file limit); the compare reports `ahead` (a fast-forward, so a force-push or rebase never skips);
this workflow's newest `pull_request` run on the old head concluded `success`; and `main` hasn't changed code
since that run. PR runs test the PR merged with `main`, so each `changes` job logs the base commit it saw
(`changes: base commit <sha>`); a later push reads that line from the previous run's `changes` job log (curl:
`gh api` refuses output with terminal escape sequences, as job logs have) and requires the same base, or a
docs-only fast-forward of it. Only a whole log line counts (timestamp, then the marker, first match): the same
log lists the changed filenames, which jq prints quoted with newlines escaped, so a PR can't forge the base
by naming a file after the marker (found by the local CodeRabbit review). A push holding a merge commit never
qualifies (PR #92 review): `git merge -s ours main` plus a docs commit keeps the PR's files docs-only while
dropping `main`'s changes from what the PR merges. Otherwise, or on any API error, it falls back to A-060's whole-PR comparison.
**Why:** on PR #91 the final docs-only commit (playtest notes) reran the full ~13 min pipeline, because A-060
compares the whole PR, which contained code. The previous run's conclusion is the essential part: skipped
required checks count as passing, so without it a docs commit pushed onto a failing run would make the PR
mergeable. A skipped run itself concludes `success`, so a chain of docs pushes keeps skipping, each one
resting on the last real run. A run cancelled by the concurrency group (a push during a run) is not
`success`, so the next push runs everything.
Runs from before this change don't log their base, so the first push after it always runs everything.
**CodeQL:** `database create` and `database analyze` now pass `--threads=0` (all cores; the CLI default is one
thread). Before (PR #91, 4-core runner): database create 272 s, analyze 283 s (first run: 8 min 7 s job).
After (PR #92): database create 142 s, analyze 113 s; the CodeQL path (build job then analyze job) fell from
about 13 min to about 7 min, level with the slowest CI job (Windows debug build, 6 min 17 s on that run), so
caching the dependency build (PLAN C.5 item 3) isn't worth it. Rows in PERF.md, "CI job times".
**Verified on PR #92:** a docs-only push (bee9e36) on a passing run skipped tidy, runtime and CodeQL, and the
build jobs passed in 5–15 s with their steps gated off; the log named the run and base commit it relied on.
A docs-only push (d4ba761) onto a head whose runs were cancelled ran everything ("the previous head's run did
not succeed").
Diff-only analysis was rejected: C++ extraction needs a real compile of each translation unit, and the
data-flow queries follow code the diff didn't touch. Only GitHub's `init`/`analyze` actions offer
diff-informed PR analysis, and we use the pinned CLI bundle (Track C.4).


### F-052 · 2026-12-16 · Reflection probe: every 3rd frame is the default; Step 10.2g done (amends F-047)
The user played the playground at `--probe-interval 3` and found the look fine (the re-playtest F-047 left open
for the A-076/A-077 downward-ray fixes and G-046 to G-048 is covered by the same verdict: "10.2g looks fine right
now"). They then ran `--benchmark` in **Release** at both cadences (1280×720, 780M, clocks not pinned, laptop in
use; rows in PERF.md):

| Cadence (256² faces) | probe ms, six views | GPU frame ms, six views |
|---|---|---|
| every frame (old default) | 1.28–1.46 | 3.81–6.86 |
| every 3rd frame (new default) | 0.43–0.50 | 2.92–6.00 |

- Every 3rd frame meets the 0.5 ms budget in all six views (marble-pegs at 0.496, right at it) and saves
  0.81–0.94 ms per frame; every frame misses it by about 2.8×. So Taw's default is now every 3rd frame
  (`game/src/main.cpp`, Options::probe); Kiln's `ReflectionProbeDesc` keeps 1 as the engine default, since the
  cadence is the game's trade-off. `--probe-interval 1` still gives the old behaviour.
- The probe costs more than in F-047 (Debug, 2026-12-14: 0.32–0.46 ms every 3rd frame) even though this is
  Release: GPU time barely depends on the C++ build, and the probe has since gained the A-076/A-077 and
  G-046 to G-048 work. Not split further; the budget is met.
- A Debug playground run at 1920×1200 fullscreen, every 3rd frame, averaged 0.72–0.88 ms probe and 7.6–8.4 ms
  scene of an 11.6 ms GPU frame. Free roaming, so it doesn't compare with the benchmark rows, but it says where
  the frame goes at that size: the scene pass (the wood grain, G-006, PLAN Later), not the probe.
- With the look accepted and the cost recorded, 10.2g's "done when" holds. Still open, as for 10.2k: a run on the
  Windows machine's real GPU.

### A-088 · 2026-12-16 · Heap allocations in one-off work are counted apart from steady state (Kiln game loop)
**Finding:** every `--benchmark` / `--screenshots` run since screenshots landed (#85) reported about 111 heap
allocations in steady state ("Frame loop: N heap allocation(s) ..." once per view). Traced with temporary
counters: 13–16 per view from saving its screenshot (path, `save_png`, the log line), 1 per view from the capture
request (end_frame() creates the readback buffer, `Buffer::create`), and 15 from the final results table. Placing
the marble and the camera for the next view (show_view(), the respawn path) allocates nothing, and a plain game
run stays at 0. A Release run with `--run-for` never takes a screenshot, so `tools/verify.sh` didn't see it.
**Decision:** `kiln::LoopControl::mark_one_off()` lets a tick or render say that the iteration did deliberate
one-off work; the loop reports its allocations under a new `AllocationPhase::OneOff` ("N in steady state over F
frames (W during warm-up, O in one-off work)"), and only Steady fails `cmake/run_check.cmake` and triggers the
per-second warning. The renderer reports its own capture work where it happens
(`Renderer::take_capture_work()`: the readback buffer in end_frame(), the pixel copy in begin_frame(), even in a
frame that then draws nothing), and Taw's render() reads it on every return path; Taw itself marks only its own
work: the PNG write and its log line, an F12 pose log, the benchmark's report (PR #93 review: marking at Taw's
capture request or image receipt missed a request that outlived a refused frame, and a readback whose frame was
then refused). A benchmark run now reports 0 in steady state and 111 in one-off work.
**Why:** making a PNG write allocation-free would mean reimplementing the encoder and the file path handling for
frames that happen once per view or per key press; that is not the per-frame work the rule protects. Counting
them apart, rather than not counting them, keeps them visible: a regression that adds allocations to every
frame still shows as steady state, and one-off work that grows shows in its own number. Mark only frames that do
file or report work; marking anything per-frame would hide exactly what the check is for.

### A-089 · 2026-12-16 · FIFO presentation by default, uncapped, 3 images (supersedes A-017's present-mode default)
**Finding:** fullscreen on the laptop panel (1920×1200 at 60.00 Hz), the game sometimes ran choppy and sometimes
smooth with steel pegs in view, while the frame stats said 60 fps. Mailbox presentation with A-017's frame cap
(a sleep timer at the refresh rate) is not tied to vblank: the timer's phase drifts against the display, and
while frame times sit near the 16.7 ms boundary some refreshes get two new frames (mailbox drops one) and the
next gets none (a repeat). The per-second average and max can't show it. Peg views widen the frame-time spread
(metal, glass, the probe), so they cross the boundary more often. The user ran `--present-mode fifo` at the same
pegs: smooth.
**Decision:** the game presents with FIFO by default, without a frame cap when the swapchain got FIFO (it waits
for vblank itself), and asks for 3 swapchain images under FIFO (raised to the surface minimum; RADV's is 3)
instead of vk-bootstrap's minimum + 1 (4 here). `--benchmark` keeps mailbox and runs uncapped, since FIFO would
hold every view to the refresh rate. Mailbox (with the refresh-rate cap) and immediate stay available through
`--present-mode`; Kiln's `RendererDesc` default is unchanged.
**Why:** of the options weighed with the user (FIFO with 3 images; FIFO with 4; mailbox uncapped; today's
mailbox with cap), FIFO with 3 images gives even pacing at the cost of at most about one frame (≈17 ms) of extra
queueing compared with mailbox, where 4 images could queue 2–3 frames when the CPU runs ahead; uncapped mailbox
would be smooth and lowest-latency but keeps the laptop GPU at full load. The user plays with FIFO and notices
no input lag. Ticks still sample input at 240 Hz; only the rendered frame's time to the screen grows.
Release, level 1: 3 images, frame cap off, 60 fps, 0 steady-state allocations; Debug playground run: validation
clean. Later, if latency needs it: `VK_KHR_present_wait` pacing (PLAN Performance strategy).

### A-090 · 2026-12-16 · FIFO frames start without blocking; input gap in the frame stats (PLAN 10.2l, amends A-089)
**Finding:** with A-089's FIFO default, timers around begin_frame()/end_frame() (Release, playground, 1280×720,
780M) put the whole wait in `vkAcquireNextImageKHR`: 15.6–16.3 ms per frame, with the slot fence 0.01–0.47 ms
and `vkQueuePresentKHR` 0.04 ms (Mesa's Wayland FIFO doesn't block in present here). Mailbox: acquire 0.07 ms.
During that wait the loop read no input: the new `input gap max` field (the longest time between two
`pump_events()` calls per second) was 18.5–48.6 ms under FIFO against 4.3–4.9 ms under mailbox (Debug).
**Decision:** `Renderer::frame_ready()` asks, without blocking, whether a frame can start: under FIFO it checks the
next slot's fence with `vkGetFenceStatus` and acquires with a zero timeout, keeping a successful image for the next
begin_frame(); mailbox and immediate answer true without touching anything. The loop asks before each due frame
(an optional `frame_ready()` on the game, like render()'s bool): when the answer is no, it doesn't render, keeps
ticking and reading input on the 240 Hz schedule, and asks again after a 1 ms poll or at the next tick. A frame not
started isn't counted as one, so frame stats, alpha, `frame_dt`, the game's clock and the benchmark only see real
frames. An image held early whose frame never comes (a rebuild, shutdown) is given back by an empty submit that
waits on its acquire semaphore before `vkDeviceWaitIdle` (`drop_held_images()`): without it the next acquire reuses
a signalled semaphore, which validation reports (checked: removing the call from the rebuild path gives 2
validation errors in the new self test).
**Result:** `input gap max` under FIFO 5.3–7.2 ms in Debug (a frame's ≈ 3.5 ms of CPU work can now fall between two
ticks) and **4.20–4.26 ms in Release (the profile build), the same as mailbox's 4.24–4.29 ms**, at 60 fps. The
CPU cost of waiting by polling: Release frame work 0.83–0.87 ms under FIFO against 0.38–0.42 ms under mailbox.
New self test `run_presentation_self_test()` (part of `--self-test`): 30 FIFO frames, each after frame_ready()
said yes, the slowest call 0.26 ms with 377 "not yet" answers; then a swapchain rebuild and a shutdown while an
image is held, validation clean. `Renderer::request_swapchain_rebuild()` added for that test and for surface
changes the swapchain doesn't report itself.
**Why this, not a render thread or `VK_KHR_present_wait`:** both stay in PLAN Later (10.2l). The thread would
need a snapshot of all render state for the same input result; present_wait isn't on every driver we target and
would need this path as its fallback anyway.
