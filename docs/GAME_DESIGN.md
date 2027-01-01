# Taw — Game and Level Design Plan

> **Live document.** This is the design counterpart to [PLAN.md](PLAN.md): PLAN says how Taw and Kiln are
> built, this says what Taw should feel like to play and look at. Decisions here are recorded in
> [HANDBOOK.md](HANDBOOK.md) (the `G-` entries) when they are made; this document holds the current intent,
> the numbers we tune against, and the open questions. When a playtest contradicts this document, the
> playtest wins and this document is updated in the same change.

**Status:** five courses ship, with movers, spinners, pegs, rails, banks, checkpoints, a menu and saved bests
(PLAN Step 10), and random courses (Step 15). The look pass is done. Levels 1–5 were rebuilt for the jump and
have new medal times (PLAN 17.4). From here
the work is mostly game design, level design and aesthetics, with engine work in service of those.

---

## 1. Vision

**Fantasy:** a glass marble, made in a kiln, rolling through wooden courses built like a craftsman's
marble run — maple track, walnut obstacles, brass fittings — floating in warm morning light. The logo is
the reference: a wooden channel track, a clear marble with a green swirl, wooden lettering, a slate ring,
a dawn sky.

**One sentence:** short wooden courses where momentum is the puzzle — commit to speed, time the moving
pieces, and shave seconds and falls off a run you can restart instantly.

**Easy to play, very hard to master** (user direction 2026-12-21): anyone can finish the first courses; the challenge
is in the time, kept momentum and tight manoeuvres.

### Pillars

1. **Momentum is the mechanic.** There is no steering wheel; there is a push, a brake, a jump
   (G-120), gravity and surfaces. Every interesting section is about gaining, keeping, shedding or redirecting
   speed. If a section can be crawled, it is not finished (G-017).
2. **Glass and wood, beautifully lit.** The marble refracts the course behind it; the wood grain is
   procedural; the sun, shadows and image-based lighting sell both. Aesthetics are a feature, not polish:
   they are why this game exists instead of a grey-box physics demo (G-001, G-006, G-007).
3. **Readable challenge.** The player should always see what is being asked, what will happen if they
   fail, and why they fell. Difficulty comes from execution and timing, never from hidden geometry, a
   camera that hides the landing, or a rule they could not have known.
4. **Short runs, instant restart, mastery.** A course is 30–90 seconds. Falling costs time, `R` restarts
   immediately, and the score is time and falls. The game is replayed to be cleaner, not to be endured.
5. **Procedural, no asset pipeline.** Marble looks, wood grain, environment and (later) generated courses
   come from seeds and shaders. New content should mostly be data: a level file, a seed, a palette.

### What Taw is not

- Not a precision-platformer: the marble jumps freely (G-120), but air control is a small assist, so a jump is committed
  (G-014) and its length comes from the speed carried into it. Courses are being reworked for the jump (PLAN Step 17).
- Not a sandbox or a builder game (a level editor is not planned; levels are hand-editable TOML, G-008).
- Not a long campaign with story: courses, times, falls, and unlocking the next course.
- Not realistic: a 1 m glass marble at real gravity with a game brake (G-013). Feel beats simulation
  wherever they disagree, and the disagreement is recorded.

---

## 2. Core loop

```
choose course → roll (clock starts on first push) → cross the finish line
                     ↑ fall: respawn, falls +1, clock keeps running
                     ↑ R: restart run, clock and falls to zero
finish → time + falls → next course, or retry for a cleaner run
```

- **A run** is Ready → Running → Finished (G-015). The clock starts on the first push so the player can
  look at the course first. That looking time is part of level design: the first section should be
  readable from the start position.
- **Falling** respawns at the start, or on the last checkpoint taken (PLAN 10.3a), with the camera looking along the course
  there (user, 2026-12-30; it kept the player's view before, which on a course that turns could face backwards). Checkpoints are taken
  in course order, and all of them before the finish counts, except on random courses (G-119). Falls
  are counted and the clock keeps running: a fall is a time penalty, not a life. Falls are not
  shown in the UI (user, 2026-12-22): the time says it all. There are no lives and no game over.
- **Finishing** stops the camera where it is and shows a card in the middle of the screen, short on text
  (user, 2026-12-22): one headline, the medal earned, the time large, under it the split against the best (green on a record, and to
  the millisecond, since the card's hundredths can show two ticks apart as equal), the next medal's disc and time, and the keys: R restart, Enter next (PLAN 10.3f,
  11.1). The headline is the best news there is (user, 2026-12-31): "Creator's time beaten!", else "New record!", else "New star!", else "Course
  complete!", as on a first finish. The card
  rises in and the medal drops onto it, 0.75 s in all, while the keys already work (11.2). The marble no longer rolls on input and isn't respawned until the player picks one. A best
  (time, then falls) is recorded per course (PLAN 10.3e). Par times and medals come once
  courses are stable (see §9).
- **Retry is free and instant.** Any design that makes retrying slow — long unskippable intros, slow
  respawn, a camera sweep back to the start — is rejected. Respawn is a cut, not a sweep.

---

## 3. Controls and feel

Current feel (G-010 to G-014, made easier in G-113: easy manoeuvres before exact realism) is the baseline. Change it only with a
playtest reason, recorded in HANDBOOK, because every level's difficulty numbers assume it:

| Quantity | Value | Design consequence |
|---|---|---|
| Insane random courses | Push 7 m/s² fading out at 11 m/s, assist 2.5, cornering 3 (G-128) | About 10 m/s on the flat; everything below is the ordinary marble |
| Marble radius | 0.5 m (1 m across) | A 1.2 m bridge leaves 10 cm a side; 1.0 m is zero margin; 0.9 m is expert |
| Push | 5 m/s², fading to nothing at 8 m/s along the push | Top speed on the flat is about 7.3 m/s, so a gap needing more is impossible from the flat; a downhill run-up can exceed it, gravity is not capped |
| Jump | 0.5 m high, downhill above the slope (it was metres there until 2026-12-30), on the ground, up to 0.08 s after leaving it, all through a landing's rebound, or pressed up to 0.15 s before landing | On the flat it carries 1.9 m at 3 m/s, 3.2 m at 5 and 4.7 m at 7.3; anything under about 1.1 m tall can be cleared |
| Assist | 1.75 m/s² of the push acts in the air | A jump can be steered, though not turned back |
| Spin in the air | up to the marble's own speed along the push, or 3 m/s | Pushing back in a jump brakes on landing; jumping at every landing is slower than rolling (G-122) |
| Cornering | a push slows motion across it by 1.5 m/s² | The marble goes where it is steered instead of drifting on |
| Reverse brake | up to +3 m/s² against the motion | Stopping and turning are quick; downhill gates are about braking points |
| Release brake | 1.0 m/s² + 0.35/s × v, full up to 4°, fading out by 6° | Letting go stops the marble on the flat and on shallow slopes; steeper than about 6° it rolls freely |
| Rolling resistance | 0.15 m/s² + 0.04/s × v | Slopes genuinely speed the marble up; downhill is a resource |
| Simulation | 240 Hz fixed tick, input sampled per tick | Timing pieces must be deterministic in tick time, not frame time |
| Camera | starts at the level's heading (`camera_yaw`), turned only by the player; smoothed follow | Courses are designed for that heading; see §5 |

**Camera rules.** The camera never turns by itself, so `WASD` always pushes in screen directions; the player may turn
and tilt it (G-114, G-118). A course must still be playable from its own heading without turning. That constrains course layout: the course should mostly travel away from the camera and sideways, not
back towards it, and a turn should be a jog the player can see, not a hairpin that hides the next
section. A camera that turns with the course is a later option, to be decided only if a course design
needs it — and then controls, not just rendering, must be re-playtested.

The camera does frame by velocity (A-052, G-025): while the marble rolls back towards it, it looks down
more steeply from further back and aims ahead of the marble, so the track behind stays in view. Rolling
forward it is the plain follow, so hitting a block at speed doesn't jerk the view. Short backward sections (backing up to a turn, a return leg on a pad) are fine; a long section that
travels towards the camera is still a design smell.

**Input.** Keyboard and controller work at the same time, with nothing to switch; only the on-screen hints follow the
device used last. The left stick gives the push its direction and strength; at full tilt it pushes exactly as hard as a
key (PLAN 14). The controller rumbles when the marble hits something or lands, never for rolling alone (tried: annoying). The keyboard is the tuning baseline: a course must be beatable, and interesting, on `WASD` alone.
One hand rolls and the other looks (G-118): `WASD` and the left stick roll; the arrows, the right stick and the mouse turn and tilt the camera. `C` or a click
of the right stick swings it back to the course's own view (PLAN 16): along the course at the last checkpoint taken, or the start.

---

## 4. Difficulty philosophy

The lesson of the first playtest of levels 2 and 3 (G-017): **static geometry can be crawled.** With a
strong push, a release brake and reverse braking, a careful player can take any static section slowly.
Narrowing a bridge makes that crawl more tedious, not more interesting.

Difficulty therefore comes from, in order:

1. **Commitment** — moves that cannot be taken slowly: a gap that needs speed, a drop onto a small
   landing, a steep climb that rolls you back if you stop, a downhill gate where braking too late and
   braking too early both fail.
2. **Speed** — sections that give the marble speed and then ask a question at that speed: gates,
   chicanes, holes and turns placed where the marble arrives fast, with a braking point the player
   must find.
3. **Timing** — moving pieces: a shuttle that is only there sometimes, a spinner sweeping a platform,
   a lift. Waiting is allowed; waiting should be short, readable and part of the rhythm.
4. **Precision** — narrow bridges, small pads, tight gaps. Used sparingly, as seasoning and as the
   expert layer, never as the whole course.

### The crawl test

Every section must pass this test in playtest: *if the player crawls it as slowly as possible, is it
still interesting, or does it become trivial or tedious?* If crawling trivialises it, add commitment,
speed or timing — do not just narrow it. If crawling is the intended solution (a rest beat, a first
teaching section), that is fine and should be deliberate.

### Difficulty numbers

Starting points for tuning, from the current feel (§3) and the level 2/3 rework. These are hypotheses
for playtests to correct, not constants:

| Lever | Easy | Medium | Hard | Expert / avoid |
|---|---|---|---|---|
| Bridge width | 2.0 m | 1.4 m | 1.1–1.2 m | 0.9–1.0 m; below that it is a plank, a section of its own |
| Gate gap (between blocks) | 1.8 m | 1.4 m | 1.05–1.2 m | 1.0 m (zero margin) |
| Gap crossed with a jump (G-120; level 3's) | 1.8–2 m (3 m/s) | 3 m (4.5 m/s) | 4 m with a 0.6 m drop (5 m/s) | over 4.5 m on the flat needs near top speed |
| Gap rolled off without a jump (drop 0.8 m) | 1.0 m (~2.5 m/s) | 1.4 m (~3.5 m/s) | 1.8 m (~4.5 m/s) | over 2.2 m needs near top speed |
| Climb slope | 14° (level 1) | 18–21° | 26–27° | over 30°: push barely wins, rollback loops |
| Descent slope into a question | 14° | 18–21° | 24° | steeper needs a long, clear braking zone |
| Turning pad | 3 × 3 m | 2.2 × 2.2 m | 1.8 × 1.8 m | 1.5 × 1.5 m with an offset exit |
| Goal pad platform | 3.5 m wide | 2.5 m | 2.2 m, overshoot falls | smaller than the goal pad itself |
| Mover period | 6 s, long dwell | 4 s | 3 s, short dwell | under 2.5 s reads as random, not timing |
| Course length | 30–40 s | 45–60 s | 60–90 s | over 90 s needs checkpoints |

Speeds with the handling of G-113, from the user's best runs (2026-12-24): 5.5–6.5 m/s on flat sections, 7–9 m/s after the long
descents. A lane left open along an edge is found and taken at full speed, past every obstacle beside it: close
obstacles out to the edge (the peg rows of level 5, the block field of level 3).

Slope physics behind the climb numbers: rolling up a slope decelerates at about (5/7)·g·sin θ, which is
1.7 m/s² at 14°, 2.5 at 21°, 3.1 at 26° — against a 5 m/s² push. At 26° the marble climbs steadily, but
rolls back if the player lets go; that is the intended tension, and the run-up should let momentum help.

### Fair failure

- A fall should be explainable in one sentence: "too slow for the gap", "braked too late", "mistimed
  the shuttle". If the player cannot say why, the section is unfair or unreadable.
- The hardest single move belongs early, or after a checkpoint. A late fall must not cost a full
  restart of a long course (Step 10.3).
- Every hard move has a visible alternative or a recovery where that fits: a side bridge past a gap,
  a wide landing under a drop, a rest pad after a timing section. Risk/reward routes are better than
  single-solution bottlenecks.
- No blind drops: the landing, or at least its edge, is visible before the player commits.

---

## 5. Level design principles

1. **One idea per section, teach → test → twist.** Introduce a piece safely (wide, slow, recoverable),
   then ask it at speed or offset, then combine it with a previous idea. Level 1 teaches bridges, blocks, drops, bumps and holes safely (G-018); a mover level teaches the shuttle over a short drop before asking it over a long one.
2. **Rhythm: tension and rest.** Hard sections are separated by short rest beats — a wide landing, a
   gentle ramp — where the player breathes and reads the next section. A course that is all tension
   reads as noise; a course that is all rest is the crawl problem.
3. **Sightlines first.** Design from the follow camera, not from the top-down plan. Check: can the
   player see the next decision, the landing, and the moving piece's phase, from where they must decide?
   The fly camera (`F`) is a design tool, not the player's view.
4. **Shortcuts, not forks** (G-099). A course is one line with small, risky skips along it: a tight lane
   past a block, a ledge beside a hole, a corner cut. Each is in view before the player commits and saves a
   second or two. Separate long routes were tried on level 3 and rejected: the split diluted the course and
   its "hard" route was too easy. Hard means very good control in tight spaces, speed, or timing. This
   gives replay value: first finish cleanly, then take the skips. The gold time (§9) needs them, or a
   near-perfect run without them.
   **A jump on the main line needs no way round it** when it is easy: the jump is faster too, so nobody takes the way round and there is
   nothing to choose (level 2, user playtest 2026-12-26). The shortcut has to be the harder one.
   **Movers don't stop the main line** (user direction 2026-12-21): a shuttle or spinner on it can be passed
   without stopping when timed well; a mover that has to be ridden must pay off, as a
   shortcut does. A slow, safe lift beside level 4's climb was never worth taking (user playtest 2026-12-21).
5. **Checkpoints at section boundaries**, once they exist: after a hard move, before the next idea.
   Not inside a move, and sparse, so falls keep costing something: one, about halfway, on an 85 m
   course like level 3 (user playtest 2026-12-19, G-101). A checkpoint is a line across a flat platform,
   centred on it and spanning its whole width (PLAN 10.8a, user direction 2026-12-20): no line misses it,
   and every run takes it at the same place, so splits compare. Put it where the course runs straight.
6. **Start, checkpoints and finish are readable at a glance** (§8). The finish is a line like a checkpoint
   (user decision 2026-12-20, supersedes the round goal pad): a gate across its platform's middle, told
   apart by its checkered flags and checkered line, so it can't be missed either. Overshoot after the line
   costs nothing; a deck too small to stop on still risks flying over the line before reaching it.
7. **Length is a difficulty lever.** 30–40 s teaches, 45–60 s tests, 60–90 s is a full course with
   checkpoints. Longer than that is a different game mode (endurance / seeded), not a normal course.
8. **Name courses for their idea.** "First steps", "Switchbacks", "The Gauntlet". A name is a promise
   about what the course asks; if the name does not fit, the course is probably two courses.
9. **New pieces arrive slowly**, a few per course, each taught before it is combined (§7): level 3 adds
   banked walls to the blocks, holes and gaps; movers, lifts, spinners, pegs and rails start in level 4.

### Level file conventions

Levels are TOML pieces with comments (G-008). Keep the comments as design documentation: each section
comment says what it asks of the player and the key numbers (widths, slopes, gaps), as levels 2 and 3
now do. A level file should be tunable by editing numbers, without a rebuild (`--level <path>`).
A redesign that changes a course's times (not a small tune) bumps the `revision` key in its level file
(PLAN 10.9; it was in `game/src/courses.hpp` before): saved bests and ghosts from the old layout are then dropped.

---

## 6. Pieces and obstacles catalogue

Status: ✅ exists · 🚧 Step 10 · ⏳ later. Cost is engine work, not level work.

### Existing

| Piece | Gameplay | Notes |
|---|---|---|
| Platform ✅ | Ground, bridges, pads | Maple planks; width is the precision lever |
| Ramp ✅ | Climb, descent, speed | Direction is axis-aligned; slope is the commitment lever |
| Block ✅ | Obstacle, gate, wall | Walnut; square corners catch the marble — that harshness is a design tool |
| Hole (composed) ✅ | Fall hazard in a platform | Four slabs around a gap; no new code |
| Speed bump (composed) ✅ | Hop, unsettle | Low wide block, 0.1 m (the lowest a level file allows): lifts a fast marble for a moment. 0.18 m stopped it dead or threw it over the next gate (2026-12-24); never just before a gate |
| Plank (composed) ✅ | Precision: narrower than the marble, so only its middle stays on (user, 2026-12-25); on the two easiest difficulties a little wider than it | Random courses: 1.3 / 1.1 / 0.9 / 0.42 / 0.3 m wide by difficulty |
| Spiral (composed) ✅ | Height: turns up a storey and out over the way in, so a fall only leads back (G-126) | Random courses |
| Gap (composed) ✅ | Commitment jump | Needs speed; pair with a side-bridge alternative |
| Staircase (composed) ✅ | Rhythm, drops, missing step | 0.3 m steps roll; 0.6 m drop is a small fall |

### Step 10 pieces

| Piece | Gameplay | Design parameters | Engine need |
|---|---|---|---|
| Mover / shuttle ✅ | Ride across a drop; timing | `travel` vector, period, phase, dwell at ends (smoothstep legs) | Kinematic body + separate entity/mesh; cherry wood (G-022) |
| Slider and gate ✅ | A block in the way for a moment; timing | A `[[mover]]` at least 0.6 m tall: a slider sweeps across the track, a gate comes up through a slit in it and goes down again | A slider is cherry; a gate enamelled steel in black and yellow stripes (§8), one piece |
| Lift ✅ | Ride up/down; timing, verticality | height, period, dwell | Same `[[mover]]`, vertical `travel` |
| Spinner ✅ | Sweeping arm; wait or dash | `length`, `speed` (°/s), `direction` (clockwise or counterclockwise), `angle`, one or two `arms` (none: a disk, below); arm 0.6 m tall, over the marble's centre, so it sweeps instead of being ridden; or 0.3 m, to hop: then the post stands beside a narrow lane and the arm comes along the track (in the middle of a wide pad it is rolled past, level 4) | Kinematic rotation; arm and hub of enamelled steel in black and yellow stripes (§8) |
| Peg ✅ | Round slalom, bumper deflection; **steel**, the metal fitting among the wood | `radius` (0.15 m default), `height` (0.6 m), spacing ≥ 1.4 m clear for the 1 m marble; steel bounces livelier than wood (restitution 0.7 vs 0.3) and grips less | Rounded cylinder mesh + collision; dark brushed steel, nearly new (fine brushing, a few scratches, a polished rim, a darker foot), with a sun glint and no mirrored surroundings, so pegs stand out against planks and sky (G-111) |
| Bumper ✅ | Throws the marble straight away from itself, as a pinball machine's; danger | `[[bumper]]`: `position`, `radius` (0.45 m), `kick` (6 m/s, set and not added, however gently it is touched). On its top it is an ordinary post. In the playground only so far | Cylinder collision; a red lamp that pulses, and flares at a hit, over a brass ring that shoots out; black post and foot |
| Golden star ✅ | Optional, off the safe line: fairly hard to collect, very hard to collect them all. A fall loses those taken since the last checkpoint; later they unlock marbles | `[[pickup]]`: `position`. Courses 1 to 5 have 1, 1, 2, 2 and 3 (playtested 2027-01-01), the playground five | No collision, swept touch, particles (PLAN Step 19) |
| Rail ✅ | Channel edge; catches slow, hops fast | length, height (0.15 m default: hopped straight on from roughly 2 m/s, an estimate), width, yaw, `rise` (its -Z end higher: a fence down a slope, both ends upright) | Box mesh/collision, a hull when it slopes; grain turned with the yaw (10.2e) |
| Checkpoint ✅ | Respawn point; section boundaries; splits | position, direction; a line across its flat platform (centred, its full width): a thin plain line with a rippling pennant on a thin wooden pole (no collision) at each end, pointing along the line, all red until taken, then green | Run state + line and flag drawing (10.3a, 11.4), swept line trigger (10.8a) |
| Finish line ✅ | End of the run; the last split | `[goal]` position, direction; a line like a checkpoint's: three rows of black and cream squares with a checkered flag on a thin wooden pole at each end | Swept line trigger (10.8a; a round pad before), look 11.4 |
| Banked platform ✅ | Banked turn, camber, funnel wall | bank ±45° about the long axis, through the top's centre line; pulls to the low side at 5/7 g sin(bank) | Rotated box (10.2e) |
| Halfpipe ✅ | Builds speed; walls to swing between | `position` (the bottom of its upper end), `radius` (3 m), `length`, `drop`, `direction`, and the angles its planks span, `from` and `to` (±80°): two pieces make walls without a floor. A missing floor must be longer than a downhill jump, or nobody rides the wall: 12 m at 8 m/s, 16 to 18 m at 9 to 10 m/s (level 5) | One tilted box per plank row, crossing its neighbours (17.4) |
| Bend ✅ | Curved track: an S, a C, a quarter turn | `position` (the middle of its near edge), `radius` (to the middle of the track), `angle` (degrees, positive to the right), `width`, `yaw` (its heading at the start). The push holds about √(5 × radius) m/s round it: 5.5 at 6 m; a rail round the outside lets it go faster. `drop` makes it fall evenly; `bank` (degrees) raises its outside between its ends, which stay level: 20° holds about 6.5 m/s at 7 m | Wedge boards laid across, one hull each, reaching past the seams so no groove is felt |
| Hill ✅ | A smooth hump; a fast marble leaves its top | `position`, `width`, `length`, `rise`, `direction`; level at both ends. Random courses: 7–11 m long, 0.09–0.13 of that high | Boards along a cosine, one hull each |
| Twist ✅ | Straight track that leans one way, then the other, like a corkscrew unrolled | `position`, `width`, `length`, `drop`, `bank` (how far, degrees), `rolls` (how often), `holes`, `direction`; level across at both ends. Random courses: at most 40° downhill, 28° on the flat, where a slower marble slides further | One smooth mesh, hulls along it |
| Board and holes ✅ | A labyrinth game's board: fall through, or weave round; hardest with pegs among the holes | `[[board]]`: `position`, `width`, `length`, `drop`, `direction`, and `holes`, each `[along, aside, radius]`; bends and twists take `holes` too. A curve with holes leans 24° at most, or the marble slides into them | Boards cut round each hole, bevelled inside |
| Loop ✅ | A vertical loop, taken at speed | `position`, `radius`, `width`, `shift` (how far over it comes out, more than its width), `direction`. The way up leans, so it carries a marble over that comes in straight: nobody can steer there | 48 boards cut from one smooth band, 3 hulls each |
| Disk ✅ | A turning floor that sweeps the marble along, off its side if it isn't steered against; a dark steel plate with a rim in black and yellow stripes (§8) | A `[[spinner]]` with `arms = 0`: `length` is its radius. The way across is where it turns forwards. A `[[peg]]` standing on one turns with it. A rolling marble gets only 2/7 of a turning floor's motion, which felt harmless: a drag of its own (`kDiskDrag`, at most 1.8 m/s²) adds to it (user, 2026-12-31). Random courses: 35 to 280°/s by difficulty | As a spinner's; its pegs are a second kinematic body, of steel |
| Falling track ✅ | The track falls away behind the marble, with all that stands on it: no crawling, no waiting. Insane random courses only | `[collapse]`: `ways` (the route, timed), `pace`, `head_start` (1 s), `lead` (1.5 s) and `catch_up` (0.8), so being ahead doesn't end the chase. Checkpoints stand, a breather. Steel rails get half as much time again: the marble can't push there (G-131) | Shapes switched off one by one; the falling is only drawn |
| Wire rail ✅ | A pinball machine's rail: the marble is guided, not challenged; it gets speed | `[[wire]]`: `position`, `yaw`, `drop`, `bank`, `mouth` (a funnel's width, 3.2 m long), `legs`, each `[length, angle]`. Pushing sideways does nothing on it, or steering would climb a wire; nothing bounces off it. The user's favourite (2026-12-29). Random courses: a ramp, an S, a bend, spirals, a snake, hairpins, an eight, and one way round and then the other; on Insane two or three short pieces with gaps to jump, as whole ones were "long and boring" there | Polished steel, brighter than the pegs' brushed one; cylinders along each wire |

Mover design rules:
- Motion is a deterministic function of tick time, with a dwell at each end so boarding is readable.
  A mover that never stops is a timing puzzle; a mover with dwell is a rhythm puzzle. Prefer dwell.
- The marble must be carried by friction, not glued: standing still on a shuttle should work, pushing
  against its motion should be possible, and jumping off early should keep the mover's velocity.
- Movers look different from static track (§8): a player must never guess whether a platform moves,
  or which way.
- Periods are tuned to the course rhythm, not realism: 3–6 s, and phases are set so a clean run flows
  without waiting, while a fall-and-retry does not soft-lock the phase.

### Later

| Piece | Gameplay | Why later |
|---|---|---|
| Curved channel turn | Banked 90° turns, the logo track | Curved mesh + collision decomposition; camera heading question |
| Funnel / bowl | Spiral drain, centre hole, orbit control | Concave collision; needs segment decomposition |
| Seesaw | Weight shifts the slope; timing + position | Dynamic/torque-driven piece, tuning risk |
| Surface types | Felt slows, polished varnish slides, rough wood grips | Per-shape material; readability of surfaces |
| Bumper peg | Elastic deflection, pinball energy | Material variant of peg; chaos must stay fair |
| Door / timed gate | Opens and closes a route | Spinner machinery covers most of this |
| Seeded generation 🚧 | A new course from the menu, by difficulty and seed (PLAN Step 15); endless / daily later | Runs of leaning, winding track, each a long descent and sections taken at its speed; curves head back to the start; one table (`kSizes`) sizes everything by difficulty; a theme decides two runs in three (Speed, Jumps, Timing, Precision or Height) and shows in the course's name; a test driver checks that both ways round a fork can be finished. Insane is still too easy (user, 2026-12-29): it needs other obstacles, not only smaller numbers (G-127) |

---

## 7. Course roster and progression

**Difficulty rating** (user decision 2026-12-21, PLAN 10.10): the user rates every course after playtesting it:
1 very easy, 2 easy, 3 intermediate, 4 expert, 5 insane. A course has no rating until then, and a layout change
that affects its difficulty needs a new one.
Very easy and easy courses are for everyone; intermediate is where it starts to ramp up (user direction 2026-12-21). The table's Difficulty column is the design target until it is rated.

A short, curated set first; quantity after the pieces exist. Each course introduces or tests one idea:

| # | Course | Idea | Length | Difficulty |
|---|---|---|---|---|
| 1 | First steps ✅ | Introduction, and the first jumps after the tutorial (PLAN 17.4): a hurdle with a way round it, bridges narrowing 1.6 → 1.2 m, slalom, a 1.2 m gap over a catch slab, a 1.5 m gap with a bridge beside it | ~50 m | 1 very easy |
| 2 | Switchbacks ✅ | Cutting corners (PLAN 17.4): gates at speed and a hurdle, two open corners each with a gap after it (2 m, then 2.5 m with a side bridge), two hurdles on a bridge, climb; shortcuts: a small pad inside each corner, two precise jumps past the corner and its gap; one checkpoint, halfway | ~72 m | 2 easy |
| 3 | The Gauntlet ✅ | The first course made for the jump (PLAN 17.2): a slalom of tall walls beside a lane of hurdles to hop, banked corner walls, a long U-channel, a wall-ride over a gap, a 3 m hole with a ledge round it, a 4 m gap, a bridge of low beams and gaps, climb; shortcuts: the hurdle lane, three pads past the wall-ride and the hole; two checkpoints | ~115 m | 2 easy |
| 4 | Full Tilt ✅ | Jumping with moving pieces (PLAN 17.4): a shuttle to jump onto and off in a 6.5 m gap, and two spinners with low arms to hop, between speed sections (descents, a hole, a chicane, a 3.5 m gap, a gated bridge, a banked corner, climb); shortcut: a small pad inside the corner; one checkpoint, halfway | ~95 m | 3 intermediate |
| 5 | Halfpipe ✅ | Speed from two real halfpipes (PLAN 17.4), round and downhill, their floors missing for 12 to 18 m so the walls have to be ridden, on one side, then the other; rows of tall steel pegs to weave, a dip, two spinners with low arms to hop, and an 11.5 m gap off a kicker straight out of the second pipe; shortcut: over the first pipe's low wall onto a narrow beam; one checkpoint, mid-course | ~210 m | 3 intermediate |
| 6 | The Funnel (working title) | Banked/channel/funnel ideas, combined | ~70 m | Hard |
| 7 | Gauntlet II (working title) | Everything, no new ideas, checkpoints | 80–90 s | Expert |

**The tutorial** (user, 2026-12-26; PLAN 17.4) comes before the courses and isn't one of them: rolling, the camera and the
jump, one at a time, each control named on screen until used. No clock or records. It starts by itself on the very first start, and can be
played again as the first entry of the menu's courses (user, 2026-12-26).

Progression: finish a course to unlock the next; all finished courses stay replayable for time/falls.
No grinding, no currency. Marbles are the reward: named looks, unlocked by gold medals and by collectibles found on the
courses (user, 2026-12-24; PLAN 18.6). They change nothing in play.

Difficulty curve across the set: each course's hardest move is a little harder than the previous
course's, and each new piece is taught safely in its first course before it is combined. A player who
finishes a course should feel ready for the next one's first section.

---

## 8. Aesthetics

### Art direction

Reference: the logo. Warm wooden track in dawn light, a clear glass marble with a coloured swirl, slate
and sky around it. The game should look like a crafted object photographed well, not like a tech demo
with wood texture applied.

- **Palette:** maple (light, warm) for track the player rolls on; walnut (dark) for obstacles and
  structure; cherry (red-brown) for what **carries or crosses**: shuttles, lifts and sliders, so motion is readable before it
  is observed; **black and yellow stripes** on glossy enamelled steel, never on wood, for what turns or comes up through the floor and will
  push the marble: spinners, disks, gates (user, 2026-12-31); **brass** for what reacts to the marble, with a red lamp where that is
  dangerous: bumpers; slate/sky for background and UI. Colour means something, consistently.
- **Wood:** procedural grain in object space, species by vertex colour, a satin varnish that follows the grain (G-006,
  A-105): the grain must stay visible with the sun straight on it. Boards differ (arches, ovals, uneven rings, a rare
  knot), but the floor stays calm enough not to distract from the marble (G-112).
  Grain direction should follow the direction of travel on track pieces where that helps reading speed.
  Cheaper grain is a known cost (PLAN Later); aesthetics work must measure, not just add.
- **Glass:** analytic sphere, refracted scene, seeded swirl (folded, striped ribbons round a core), tint (G-007, G-055). The marble is the
  hero object; lighting and background exist partly to make it read. Marble palettes are curated, not
  random RGB.
- **Lighting:** HDR, AgX tonemapping with a mild contrast and saturation look (vibrant, not washed out; A-105), PBR sun + soft shadows, procedural IBL environment. Time of day
  is a level mood lever later (dawn, noon, dusk) only if readability survives it: shadows must still
  show height and landing spots, which is gameplay information.
- **Environment:** courses float high in the sky, up among the clouds (PLAN 10.2h, 11.5, G-042): a deep blue sky, broken,
  fluffy clouds with height below (calm: they must not compete with the course), a bright haze band at the horizon, scattered clouds drifting overhead. The workshop panels and dark
  ground exist only in the reflection/IBL environment, never as visible floating rectangles (open question: the
  dark ground in reflections against a white deck below, PLAN Look and lighting). Supports, struts or brackets under platforms
  (visual only, no collision) would sell the crafted-object look and give height cues; background
  shapes must never be mistaken for track. Depth cues matter: a player judging a drop needs the shadow
  and the landing to read clearly.
- **Readability rules:** start, goal and checkpoints have consistent, distinct looks, seen from afar (PLAN 10.3a,
  10.8a, 11.4): the finish and the checkpoints are gates: a
  line across their platform with a flag on a thin wooden pole at each end, pointing inward (never steel: the marble
  rolls through the poles, so they must not look like a peg), the flags as on the HUD's icons. The finish has a checkered
  line and checkered flags; a checkpoint a thin line and pennants that turn from red to green when taken; danger edges
  are open and visible; moving pieces are colour-coded and their travel path is legible (rails, slots,
  or end stops); nothing decorative sits where a player might think it is solid, unless it is.

### UI and presentation

- HUD replaces the title bar (PLAN 10.3c, rudimentary; styled in Step 11): time, splits, course name, small and quiet, in a typeface and
  palette that match the wooden/slate identity. No HUD element may cover the marble's landing zone.
- Menus: course select with best time and medal per course (falls left out: less text, user 2026-12-22), marble seed/palette choice, settings. Keep the
  menu as crafted as the courses: black-grey slate in a thick walnut frame, crafted wood icons, dawn sky, the logo (user, 2026-12-31).
- Finish moment: a clear, brief celebration — time and medal, next-course
  prompt — without taking control away for long. Retry is one key, immediately.
- **Audio** (PLAN Track A; the rolling loop first, HANDBOOK G-049): glass rolling on wood tied to speed — a
  recorded loop, with another on the steel rails, that gets louder, brighter and faster with the marble and swells once in each of its turns (G-129) — then a soft knock for
  blocks/pegs, a deep thump for disks, a hollow steel knock for spinners and gates, a light steel tap for wire rails, a mechanical thunk with a short cling for bumpers, a whoosh/fall cue, a chime at each checkpoint and a short piano flourish at the
  finish (✅ A.3). Moving pieces sound in time with their motion and so telegraph it: spinners and disks as long as they turn, blocks, lifts and shuttles
  once a move (✅ A.4, G-130). A faint wind blows over it all, as we are high in the sky. Audio is gameplay information for timing pieces, not just atmosphere. No music that fights concentration;
  if music comes, it is quiet and optional.

---

## 9. Scoring, persistence and accessibility

- **Score is time, then falls.** Falls break ties but are shown nowhere in the
  UI (user, 2026-12-22). Best per course stored locally. Par times and medals (bronze/silver/
  gold) are set from playtest times once a course is stable, never guessed in advance.
- **Medals** (G-099, PLAN 10.5): every course gets a gold, silver and bronze time (set 2026-12-27 for the rebuilt courses, PLAN 17.4). **Gold** is hard: reached
  by taking the shortcuts, or by a near-perfect run without them. It rewards kept momentum and tight
  manoeuvres, and is never expected on a first try (user direction 2026-12-21). **Silver** is a fast, clean run.
  **Bronze** is what most players reach on a first finish or two, without the shortcuts, a fall included: its time allows
  one early fall and the slower, safer path, plus a small buffer (user direction 2026-12-21).
- **Race ghost** (G-107, PLAN 10.7): the best run replays as a faded copy of the player's marble on the run
  clock, so a retry races a line, not a number. Best runs only; the menu toggles it.
- **Splits** (PLAN 10.8b, 11.1): the HUD lists the checkpoints and the finish for the whole run (on a slightly see-through plate), all of them
  all the time, a red flag beside each checkpoint's, green once taken, and a checkered one beside the
  finish's (user, 2026-12-22 and 2026-12-25). Checkpoints are listed on every course, best or not, numbered when there
  are several, and a missed one says "missed", or "skipped" on a random course, where that is allowed (G-119). So the player
  always knows their pace (user, 2026-12-22; before, a split showed for 4 s): the best run's time there until
  crossed, then the difference to it ("-1.23 s" green ahead, "+0.45 s" red behind, "0.00 s" grey even), ghost drawn
  or hidden; the finish card shows the split against the previous best under the time, once (user playtest 2026-12-20). Both times are
  compared as shown, to the hundredth, so a split never disagrees with the times on screen.
- **Fair records** (G-108): a run with the marble's dynamics tuned in the debug panel saves nothing (no best,
  ghost or unlock), so every record is set with the shipped feel.
- **Persistence:** unlocked courses, best times/falls, marble seed/palette, settings, the best run's ghost. Local file, no
  account, no network.
- **Accessibility and options, designed in, not bolted on:** remappable keys, camera distance/
  pitch options, reduced motion for camera smoothing, colour-blind-safe distinction for moving pieces
  (shape/motion as well as colour), and an assist option (stronger air control or slower movers) that
  is recorded with the run if it affects comparability. Difficulty should be adjustable without making
  the default course design timid.

---

## 10. Playtest and tuning process

Every course and piece goes through the same loop:

0. **Try the piece in the playground** (`taw --playground`, G-021): every piece has a station there, so
   its feel and numbers are tuned in isolation before a course depends on them.
1. **Build the section** in a level file, with comments stating the intended move and numbers.
2. **Crawl test:** take it as slowly as possible. If it trivialises, redesign (§4).
3. **First-try test:** a fresh run should fail in explainable places, not everywhere. Record where
   falls happen, how many, and the time — not just "too easy/hard".
4. **Mastery test:** a clean run should feel flowing, with a line worth optimising. If the fastest
   line is degenerate (skipping sections unintentionally), either embrace it as a shortcut or close it.
5. **Record it:** difficulty findings go in HANDBOOK (`G-` entries), numbers in this document's tables
   are corrected, and PLAN step status is updated. A tuning change without a recorded reason will be
   re-litigated later.
6. **Verify:** self tests for new pieces (a mover carries the marble, a checkpoint respawns, a peg
   deflects), the OS's verify wrapper (`tools/verify.sh` / `tools\verify.ps1`), CI green, and a visual check — rendering changes need eyes, not just
   exit codes.

Targets to start measuring against: a medium course takes a new player a few falls and under two
minutes to first finish; a hard course takes more falls but each fall teaches the next attempt; an
expert course is finishable cleanly by its designer. If first finish takes much longer, the course is
teaching badly, however good it feels to its designer.

---

## 11. Implementation order

Mapping to PLAN.md steps; engine work only where a design need pulls it:

| Step | Design goal | Engine work it pulls |
|---|---|---|
| 10.1 ✅ | Levels 1–3: easy introduction, then commitment and speed with existing pieces | None (data, CMake list, self test) |
| 10.2 ✅ | Timing: movers, spinner, steel pegs, rails and banked platforms | Kinematic bodies, mover entities, cylinder mesh/shape, conductor material, SSR, dynamic reflection probe |
| 10.1c ✅ | Level 3 rework: flow, banks, small shortcuts (G-099) | None; level data |
| 10.3 🚧 | Checkpoints, HUD and course menu (rudimentary), progression | Run state, debug menu (Dear ImGui), own game UI (text, HUD, menus), persistence |
| 10.4 ✅ | Level 4 ("Full Tilt") that cannot be crawled: speed sections with a sideways shuttle and fast spinners (pegs, rails and banked turns as track pieces are course 5) | None beyond 10.2/10.3; level data and tuning |
| 10.6 ✅ | Level 5 ("Halfpipe"): the downhill course — long descents, steel pegs at speed, two spinners, ramp-built halfpipes, one mid-course checkpoint | None; level data and tuning |
| 10.5 ✅ | Medal times per course, from playtests (§9) | Level keys, finish card, menu, progress |
| 11 ⏳ | Aesthetics pass: colour coding, supports, environment, HUD, finish moment | Materials, background, UI rendering |
| Track A ✅ | Audio: rolling loop, impact knocks, checkpoint chime, finish piano, moving pieces, wind | Kiln audio module |
| Later | Curved channel, funnel, seeded courses | Input, procgen, generator |

Each step is one or more PRs, each building, running and showing a result, with PLAN/HANDBOOK/README
kept in sync (AGENTS.md). Design changes that need engine work are planned here first, then broken
into PLAN steps.

---

## 12. Open questions

Decisions for the user, to be recorded in HANDBOOK when made:

1. **How hard is Taw, really?** A challenging game for a patient player, or a cozy marble run with
   hard optional lines? This sets every number in §4 and whether medals/pars are strict.
2. **Course length and checkpoints:** are 60–90 s courses with checkpoints the ceiling, or is an
   endurance/seeded mode wanted later?
3. **Camera:** the player can turn it (G-114). Still open: courses designed around one heading forever, or turning courses with a following
   camera once movers/channel turns exist?
4. **Theme breadth:** one workshop/dawn identity for all courses, or themed sets (kiln yard, night,
   winter) with palette and lighting changes?
5. **Rewards:** medals ✅ decided 2026-12-19 (gold/silver/bronze times, G-099, §9); marbles as
   unlocks ✅ decided 2026-12-24 (user): earned with a number of gold medals or of collectibles; which and how many is open (PLAN 18.6). A hidden reward for beating the creator's time on a course (user idea
   2026-12-21): a secret medal per course (PLAN 10.5), a green marble
   under a crown, in the user's own image (2026-12-22); a special marble for all of them is a later idea.
6. **Audio priority:** ✅ decided 2026-12-14: the rolling sound now (PLAN A.1), impacts next (A.2); goal and
   mover sounds after, since timing pieces benefit from audible telegraphs. Each sound starts from a clip,
   compared by ear as rendered variants (G-049).
7. **Seeded generation:** a daily/endless mode from the piece catalogue, or hand-made courses only?
8. **Difficulty rating:** ✅ decided 2026-12-21, a 1-5 rating per course (§7, PLAN 10.10). Whether the unlock
   order follows it is still open.
9. **Golden stars** (user, 2027-01-01, PLAN Step 19): fairly hard to collect, and very hard to collect them all. Courses
   1 to 5 get 1, 1, 2, 2 and 3; four or five need a longer, more complex course. A fall loses those taken since the last checkpoint. Later they count towards new marbles. No currency (§7) stands. A key that opens the finish stays an idea.
