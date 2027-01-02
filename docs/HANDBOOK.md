# Taw Handbook

A log of the decisions and findings for Taw and the Kiln engine that matter later.

**Rules** (AGENTS.md, Workflow step 4):
- **About the game and the engine only:** design, architecture, code. How we work (PRs, reviews, CI, documents) goes in
  AGENTS.md or the workflow file, with its reason.
- **Selective.** An entry is for a decision someone would otherwise argue about again, or a finding that would take
  time to rediscover: an architecture or design choice and why, a dependency, a library or driver quirk, a significant
  measurement. Implementation details belong in code comments, tuning values in the code, PLAN or GAME_DESIGN, review
  fixes and step bookkeeping in commits and PRs.
- **Short:** a few lines: the decision or finding, why, and what it supersedes.
- **Trials wait for a verdict.** While the user is trying something out (a clip, a value, a look), log nothing; once
  they have tested it and decided, log the outcome if it is worth logging.
- **Append-only, with trim passes.** Add entries at the bottom of their section, dated `YYYY-MM-DD`. To change a
  decision, add an entry that supersedes the old one by ID instead of editing it. Exception: a trim pass may
  delete superseded or overly detailed entries when a surviving entry absorbs their IDs (A-091 precedent).

IDs: `G-` game design, `A-` architecture and tooling, `F-` findings. IDs are never reused. On 2026-12-17 the log was
trimmed from about 200 entries to the ones below (A-091): an entry's **Absorbs** line lists the old IDs it now
covers, so every ID cited in code and docs still resolves here; the full original text is in git history.
Trimmed again on 2026-12-20: G-100–G-106 condensed into G-099, and A-092/F-009/F-051/F-052 absorbed by their
parent entries above. On 2026-12-26 the entries about how we work went (A-091).

---

## Game design decisions

### G-001 · 2026-12-10 · A glass marble on wooden courses; Taw and Kiln
**Absorbs:** G-002.
**Decision:** the player rolls a glass marble through wooden courses. Glass shows reflection and refraction (a steel
ball would only reflect); wood is a warm contrast and suits procedural patterns. The game is **Taw** (the shooter
marble), the engine **Kiln** (glass marbles are made in one).

### G-006 · 2026-12-11 · Wood: procedural grain in object space, varnish as a clear coat, footprint-filtered
**Absorbs:** F-023, G-050, A-092.
**Decision:** wood gets its look from `wood.frag`, not textures: growth rings about a tilted pith axis, noise-distorted,
with fibres and pores, from the object-space position (the pattern needs no UVs and is continuous across a piece's faces; the
vertex UV is still read to rotate the grain by the piece's yaw, A-092). Species
set the vertex color; plank seeds vary each plank; the varnish is the clear coat (A-042). Feature sizes are scaled to
the game's oversized pieces (rings ~2.5 cm apart): real-world sizes are sub-pixel at camera distance and vanish.
**Filtering (G-050):** rings are averaged over the pixel footprint (analytic Jacobian, the procedural form of texture
filtering); fibres, pores and metal marks fade to their mean. Plain fade curves were rejected in playtest (erased grain,
or still shimmered).
**Cost:** the grain pattern is most of the scene pass (PLAN Later: a cheaper grain).

### G-007 · 2026-12-11 · Glass marble: analytic sphere, refracted scene copy, seeded vanes
**Absorbs:** G-005 (marble part), F-024, F-025, G-046, G-048.
**Decision:** `glass.frag` intersects the exact sphere (no facets), splits reflection and refraction with exact
dielectric Fresnel, marches the interior (48 steps, object space, so the swirl rolls with the ball) and reads the
scene color copy where the exit ray meets the scene depth. The look (2–4 twisted vanes, palettes, tints, core) comes
from a 32-bit seed, decoded identically on CPU and GPU.
**Findings:** Schlick's Fresnel doesn't vanish at IOR 1 (bright rim), so glass uses the exact form; a march step longer
than a vane is thick turns vanes to speckle. Sky pixels of the copy are used as they are (substituting the lighting
environment made the marble look opaque against the sky, G-046). At depth edges the fixed-point search can straddle
the edge, so samples are blended by depth mismatch instead of hard-validated (a hard switch drew a seam, G-048). The
ball-lens inversion is physical and kept (user, 2026-12-14). Full-plane vanes were rejected: they read as painted
plastic.

### G-008 · 2026-12-11 · Levels are TOML files of pieces, with open edges
**Absorbs:** G-005 (level part).
**Decision:** a level is a hand-edited TOML file of pieces (`[[platform]]`, `[[ramp]]`, `[[block]]`, later movers,
spinners, pegs, views), so levels are tuned without a rebuild. Edges are open: falling below the kill height respawns.
Every unknown key, wrong type or bad value fails the load with `file:line:column`. A seeded generator, if it comes,
outputs pieces.

### G-013 · 2026-12-11 · Marble physics: real gravity, near-real rolling resistance, a release brake
**Absorbs:** G-009, G-010, G-011, G-012.
**Decision:** the marble is a Jolt dynamic glass sphere (r 0.5 m, 2500 kg/m³; friction 0.5, restitution 0.3 on wood).
After four playtests: a contact torque gives near-real rolling resistance (0.2 m/s² + 0.05/s × v), so slopes roll
freely; a **release brake** (1.0 m/s² + 0.4/s × v, on near-flat ground with no push) stops the marble when the player
lets go; spin about the contact normal decays at 3 rad/s² (Jolt's point contact can't resist it). The push is
4 m/s², fading out at 7 m/s. Stronger gravity was offered and declined: falling feels right.
**Rejected:** angular damping (exponential decay creeps on forever and slows spin in the air); one resistance law for
both slopes and stopping (it can't do both).

### G-014 · 2026-12-11 · Controls: keyboard, camera-relative with a fixed heading, assist and reverse brake
**Absorbs:** G-003, G-004.
**Decision:** keyboard first (arrows roll, `R` restarts, `Esc` quits; mouse and gamepad later). The camera keeps one
heading per level (`camera_yaw`), so the arrows always push in the same screen direction; a camera that turned with
the motion would rotate the controls mid-roll. Controls must feel immediate, so torque alone isn't enough: 0.75 of
the push is a direct force (and the only air control), and pushing against the motion adds up to 2 m/s² of braking.

### G-015 · 2026-12-11 · A run: clock from the first push, falls counted
**Decision:** the clock starts on the first push and stops on the goal pad; a fall respawns the marble and counts, with
the clock still running; `R` restarts the run.

### G-017 · 2026-12-12 · Difficulty comes from commitment, speed and timing, not narrow geometry
**Absorbs:** G-016, G-036.
**Finding:** static courses were far too easy: with the brakes any static section can be crawled, and narrowing a
bridge only makes the crawl tedious. **Decision:** difficulty comes from moves that can't be crawled (downhill gates,
gaps needing ~4 m/s, small pads, steep climbs) and from timing (movers, spinners), so moving pieces come before more
static ones. Levels 2 and 3 were reworked that way and playtested complete (G-036). Checkpoints come before any
longer level (G-016).

### G-018 · 2026-12-12 · Level 1 is the introduction: easy, one idea at a time
**Decision:** level 1 stays easy and teaches one idea at a time (bridges that narrow, a block, a drop, a bump, a hole
to roll round); nothing in it needs speed or timing. Commitment arrives in level 2.

### G-021 · 2026-12-12 · A playground level for physics and handling
**Decision:** `playground.toml` (`taw --playground`) lays out every piece as side-by-side test stations (slope,
bridge and gate ladders, jumps, movers, spinner, pegs), so feel is tuned by comparison. `--test-scene` stays for
rendering and materials.

### G-022 · 2026-12-12 · Movers: one piece, eased legs, carried by friction with extra grip
**Absorbs:** G-020, G-023.
**Decision:** shuttles and lifts are one `[[mover]]` (a `travel` vector, period, dwell, phase), eased between dwells,
its position a pure function of run time (identical replays). On a moving surface the marble's resistance and brakes
act relative to the surface (F-033), and the release brake grips harder (`kMoverGrip` 2.0 m/s²), so a released marble
rides without balancing. Playtested and liked (G-023). Cherry wood marks movers.

### G-025 · 2026-12-12 · Follow camera: no look-ahead rolling forward; backing up pulls back
**Absorbs:** G-024, G-026.
**Decision:** a velocity look-ahead jerked the camera on sudden stops (near motion sickness), and smoothing it made it
drift past the marble instead, so there is none while rolling forward. Backing up towards the camera, the view pulls
back and pitches a little (36° against 27°) so the marble can see where it's going. Both are driven by smoothed
velocity, so a bounce doesn't flip the view.

### G-027 · 2026-12-12 · Spinner: a start angle, an arm above the marble's centre
**Absorbs:** G-028.
**Decision:** `[[spinner]]` arms turn at `speed` with an explicit `direction` string (room for other motion later) from
a start `angle` (what an author pictures). The arm stands above the marble's centre so it pushes rather than lifts.
**Finding:** the angle wraps at 720°, not 360°: a quaternion changes sign over one turn, and a −q→q jump between ticks
could read as a whole turn in Jolt's kinematic velocity or the renderer's slerp. Playtested done.

### G-029 · 2026-12-12 · Steel pegs: a conductor material and a livelier bounce
**Absorbs:** G-035; G-020 (steel part).
**Decision (user):** pegs are turned steel, not wood, with a physically based conductor model (A-053). They are their
own static body with friction 0.3 and restitution 0.7 (Jolt combines by maximum, so the marble bounces livelier off
steel than off wood's 0.3); playtested and kept (G-035). The turning tangent is derived in the shader, so each peg is
its own draw.

### G-034 · 2026-12-12 · Polished steel needs real reflections of the floor
**Absorbs:** G-030, G-031, G-032, G-033.
**Finding:** four finish rounds (mirror, satin, in between and darker, shorter floor reach) all failed for one reason:
a peg's side mirrors what is below the horizon, and the only choices were the environment's dark ground (black pegs)
or a flat floor proxy (tan pegs that read as a tint, not a reflection). **Decision (user):** polished steel (roughness
0.06) with real floor reflections through screen-space reflections (A-062).

### G-037 · 2026-12-13 · SSR alone can't make steel read right; plan a reflection probe
**Absorbs:** G-038, G-039, G-040.
**Finding:** with SSR the pegs mirror the floor where it is on screen, but at low cameras most reflection rays leave
the screen, and every fallback colour failed the same way (near-black, pale sky, flat tan). The marble's analytic
proxy also has no swirl. **Decision (user):** close SSR as the interim step and add a dynamic reflection probe for
metal (A-065), with SSR as the near-detail layer.

### G-042 · 2026-12-14 · Visible sky: up among the clouds; the environment cube stays for lighting
**Absorbs:** G-041.
**Decision (user, while tuning):** the background is a blue sky with a cloud sea below and a haze band at the horizon,
drawn analytically (A-074). The environment cube keeps its workshop panels and dark ground, which IBL and the
reflection fallbacks need. **Open:** glass and steel still reflect that dark ground while the visible world below is
white cloud (PLAN Later).

### G-043 · 2026-12-14 · Probe playtests: the remaining peg artefacts were probe sampling
**Absorbs:** G-044, G-045, G-047.
**Finding:** each artefact the user found in the probe reflections had a sampling cause, each fixed in turn: a white
box on the big peg's cap (the 256² probe magnified; probe LOD floored at roughness 0.15), a pale band down the side
(SSR switched off for rays towards the camera, and the probe's own floor image occluded by the peg; A-077), a wedge
where SSR found no floor (floor exits; A-077), and streaks close up (a cylinder's footprint in the probe is a thin
ellipse: footprint sampling along it, G-047, see F-046). Accepted on 2026-12-16 (F-052).

### G-049 · 2026-12-14 · Rolling sound: a generated loop, volume and a little rate follow speed
**Absorbs:** G-052, and two rolling-sound entries that had reused the IDs of the probe and glass entries (their citations now say G-049).
**Decision (user, by ear):** a seamless loop of a generated clip whose volume and playback rate follow the marble's
rolling speed relative to the surface; silent in the air. Physical modal synthesis ("metallic, laser") and a noise
model fitted to a recording ("firecracker") were rejected by ear, as was random read-head variation; spectral metrics
didn't predict the verdicts, so sounds are judged in the game, not offline. Playtests pushed the mapping late and
narrow: the gain rises steeply (∝ v^2.25) and the rate spans only about 0.8–1.1×, or the marble sounds faster than it
is. The clip character, not the mapping, was the ceiling. Values are in `game/src/sounds.hpp`.
**Source:** the clips are generated by us (project audio); no third-party licence applies.

### G-054 · 2026-12-18 · Impact sounds per surface, by push direction, pitched by size; rolling ramps earlier
**Decision (user, by ear; supersedes G-049's rolling mapping):**
- **Takes:** three per surface (walnut: blocks and spinner hubs; steel: pegs; floor planks: everything else, the
  cherry spinner arms included), never repeating the last one. Steel and walnut are damped at load
  (`kiln::damp()`), steel also plays at half volume.
- **Which surface:** being within 5 cm of a piece isn't enough. A marble that falls off a block lands on the floor
  beside it, and knocked in walnut. The impact's push must also point away from the piece, within 32° (a real hit is
  tilted at most ≈ 27° by friction; that landing is ≈ 50° off).
- **Pitch by size,** fixed per knock (a per-voice playback rate): pegs by radius, walnut by thickness. A pitch that
  follows the piece doesn't sound synthetic, unlike one that follows the speed (G-049). The thin peg pitched above
  the take sounded shrill, so steel never plays higher than recorded.
- **Thresholds** were raised (wood 2.5 m/s, steel 1.2): knocks fired on too many small bumps.
- **Rolling:** with the new take the volume rose too late to feel in sync, so it ramps earlier (∝ v^1.6, rate
  0.7–1.1×, 8 ms glide) at a lower maximum.

Values are in `game/src/sounds.hpp`.

### G-099 · 2026-12-19 · Small risky shortcuts, not forks; medals reward taking them
**Absorbs:** G-100, G-101, G-102, G-103, G-104, G-105, G-106.
**Trimmed (2026-12-20):** the level 4/5 playtest iterations these covered (course reworks, checkpoint/bridge
tuning, finale and teach-peg placement) are in git history; the standing rules live in GAME_DESIGN.
**Decision (user, after playtesting a level 3 built around a big fork):** a course is one line with small risky
shortcuts or skips along it (a tight lane, a ledge beside a hole), not two separate routes: on the fork the "hard"
route was too easy and the split diluted the course. Hard means very good control in tight spaces, speed, or
timing. Each course gets a gold, silver and bronze time: gold needs the shortcuts, or a near-perfect run without
them; silver is normal difficulty; bronze is what most players reach. Difficulty and length ramp up slowly from
level 1, which stays easy, and new pieces arrive a few per course: level 3 adds banked walls only; movers, lifts,
spinners, pegs and rails come from level 4. Medal times are set from playtests once a course is stable (PLAN 10.5).

### G-107 · 2026-12-19 · The race ghost replays the best run, as a faded copy of the marble
**Decision (user):** a course's best run (time, then falls, as `progress.toml` judges it) is recorded and replayed
as a ghost beside the player on the run clock: best runs only, `G` and a menu entry toggle it (saved, on by
default; in its own `settings.toml` since the review of PR #115, so a setting change never rewrites the records). It looks like the player's own marble, transparent: `glass.frag` blends its result with the unrefracted
scene copy at opacity 0.5 (the draw colour's alpha) and tints it a cool blue (its rgb; 0.35 untinted read too
faded in play), drawn before the marble so the marble always shows over it,
and after the shadow map and the reflection probe so it casts no shadow and never shows in reflections.
**Why recorded poses, not inputs:** replaying inputs needs bit-exact physics across runs and builds; 30 Hz poses
(position and rotation, a cut flag on respawn, ~0.5 MB for the 10-minute cap) are robust and sub-centimetre at
normal speeds. Movers are not synchronised: the ghost may pass through one met in another phase (PLAN 10.7).

### G-108 · 2026-12-19 · Records wiped; runs with tuned marble dynamics save nothing
**Decision (user):** every course's revision went up by one, so every saved best and ghost is dropped on the next
load (courses stay finished: nothing relocks). From now on, a run during which the debug panel's marble tuning
(push, top speed, assist, reverse, brakes, rolling resistance) differs from the shipped values is marked tuned
for the rest of the run, even if the value is put back: its finish records no best, ghost or unlock, and the
finish card says "Tuned run: not saved". Camera and sound tuning don't mark a run: they can't make it faster.
**Rollback safety (review of PR #115):** from this change on, a best or ghost from a *later* revision than the
build's own is kept and written back untouched, so a future build never destroys a newer build's records that
are on disk when it saves (saves aren't locked across processes: one written at the same moment as another can
still be lost, as for any record; BUGS.md, "Course switching and runs"). Builds
from before this change (main before PR #115, older branches) still drop them and save over the file on course
entry: open the profile with one of those only after backing up `progress.toml` and `ghosts/`.

### G-055 · 2026-12-22 · Marble interior as thin sheets; turned steel; the probe only near its anchor
**Decision (user, approved in the game):** the marble's ribbons, core and threads are thin sheets whose crossings with
the ray are solved for (supersedes G-007's 48-step march): sharp at any distance, no jitter, room for stripes. The glass
adds the far side's inner reflection, dispersion and focused sunlight, all from its index and Abbe number, not tuned.
**Steel (supersedes G-034's mirror finish, roughness 0.06):** a light turned finish; a near-perfect mirror of wood read
as copper. Keep the anisotropy and roughness even over a piece: they bend the reflection, so a slow pattern in them
reads as dents.
**Probe (amends A-065):** one image taken beside the marble is wrong far from it: distant pegs mirrored a huge, moving
marble. It fades out 3.5–8 m from its anchor to a reflection that doesn't depend on the marble. That fallback needs the
floor's sky sheen (Fresnel); plain albedo turned the pegs orange, as in G-034.

### G-111 · 2026-12-22 · Pegs are dark brushed steel that doesn't mirror the scene
Supersedes G-034's polished steel and the look (not the bounce) in G-029.
**Decision (user):** polished pegs took on the colours of the planks and the sky and were hard to see on the courses.
`brushed_steel.frag` gives them a dark grey of their own, brush marks, the sun's stretched highlight, and the
environment as a sheen with most of its colour removed. **Tried:** a rougher conductor still showed the sky (bare metal
has no colour but its reflection); matte iron on the default material looked flat; brighter steel was lost against the
clouds. No screen-space march or probe: the game no longer draws with `metal.frag`, the shader behind the GPU hang
(F-057).

### G-112 · 2026-12-23 · Wood grain: varied rings from a repeating field, with relief
Supersedes the pith in G-006. **Finding:** the pith sat within 0.45 m of the mesh's origin, and a level is one merged mesh:
boards far from the origin had only straight, even lines. The shader can't tell where a board's middle is, so the rings
are now contours of a smooth field that repeats in space and wanders along the grain: arches and ovals on any board.
**Decision (user):** fewer, uneven rings, some faint and some strong, but calm: a stronger version distracted from the
marble. The rings also tilt the normal, which keeps the grain visible in the sun's glare.
**Filtering:** rings are averaged over the footprint once; a second fade on top smudged fine grain on the ramps.

### G-113 · 2026-12-24 · Easy handling before exact realism, and one handling and camera for every level
**Decision (user, playtests of the generated courses):** striving for exact realism kills the fun. A stronger push (5 m/s²; 6 lost the feel of a heavy marble), drift
across the push dies out (`kCornering`), real steering in the air, less resistance and a softer release brake (a firmer one felt
sticky). Gravity and the top speed stay. Supersedes G-013's and G-014's numbers. Tried on generated courses alone first; the user
wants no difference between them and the hand-made ones, in handling or camera (`play_camera.hpp`), so neither is a level key.
**Consequence:** every best, ghost and medal time was set with the old handling: all wiped (each course's revision raised, `[medals]`
removed) until new times are set.

### G-114 · 2026-12-24 · The player turns the camera; it never turns by itself
**Decision (with the user):** the right stick, or `Q`/`E`, turns the follow camera, and the push follows it. Supersedes G-014's and A-050's
fixed heading; G-014's objection stands for a camera that turns with the motion, which would rotate the controls mid-roll.
`Q`/`E` rather than `A`/`D`: that leaves `WASD` free to roll beside a mouse camera, with nothing to switch.

### G-115 · 2026-12-24 · No free jump; the trial is parked behind `--jump`
**Finding (user playtest):** jumping 0.5 m whenever the marble is on the ground is fun, but makes shuttles, some gaps and the walnut blocks
almost skippable. Lowering it doesn't help enough: at full speed even 0.2 m carries the marble past the widest gaps.
**Decision:** no jump in the normal game (pillar 1 stands). If it comes back it is limited in where or how often, a one-time pickup first
(options in PLAN Step 17).

### G-116 · 2026-12-25 · Generated courses fold and stack; what a fall may skip is limited
**Finding (user playtests):** in the first generator, falling onto track below skipped most of a course (a test marble found such a fall in
76 of 100). Forbidding every skip made courses too linear again.
**Decision (user):** use height, allow small skips, none of large parts or to near the finish. One fall may skip up to a sixth of the sections and
none into the last quarter (`most_skipped()`); all falls together at most about a third; a lucky kick off an edge or obstacle may add one. The layout keeps anything further on out of a marble's
reach; there is no rule in play. `find_skip()` checks single falls with a real marble in the self test and `--generator-sweep`.
**What made courses linear** was a limit of 16 m sideways alone: they could only grow away. Now a course fits in a square and goes back a
few sections at a dead end. Crossings are rare by chance, so a section makes them: the loop, out under or over its own way in.
**Reach is more than a fall:** at full speed 2.5 m down carries 6 m; an edge clipped on the way throws the marble up at 3 m/s, a peg or
block at 5, and off the top of a climb it flies as off a jump. A wall lower than the marble's middle (0.4 m) is a kicker ramp; corner walls are 0.6 m.

### G-117 · 2026-12-25 · `Q`/`E` turn the camera in steps, not while held
**Finding (user playtest):** turning while `Q`/`E` was held, as the stick does, was disorienting while rolling: a key is all or nothing, and the
push turns with the view.
**Decision (user):** a tap swings the camera 45° and stops. Changes G-114 for the keys only; the stick keeps turning freely.

### G-118 · 2026-12-25 · `WASD` rolls, the arrows turn and tilt the camera while held
**Decision (user playtest):** one hand rolls, the other looks, as on a controller. Supersedes G-117's steps and G-114's `Q`/`E`: turning while
held was disorienting when both were done with keys side by side, and is good with a hand of its own. The arrows no longer roll.
The player also tilts the camera, on top of the automatic pitch (A-052), which stays.

### G-119 · 2026-12-25 · Checkpoints are taken in order, and all of them before the finish counts
**Decision (user):** a later checkpoint or the finish doesn't count while an earlier one is missing; the HUD says "Checkpoint missed". A backstop
for big skips once the marble can jump (PLAN 17.1); the layout should prevent them first. Applies with or without the jump.
**Not on random courses:** falls there may skip a few sections (G-116) and the generator doesn't keep checkpoints out of them, so a run could
end up unable to finish. A skipped one stays red and the HUD says "skipped". To be settled in PLAN 17.5.

### G-120 · 2026-12-25 · The marble jumps, for everyone
**Decision (user):** the free jump (0.5 m, `Space` or the bottom button) is part of the game and its runs count; `--jump` is gone. Supersedes G-115:
jumping freely is what makes the game more fun, so the courses change to fit it, not the jump. Moved ahead of the level 3 trial because
runs that couldn't set a record were no fun to test. Every course's revision was raised, which drops all bests and ghosts.
**Until the courses are reworked** (PLAN 17.2, 17.4, 17.5) much of them can be skipped, and the medal times are too easy.

### G-121 · 2026-12-25 · How a course is built for the jump
**Verdict (user playtest):** level 3 rebuilt for the jump is liked and feels made for it; the other courses follow it (PLAN 17.4).
**What worked:** a course must not turn back in front of a banked wall: a fast marble that jumps off one flies about 10 m, over everything between. Walls that
steer are 1.2 m tall (0.8 m can be hopped onto), hurdles 0.3 m and 4 m apart (one hop each at 6.5 m/s). Pads for a shortcut lie on a curve
that follows on from the run-up: a sharp turn towards them costs the speed they need.

### G-122 · 2026-12-26 · In the air the push spins the marble only so far
**Finding (user playtest):** jumping at every landing reached 15.5 m/s, against 7.3 rolling: nothing resists the push's spin in the air, and landings
turn it into speed. **Decision:** in the air the push spins the marble no faster than it moves, or 3 m/s (`kAirSpin`). **Rejected:** no spin at all in
the air: pushing back in a jump then no longer brakes on landing.

### G-123 · 2026-12-26 · A jump works all through a landing's rebound
**Finding (user playtest):** jumps pressed around a landing were lost while the marble bounced, or went twice as high on the bounce's speed.
**Decision:** it can jump within 0.3 m of the ground if it hasn't jumped since touching it, always to 0.5 m, and hits the ground before it jumps, so
the landing is heard and felt.

### G-124 · 2026-12-28 · Random courses keep every checkpoint
**Decision (user):** from generator version 3 on, all checkpoints must be taken on random courses too, as G-119 says of the others; courses saved
from an older version still may skip. The generator keeps every piece after a checkpoint out of a jump's reach from before it.
**What reach means with a jump:** at 8 m/s it carries 6 m on the level, 11 m when landing 3 m lower. A peg, block or wall kicks the marble up and a
jump adds to that: up to 2 m high. So obstacles need distance before a checkpoint, its platform is 7 m long (3.4 and 5.2 m were flown over), and
the course goes straight on after it, as a turn can be cut past the line's end. Landing on that platform beyond the line is fine: roll back.

### G-125 · 2026-12-28 · Random courses are made of runs, and a run needs something to do all along it
**Decision (user, after two playtests):** at difficulty 3 a course is made of runs: a long descent, then sections taken at that speed, then a walled
pad, a turn and a checkpoint (PLAN 15.4c). Average speed went from 1.9 to 5.9 m/s. Runs are one kind of course, not the only one. Long plain track is
dull however fast: every stretch gets a shape or an obstacle.
**Gaps that take the jump button:** at speed a wider gap isn't enough, as the fastest marble rolls off about as far as a careful one jumps. The
landing also stands up to 0.7 m above the ramp's lip. A marble rolls up over an edge above its
lowest point; with 0.15 m allowed for that many gaps were still crossed, with 0.4 m none.
**Obstacles after a slope** need about 6 m of track first: the marble flies in and can't steer until it has landed.
**Length** is limited by the level's 1000 planks (`kMaxLevelPieces`), about 350 m of 3 m wide track, not by finding room.

### G-126 · 2026-12-28 · A spiral goes up, and a fork's short lane is the hard one
Playtest of the Height theme (PLAN 15.4d2). A spiral going down was skipped by dropping from its way in: its lower half always lies within a drop. Going up
and over the way in, a fall only leads back; nothing may jump past a whole spiral (`allow_fall()`, `find_skip()`). A fork whose short lane was easy left
no reason to take the long one: the short lane now has a plank and two gaps, the long one rails.

### G-127 · 2026-12-29 · Random courses wind back to the start, and the marble steers itself where nobody can
**Decision (user, after three playtests of PLAN 15.4d3):** every difficulty is made of runs (G-125) with leaning, winding track, a finish near the start, and
obstacles all along; Insane has no fences. New pieces are welcome when variety needs them. Narrower, faster and steeper alone didn't make Insane hard
enough, three times over: it needs other obstacles, not smaller numbers.
**Loops:** pushing takes ground underneath, so nobody can steer in a loop, and one that moves over sideways dropped every marble that came in
straight. Its way up leans (`loop_up()`), more than the path bends, as a rolling ball goes along with a slope only partly; its way down is level.
**Wire rails:** a sideways push climbs a wire and leaves it, so on a rail only the part along it counts (`guided_push()`). They bank for the speed the marble
leaves at, not the one it comes in with, and take the bounce out of it (`BodyMaterial::deadening`: a restitution of 0 leaves the marble's own).
A convex hull of a twisted piece has a ridge along its diagonal, 9 mm on 0.8 m, and the marble hops on it: split such pieces across.
**Holes** in leaning track: over 24° the marble slides into them whatever the player does.

### G-128 · 2026-12-30 · Insane is measured by its falls, and a course has to be possible, not safe
**Decision (user, PLAN 15.4e):** "players are expected to fall, especially on insane difficulty, it should be a feat to complete it". The test driver used to drive
once, so whatever it fell on was made easier and its skill was the ceiling. Now it practises: where it falls it goes back a few seconds and tries differently.
How often it falls is the measure (about 13 a course on Insane over both its ways, 0.3 or fewer on the others), and only a course it never gets through is a failure.
**What made it hard:** a faster marble of its own (`[marble]` in the level), rails with gaps to jump, holes where the straight way would be, and nothing to wait
for. **Finding:** most places the driver failed 200 times were the generator's mistake: something made for a speed the marble doesn't have there. The rest it got
through once it could hesitate before going on. Look at the speed first.
**Jumping:** a jump keeps the speed down the slope, so it rises 0.5 m above the slope and not above the horizon.

### G-129 · 2026-12-30 · Rolling follows how fast the marble turns, and you hear each turn
**Decision (user, by ear; supersedes the rolling mapping of G-049 and G-054):** the loops, wood and now steel on the rails (the user's clip), get louder, brighter and a
little faster up to 13 m/s, not 8. A rate that climbs fast sounds synthetic, one that stays sounds disconnected from the marble. What connects it is the
roll: the rate follows the marble's spin, not its travel (on steel it spins about 2 m/s faster while pushed), the loop swells once a turn, and sliding makes it
louder and brighter (`rolling_mix()`). On a rail each tie is heard, too.
**Finding:** a marble on a rail loses touch all the time, mostly for under 10 ms. The loop sounds on through that, or it stutters.

### G-130 · 2026-12-30 · Moving pieces sound in time with their motion; what turns never falls silent
**Decision (user, with the user's clips):** a piece's sound is timed by its motion, so it tells when to go. What turns (spinners, disks) is a loop with a gentle swell as
an arm comes past the marble or once a turn: single swishes with silence between them were "too short" and faded too much. What travels (blocks, lifts, shuttles)
whooshes once a move, loudest halfway, when it is fastest, and stretched to the move. All fade with distance, and share the loudness when several are near.
**Finding:** a clip with a rhythm of its own fights the motion's. Even it out first (its level divided by its own envelope) and let the motion make the rhythm.
**Wind:** one faint clip in two drifting layers half its length apart, or its gusts are heard to repeat.

### G-131 · 2026-12-31 · On Insane the track falls away behind the marble, and no body falls
**Decision (user):** pieces drop in succession along the route, timed by the route's own speeds. The clock runs faster the further ahead the marble is, or a
quick player never feels it; checkpoints stand and stop it, as a breather. A respawn puts back what lies after the checkpoint.
**Physics:** the level stays one static body, as Jolt smooths seams only inside a body. A fallen piece's shape is switched off (`World::set_shape_enabled()`)
and its fall is only drawn. The mesh's indices are sorted by falling time, so what stands is one range and one draw.
**Finding:** whatever writes a falling object's place must write the whole transform each tick: lowering only the height left respawned objects
solid but invisible. A mesh cut for falling needs its cut ends closed, along the rounded edges too.

### G-132 · 2026-12-31 · Brass reacts, stripes warn; a disk pulls harder than physics would
**Decision (user):** brass is for what reacts to the marble, with a red lamp where that is dangerous (bumpers). Black and yellow stripes, on enamelled steel and
never on wood, are for what turns or comes up through the floor and pushes: spinners, disks, gates. Cherry stays for what carries or crosses. Supersedes the
cherry and walnut spinner of G-027.
**A bumper's kick is set, not added,** and the marble's spin is turned with it, or grip takes half of it back.
**Finding:** a rolling marble gets only 2/7 of a turning floor's motion, so disks felt harmless at any speed. `drag_round()` adds a pull of its own.

### G-133 · 2026-12-31 · A rolling loop must be noise, not hum, and a rail has to be asked for each wire
**Finding:** a loop whose energy sits in a few tones sounds like a tape speeding up once its rate follows the marble; a noisy one doesn't. Even so, a rate well above
1.65 is out of tune. The rate follows how fast the marble *turns*, 1.36 times as fast between the wires as on a floor, smoothed over 0.15 s for landings.
**Finding:** a marble up on one wire has nothing straight below it: `ground_contact()` finds no floor, and the rail fell silent. `wire_touch()` measures to
each wire instead.

## Architecture and tooling decisions

### G-109 · 2026-12-20 · Checkpoints and the finish are lines across their platform
**Decision (user):** a checkpoint is a line, not a pad (PLAN 10.8a): centred on the flat platform it sits on,
spanning its full width perpendicular to the course (`direction`), taken by a swept crossing test of the marble's
centre between ticks, either way, up to the poles' top. Why: a 0.75 m pad could be missed on a wide platform, and
splits (10.8b) need every run to take a checkpoint at the same place.
Off-centre or off-platform checkpoints fail to load instead of being moved. It looks like a gate (a cherry band, a
pennant at each end pointing along the line). Its rods keep no collision (a colliding rod 0.08 m inside each edge
would narrow the track by ~0.6 m a side for a 0.5 m marble, a gate at a landing): instead they are thin (2.4 cm) and
matte, not steel, so they don't read as a peg (user decision 2026-12-20). Courses 3–5 bumped their revision: old checkpoint times don't compare. Supersedes the
pad of 10.3a. After the playtest the finish became the same kind of line (user decision 2026-12-20): a walnut band
with a checkered flag at each end; the round goal pad, its trigger cylinder and its colliding steel pole are gone,
and every course bumped its revision.

### G-110 · 2026-12-21 · Medal times are set by hand; medals are worked out, not saved
Multiples of the creator's time didn't fit: gold and silver are tight, bronze allows an early fall and the safe path, and
how much that costs differs per course. Times live in each level file's `[medals]`, and a medal is worked out from the
best time whenever it is shown, so retuned times apply to old bests. Gold, silver and bronze compare the time as shown
(hundredths); the creator's time must be beaten to the tick, and nothing hints at its medal before it is earned.

### A-001 · 2026-12-10 · C++23, header-based (no C++ modules)
**Decision:** C++23, clang primary, GCC supported; headers, not modules (clangd and build friction). Rust was
considered: the renderer would be mostly `unsafe` Vulkan, and Jolt and VMA are C++.

### A-002 · 2026-12-10 · Custom engine (Kiln) with third-party physics
**Decision:** the renderer and engine are ours (a goal of the project); physics is Jolt (a solved problem).

### A-003 · 2026-12-10 · Library stack
**Absorbs:** A-016, A-045.
**Decision:** SDL3 (window, input, audio; chosen over GLFW for gamepad and audio), Vulkan 1.3 (dynamic rendering,
synchronization2, buffer device address) with volk and VMA, GLM, Jolt, Tracy (profile builds), glslc.
vk-bootstrap does instance/device/swapchain setup only (private to Kiln; the per-frame path is raw Vulkan).
toml++ parses level files (comments and line/column errors; JSON has no comments), only in `level.cpp`, with
exceptions and formatters off.

### A-004 · 2026-12-10 · Build: CMake presets + Ninja, dependencies via FetchContent
**Absorbs:** F-001.
**Decision:** CMake presets, Ninja, lld, ccache when present; dependencies fetched at configure time, pinned to exact
tags, `SYSTEM`. Release/profile use LTO; Debug uses ASan + UBSan; warnings are errors in our code. Versions: PLAN.md
Toolchain section.

### A-005 · 2026-12-10 · Engine/game separation
**Decision:** `kiln` is a static library, `taw` the executable; dependency is one-way (game → engine).

### A-006 · 2026-12-10 · Performance and latency strategy
**Absorbs:** F-007, F-009, F-010, F-018.
**Decision:** fixed 240 Hz simulation with input sampled before each tick, render interpolation, no heap allocations
in the steady-state frame loop, data-oriented scene, merged static geometry, everything expensive built up front.
Details in PLAN.md. (Present mode: A-089.)

### A-007 · 2026-12-10 · Lighting is a core engine feature
**Decision:** HDR with tonemapping, PBR, image-based lighting, sun shadows; the glass marble's look depends on it.

### A-008 · 2026-12-10 · Logging
**Decision:** `kiln::log` on `std::format` into a reused per-thread buffer, one `fwrite` per line: no steady-state
allocations, no interleaved lines.

### A-012 · 2026-12-10 · Game loop: a template over a Game concept, input before every tick
**Absorbs:** A-010, A-015.
**Decision:** `run_game_loop()` is a template (no virtual dispatch). Events are pumped right before every 240 Hz tick,
so each key press is seen by exactly one tick; keys come from SDL events, not key-state sampling (which misses taps
shorter than a tick). Ticks keep their own schedule independent of the frame cap (a low cap once slowed the
simulation). `--run-for` quits automatically for unattended runs.

### A-017 · 2026-12-10 · Renderer frame structure and error policy
**Absorbs:** A-018, A-031, F-051.
**Decision:** 2 frames in flight; render-finished semaphores are per swapchain image (presentation may still hold
one); the frame fence is waited as late as possible and reset only after a successful acquire. Out-of-date or
suboptimal swapchains are rebuilt; any other failure (device lost, OOM) is fatal: no more frames, exit 1. The scene
renders to RGBA16F (reverse-Z D32) and an AgX pass tonemaps to an 8-bit sRGB swapchain (UNORM is rejected). GPU time
per pass from timestamps read after the fence.

### A-019 · 2026-12-10 · GPU memory: VMA through volk, intent-based buffers, a self-test mode
**Decision:** one VMA allocator; buffers and images are move-only RAII with a memory intent (`GpuOnly`, `Upload`,
`Dynamic`, `Readback`) and VMA picks the type. Leaked allocations are reported at shutdown. `taw --self-test` runs the
GPU self tests on real hardware.

### A-020 · 2026-12-10 · Memory safety and verification through CTest
**Absorbs:** A-049, A-057.
**Decision:** AGENTS.md's memory-safety rules plus one verification path: the log checks (exit code, sanitizer
reports, the VMA leak line, validation summary, zero steady-state allocations in Release) are CTest tests through
`cmake/run_check.cmake`, so `verify.sh` and `verify.ps1` are thin wrappers that behave the same. CI runs the Release
self tests for clang and GCC too, since Release-only behaviour (allocation tracking, optimizer) slipped through once
(F-030).

### A-021 · 2026-12-10 · CI: Linux builds in an Arch container, runtime checks on lavapipe, Windows jobs
**Absorbs:** A-025, A-027, A-061, A-063.
**Decision:** GitHub Actions: Linux builds in `archlinux:latest` (Ubuntu's clang is too old), actions pinned by SHA,
a read-only token. A runtime job runs the Debug sanitizer build on lavapipe (F-015). Windows build jobs install
pinned, SHA256-verified LLVM/CMake/Ninja/sccache/Vulkan SDK (the image's LLVM is older); a Windows runtime job runs
on lavapipe through a hidden Win32 window (F-041). A ruleset requires every job (list in AGENTS.md); jobs are matched
by name, so renaming one needs a ruleset update.

### A-022 · 2026-12-10 · Development on Linux and Windows
**Absorbs:** A-059.
**Decision:** both systems are first-class, with the same major LLVM (clang-cl on Windows), LF endings, CMake presets
and paired `.sh`/`.ps1` scripts; platform code only in `kiln/src/platform/` (rules in AGENTS.md, Cross-platform).
Windows Debug has ASan only: UBSan with clang-cl is untested and LSan doesn't exist there, so UB and host-leak coverage
come from Linux.

### A-023 · 2026-12-10 · Static analysis: clang-tidy and CodeQL
**Absorbs:** A-026, F-014, F-016.
**Decision:** clang-tidy with a curated config (findings are errors; `misc-misplaced-const` and
`bugprone-signed-bitwise` disabled as noise on Vulkan types; `CMAKE_CXX_SCAN_FOR_MODULES OFF`, whose `.modmap` files
broke tidy) and CodeQL `security-and-quality`. CodeQL runs from the pinned CLI bundle in two jobs: a read-only build
job creates the database, an analyze job with write access runs no repository code. The CLI analyzes all our code:
GitHub's action analyzed only the PR's diff and reported 0 alerts (F-016). Code only built in Release, with
sanitizers or profiling isn't analyzed.

### A-029 · 2026-12-10 · Load-time GPU work, pipelines and the pipeline cache
**Absorbs:** A-028.
**Decision:** load-time uploads go through `UploadBatch` (one staging buffer, one submit) on `OneShotCommands`; if
completion is unknown after a failed wait, the program aborts rather than free memory the GPU may still read.
Pipelines are created up front from designated-initializer descriptions; the pipeline cache's header is checked
against the device before the driver sees it (some drivers crash on corrupt caches) and saved atomically.

### A-032 · 2026-12-10 · Heap allocation tracking with counting operator new/delete
**Absorbs:** F-019, F-032.
**Decision:** Kiln replaces every global `operator new`/`delete` form with counting versions (on in Release too: one
relaxed atomic). The loop reports allocations after a warm-up, and verification fails on any in steady state. C
libraries calling `malloc` aren't counted: SDL copies the window title on every change, so the title is only set
when its text changes (F-032). A swapchain rebuild allocates (vk-bootstrap); acceptable, it is rare.

### A-033 · 2026-12-10 · Frame data through a buffer device address; camera conventions
**Decision:** per-frame data is a mapped buffer per frame in flight, read in shaders through a buffer device address
from push constants (no descriptors); members are `mat4`/`vec4` only so layouts match. Conventions: right-handed, +Y
up, cameras look along −Z, reverse-Z infinite projection (depth cleared to 0, GREATER), Y flipped in the projection
rather than a negative viewport.

### A-034 · 2026-12-10 · Mesh pool: one vertex format, shared buffers
**Decision:** one 36-byte vertex format, one device-local vertex and index buffer; meshes are ranges, bump-allocated
per level and reset as a whole. Binding once and drawing ranges is what merging and multi-draw need.

### A-035 · 2026-12-10 · Forward lit meshes and a frame arena
**Absorbs:** A-013, A-036.
**Decision:** forward shading with per-draw data in push constants. A `std::pmr::monotonic_buffer_resource` frame arena
(reset each frame) holds the draw list. Mirrored models (negative determinant) use a second pipeline with clockwise
front faces; singular models are skipped.

### A-037 · 2026-12-10 · Physically based shading
**Decision:** Cook-Torrance GGX with height-correlated Smith visibility and Schlick Fresnel, Lambert diffuse; the sun
lobe is widened to the sun disc's size, so smooth surfaces don't get a flickering sub-pixel highlight.

### A-038 · 2026-12-10 · Environment cube generated at startup
**Absorbs:** F-021.
**Decision:** a procedural environment (sky gradient plus soft "workshop" panels, no sun: it is the analytic shadowed
light) is rendered into a cube by a compute shader at startup. The graphics queue family must also support compute.
Bilinear cube sampling rounds off the gradient's kinks at the horizon (F-021): correct filtering; panel edges should
span several texels.

### A-039 · 2026-12-10 · Image-based lighting: irradiance, prefiltered specular, BRDF LUT
**Decision:** irradiance and GGX-prefiltered specular cubes plus a split-sum BRDF LUT, generated at startup with
filtered importance sampling, plus multiple-scattering energy compensation. No mip bias (see F-022).

### A-040 · 2026-12-10 · Sun shadow map: one orthographic map with PCF
**Decision:** one 2048² map of static bounds given by the game (no cascades: levels are small; static bounds don't
shimmer), reverse-Z, slope bias plus normal offset, 4×4 hardware-PCF taps. Every caster and receiver must be inside
the bounds.

### A-041 · 2026-12-10 · Bevelled pieces as sphere-swept convex prisms
**Decision:** `procgen::rounded_prism()` rounds every edge of a convex prism by a radius (a Minkowski sum with a
sphere), which is exactly Jolt's convex radius, so render and collision geometry agree. Shared vertices keep normals
continuous, so there are no per-face UVs (wood works in object space).

### A-042 · 2026-12-11 · Material pipelines, shared lighting and a clear coat
**Absorbs:** A-043.
**Decision:** a material is a fragment shader on the shared vertex shader, layout and lighting (`lighting.glsl`), so
every material is lit the same way. Clear coat follows Filament. Materials have a pass: opaque, then (after a copy of
the HDR color and depth) reflective and transparent, which sample those copies; transparent draws test depth without
writing it.

### A-044 · 2026-12-11 · Sun occluders: glass spheres shade the sun analytically
**Absorbs:** F-026.
**Decision:** glass stays out of the shadow map (it would cast a solid disc). Up to 4 spheres in the frame data shade
the sun analytically: 48 rings of sunlight are traced through the ball exactly (spherical aberration included), each
spread with a sun-disc-wide blur, and tinted by a sun transmittance map so the swirl colours the shadow. A paraxial
lens model came first and was rejected by the user: a uniform magnifying-glass spot. The direct and refracted terms
are computed from the same rings, so clear glass passes exactly all the light. A ring still inside the glass at the
receiver's plane is placed along its refracted ray (placing it unbent drew a straight edge in the shadow, F-026).

### A-046 · 2026-12-11 · Level geometry: one merged mesh, collision from the same numbers
**Decision:** a level is one merged mesh (one draw) plus one collision shape per piece, both from the same piece
numbers, so render and physics agree by construction. The loader caps a level's pieces before generating geometry.

### A-048 · 2026-12-11 · `kiln::physics`: a thin Jolt wrapper, single-threaded
**Decision:** Jolt only in `kiln/src/physics` (pimpl; public API in GLM types). Single-threaded job system: a thread
pool costs more in wake-ups than a few bodies' step. A level is one static compound body, so the marble's internal
edge removal smooths piece seams. Continuous collision on for the marble; Jolt's angular speed cap raised.

### A-050 · 2026-12-11 · Cameras: a spring-damped follow camera and a fly camera
**Absorbs:** A-047, A-052.
**Decision:** `kiln::FollowCamera` chases its target with critically damped springs solved in closed form per tick
(stable at any stiffness, identical at any tick rate), with a floor height so a fall is watched from above, and
optional velocity framings (G-025). `kiln::FlyCamera` (`F`) is a keyboard debug camera. The heading stays fixed
(G-014); heading snaps or orbiting are open questions in GAME_DESIGN.

### A-051 · 2026-12-12 · Kinematic bodies
**Decision:** movers and spinners are Jolt kinematic bodies moved by `MoveKinematic()` every tick, so contacts see a
real surface velocity and friction carries the marble (setting positions directly would give zero velocity and
penetration pushes). `point_velocity()` gives the surface velocity under the marble.

### A-053 · 2026-12-12 · Kiln conductors: anisotropic GGX and F82-tint Fresnel
**Decision:** measured metals get their own model beside the metallic/roughness one: anisotropic GGX, and F82-tint
Fresnel (Hoffman 2019), within 0.02 of exact conductor Fresnel where Schlick is off by 0.06 near grazing. The BRDF
LUT's spare channel carries the F82 term. Also a lathe cylinder mesh and collision shape.

### A-054 · 2026-12-12 · Local reflection proxies: glass spheres and a ground plane
**Absorbs:** A-055, A-056.
**Decision:** sharp reflections trace analytic proxies before the environment: the frame's glass spheres and an
optional ground plane lit by the real sun and shadows. Superseded for metal as the primary reflection by SSR (A-062)
and the probe (A-065); the proxies remain as fallbacks and for distance arbitration.

### A-058 · 2026-12-13 · Windows builds with clang-cl
**Absorbs:** F-037, F-038.
**Decision:** Windows uses clang-cl with the MSVC STL/SDK, Ninja and the Vulkan SDK. Toolchain choices are keyed on the
compiler ID and the front end separately (clang-cl is Clang with an MSVC front end; CMake sets `MSVC` for both).
Quirks: ASan refuses the debug CRT (`/MD` build-wide), instrumented and plain objects can't mix (dependencies
instrumented too), and CMake links via `lld-link` directly (ASan runtimes linked explicitly). The profile build drops
`/DEBUG` at link: lld-link's full PDB merge over LTO objects doesn't finish (F-038). Run tidy on Windows too: MSVC STL
headers expose exception-escape findings Linux misses (F-037).

### A-062 · 2026-12-13 · Screen-space reflections for metal
**Absorbs:** A-066, A-067, F-043.
**Decision:** a reflective pass after the scene capture marches reflection rays against a copy of the depth target
(sampling the bound attachment would be a feedback loop), with thickness tests and confidence fades; the march's
step jitter dithers the hit/fallback boundary. Fallbacks under it were tried and failed (A-066 horizon extension:
pale pegs; A-067 floor-toned fallbacks: tan) until the probe (A-065). The marble's sun-occluder rings fade on vertical
receivers: they are a floor model and drew a blob on peg sides. Cost (F-043): about 0.5 ms at 720p for the peg-heavy
view above baseline, an upper bound.

### A-065 · 2026-12-13 · A dynamic reflection probe for metal
**Absorbs:** A-070, A-071, A-075, F-047, F-052.
**Decision:** one dynamic cube probe, captured from an anchor that springs behind the marble towards the camera (never
at the marble's centre, inside its own mesh), box-projected against the level bounds, ping-ponged so reflective draws
in the capture see the previous one. SSR stays as the nearer layer. Staleness and rim guards fall back to the analytic
marble proxy when the marble has moved since capture. Cube faces use mirrored views (Vulkan's cube convention), so
draw recording flips front faces. Planar reflections, a static per-level probe and per-peg probes were rejected.
Cadence: the game defaults to every third frame (256² faces: every frame 1.28–1.46 ms vs 0.43–0.50 ms
every third frame, within budget in all six views, and the look was fine in playtest); Kiln's
`ReflectionProbeDesc` default stays 1 (F-052, F-047).

### A-069 · 2026-12-13 · Fullscreen: SDL borderless (F11 / Alt+Enter, `--fullscreen`)
**Absorbs:** A-073.
**Decision:** borderless desktop fullscreen through `SDL_SetWindowFullscreen` (the same on Wayland, X11 and Windows; no
mode switches). A request stays pending until SDL confirms it, so quick repeated toggles resolve correctly. Confirmed
in game on Linux.

### A-074 · 2026-12-14 · Analytic visible sky; the lighting environment untouched
**Absorbs:** A-072, F-044, F-045.
**Decision:** `sky.frag` draws the visible sky analytically (gradient, planar cloud layers projected from the
direction, so cells shrink towards the horizon), separate from the environment cube that lighting uses. Clouds live
in `sky_clouds.glsl`, included only by the sky, and Kiln's noise uses `lattice_` names (Taw's own `noise.glsl`
clashed). Cost at 720p: +0.22 ms at 3 octaves (4 would miss the 1080p budget). The smooth gradient shows 8-bit
banding (no dither before output; PLAN Later).

### A-077 · 2026-12-14 · Downward reflection rays: SSR layered over the probe, floor exits use the ground proxy
**Absorbs:** A-076.
**Decision:** downward rays keep SSR over the probe (exempt from the towards-camera fade), because the probe's own
floor image is occluded by the reflecting peg. A downward march with no floor hit reports a floor exit, and lighting
uses the ground proxy at the plane crossing, faded by reach.

### A-078 · 2026-12-14 · Audio: an SDL3 audio stream, atomic gains, voices fixed before start
**Decision:** no new dependency. The callback mixes voices into a preallocated buffer; the game thread only writes
atomic target gains and rates, smoothed per sample. Voices are fixed before start, so the callback needs no lock.
Loops are normalised, soft-clipped and crossfaded at load. Without a device the game runs silent; self tests use
SDL's `dummy` backend.

### A-079 · 2026-12-14 · Impact sounds: detected from the marble's velocity change
**Decision:** no contact listener: an impact is a velocity change (less gravity) above a threshold across a step,
with an 80 ms refractory period (Jolt can spread one impact over two steps). Steel or wood from the peg geometry
(Jolt's deepest contact is often the floor). One-shots go through a lock-free SPSC queue to a fixed voice pool.

### A-080 · 2026-12-14 · Benchmark mode: fixed views in a level, `taw --benchmark`
**Decision:** a benchmark level built from real pieces with `[[view]]`s (camera, target, marble); each view is cut
to, settled and measured, and one PERF.md-format table is printed. GPU samples carry a frame tag so they count only
for the view they were rendered in; the run restarts if the window is hidden or a frame stalls, and exits 1 if
stopped before the report.

### A-082 · 2026-12-15 · The game takes its own screenshots
**Decision (with the user):** `--screenshots`, `--screenshot --camera --target` and F12 write PNGs from the
swapchain (SDL's PNG support), so visual checks need no desktop capture tool and agents can review images themselves.
They go to a gitignored, bounded `screenshots/` (`latest/` and `previous/` per level); file names are sanitized,
links are never written through, and files are published atomically. vk-bootstrap fails swapchain creation if a
requested usage isn't supported, so `TRANSFER_SRC` is requested only where offered.

### A-084 · 2026-12-15 · Anti-aliasing: TAA
**Absorbs:** A-085, A-086, F-049, F-050, G-051, G-053.
**Decision (user):** temporal anti-aliasing, over MSAA (it would have to resolve through the mid-frame scene
captures and split pipelines with the probe), SSAA (multiplies the wood cost) and SMAA (softens the grain, does
little for crawl). Jitter is a clip-space shear (an offset in the projection's last column would shrink with
distance); history is blended in compressed colour with a variance clip (mean ± 1σ; the looser box ghosted the
marble, G-051). Moving objects write per-object motion vectors in a velocity pass. Playtested and accepted at the
default 4 samples (G-053). Resolve cost about 0.2 ms at 720p.

### A-088 · 2026-12-16 · Allocations in one-off work are counted apart from steady state
**Decision:** `LoopControl::mark_one_off()` lets an iteration that did deliberate one-off work (a screenshot write,
a report) count its allocations separately; only steady-state allocations fail verification. Mark only frames doing
file or report work, never per-frame work, or the check hides what it is for.

### A-089 · 2026-12-16 · FIFO presentation by default; frames start without blocking input
**Absorbs:** A-090.
**Decision (supersedes A-017's mailbox default):** mailbox with a sleep-timer frame cap isn't tied to vblank, so near
the refresh boundary frames doubled and dropped (choppy at 60 fps, invisible in the stats). The game uses FIFO with 3
images, uncapped (`--benchmark` keeps mailbox). FIFO blocks in `vkAcquireNextImageKHR`, so `frame_ready()` checks the
fence and acquires with zero timeout, and the loop keeps ticking and reading input while waiting: the longest input
gap matches mailbox in Release. A render thread and `VK_KHR_present_wait` stay in PLAN Later.

### A-091 · 2026-12-17 · The handbook is selective, and only about the game and the engine
**Absorbs:** G-019, A-009, A-011, A-014, A-024, A-030, A-060, A-068, A-081, A-083, A-087, A-093, A-098, A-100, A-101, A-110, A-111, A-113, A-114,
F-020, F-040.
**Decision (user):** only decisions and findings about the game, its design, the architecture and the code that matter later are logged, a few lines
each, and nothing for a trial until the user has given a verdict. How we work (PRs, merging, reviews, CI skips, documents) is not: the rule
and its reason live in AGENTS.md or the workflow file. The absorbed entries were about that; their text is in git history (2026-12-26 trim).

### A-094 · 2026-12-18 · Dear ImGui is for the debug menu only, in Kiln's `debug_ui` module
**Decision:** the F1 debug panel (PLAN 10.3b) is Dear ImGui **v1.93.1** (pinned, `SYSTEM`), built as `kiln_imgui` from
its core plus the SDL3 and Vulkan backends (`KilnDependencies.cmake`; no CMake build of its own). The Vulkan backend
uses volk (`IMGUI_IMPL_VULKAN_USE_VOLK`) and dynamic rendering (`UseDynamicRendering`, color format from the swapchain).
The player-facing UI stays our own (PLAN 10.3c): ImGui's tool look is not the wood-and-slate game UI.
`kiln::DebugUi` (RAII) owns the context, both backends, its own descriptor pool and font atlas, waits for the GPU and
destroys them before the device; Kiln's public header does not include `imgui.h`. `Renderer::end_frame()` takes
`OverlayDraw`s drawn over the tonemapped swapchain image after tonemap and before present (timed as the `overlay` GPU
pass; no tonemap, TAA or reprojection). While open, the window's event listener forwards SDL events to ImGui and
withholds key-downs ImGui wants; closed it sees nothing, builds no frame, draws nothing and allocates nothing. Each
frame the game builds its panel only while open; nothing is saved (`io.IniFilename = nullptr`), and the style and font
scale follow the window height over 1080 px. The panel's tuning values are live copies, not saved to disk.

### A-096 · 2026-12-18 · Course switching prepares before teardown, and can put the old course back
**Decision (PLAN 10.3d):** `TawGame::change_course()` loads and builds the new course on the CPU (`prepare_course()`)
before touching anything, so a bad shipped file shows in the menu and keeps the current course. Teardown then waits
for the GPU idle, clears the scene (`Scene::clear()`), recreates the physics world, resets the mesh pool (the marble
mesh is re-added) and uploads the new course; materials, pipelines, environment, UI and audio stay. If a step after
teardown fails, the previous course (its file kept) is built back the same way; only a double failure quits. The probe
recaptures and TAA history resets as on any cut.

### A-097 · 2026-12-18 · Progress is a small hand-serialised progress.toml, written on finishes and course entry
**Decision (PLAN 10.3e):** `game/src/progress` keeps per-course finished/best (time, then falls) and the last course in
`progress.toml` (preference directory, beside the pipeline cache), written atomically on the finishing tick and when a
shipped course is entered, never in the steady-state loop; the text is formatted by hand (toml++ is built with
formatters off, A-045) and parsed back with toml++. An unparsable file is renamed `.bad` with one warning and play
starts fresh; without a preference directory or outside the shipped courses nothing is saved. Course 1 is always
unlocked, course n once n−1 is finished; the game starts on the last course played when it is unlocked. Saves re-read
and merge the file first, so a second instance's stale snapshot can't clobber a newer finish.

### A-095 · 2026-12-18 · Our own UI rasterises Fira Sans with stb_truetype, in Kiln's `ui` module
**Decision:** the player-facing UI (PLAN 10.3c: HUD now, menus in 10.3d) is `kiln::Ui`, a batch of screen-space
quads in a fixed per-frame GPU buffer (`1 unit = 1/1080 of the target height`), drawn by one pipeline, one draw in
`Renderer::end_frame()`'s overlay stage under the debug panel. Text comes from **stb_truetype** (pinned commit
`2186693`, single header compiled in `kiln/src/ui/ui.cpp`, taken as Kiln's own dependency rather than ImGui's vendored
copy) rasterising the shipped **Fira Sans Regular 4** (SIL Open Font License 1.1, `game/assets/fonts/` with `OFL.txt`,
copied beside the executable); the Latin-1 atlas rebuilds when the target height changes the glyph pixel size, never
per frame. Colours are linear (the swapchain is sRGB); panels and glyphs blend premultiplied. A missing font fails the
load with a named error, like a missing level.

### A-099 · 2026-12-19 · Progress saves preserve course tables this build doesn't ship
**Decision:** extending A-097's save merge across builds. `parse_progress` keeps a newer build's course tables
(`UnknownCourse`: finished, best time/falls, best revision, fields only — ill-typed fields are skipped, never a
parse failure), `serialize_progress` writes them back after the shipped courses, and `save_progress_file` merges
them by the same better-best rule as catalog courses (within one revision only: across revisions the disk record
stands, since a stale snapshot's faster obsolete-layout best would be dropped by the owning build on reload and
take the current best with it; saves also stay inside the 1 MiB read limit). Without this, adding a course (level 5, PR #113) made every
older build a downgrade hazard: it loaded a profile holding the new course's finish, ignored the unknown table,
and its next save (course entry or finish) atomically replaced the file without it and without a `.bad` backup —
the finish was unrecoverable. Extends, does not supersede, A-097's second-instance merge guarantee.

### A-102 · 2026-12-21 · Course revisions live in the level files; ghosts are named by revision
**Decision (user):** supersedes A-101's "a layout change bumps the course's revision in `courses.hpp`": each course's
revision is the `revision` key in its level file (PLAN 10.9), read once at startup, so a redesign is level-only and
gets A-101's skips. A course whose file doesn't load keeps its records untouched and sets no best; a file edited while
the game runs saves nothing on that course until a restart. Ghost files are named by revision
(`<id>-r<revision>.ghost`), so builds on different revisions sharing a profile never remove each other's ghost (review
of PR #120). Old `<id>.ghost` files aren't read and have no migration code (user decision).
### A-103 · 2026-12-22 · Game UI: procedural slate and wood, PNG icons in a mipmapped array, no falls
**Decision (user):** extends A-095. Panels are slate in a thin walnut frame, not full wooden boards (text reads better)
or oak. `ui.frag` draws plates, frames and carved letters from distances and noise, so they fit any size; icons are
256x256 PNGs in one mipmapped texture array (one layer each: no bleeding, any scale), premultiplied in linear light before
the mips because the source sheet hides noise in its transparent pixels. All of it stays one draw. Falls still break ties
but show nowhere in the UI, and the HUD lists the splits (up to six) for the whole run (supersedes 10.8b's 4 seconds).

### A-104 · 2026-12-22 · Cloth ripples in Kiln's shared vertex stage, by a per-draw strength
**Decision:** the flags' ripple is `MeshDraw::ripple`, applied by `ripple.glsl` in every pass that draws a mesh (scene,
shadow, sun transmittance, motion vectors), not a material vertex shader: a pass that doesn't bend the cloth the same way
gives a wrong shadow, or TAA history rejected by the depth test. The motion pass's push constants are full (128 bytes), so
the strength is a half float packed beside the object's identity, and the clock, now and in the previous frame, is in
`FrameData::time`. No measurable cost for rigid meshes.
**Look (user):** supersedes G-109's bands and matte rods: poles are wood (still not steel), the finish line is checkered
and doesn't glow, a checkpoint's is a thin plain line.

### A-105 · 2026-12-22 · A look step after AgX; clouds marched through a height field; wood in satin
**Decision (user: "more vibrant", approved in the game):** the tonemap applies a power (1.15) and saturation (1.3) after
AgX's curve: the base look (A-031) is meant to be graded and washed everything out. The visible sky has its own, bluer
gradient; the lighting sky (G-042) is unchanged. The cloud deck is marched through a height field (8 steps).
**Rejected for the clouds:** a one-step parallax (liquid swirls), and 6 steps over a tall field (each step leaves its own
scalloped outline). Octaves on one lattice look regular: turn each one and bend the deck's.
**Wood (extends G-006):** a gloss varnish (roughness 0.08) mirrored the sun and hid the grain. It is satin, follows the
grain, and a share of the sunlight goes to an anisotropic, wood-coloured fibre lobe (Marschner et al. 2005).
**Cost:** 1.2-1.8 ms of GPU time a frame at 1280×720 on the 780M (PERF.md); the deck's march is the first thing to cut.

### A-106 · 2026-12-22 · Plank joints are shaded in closed form, not by the shadow map or screen-space AO
**Decision (user, approved in the game):** on a rounded bevel the normal says how deep the point is, so what the
neighbouring plank hides (sky, sun, reflection) has a closed form (`groove.glsl`). The shadow map (centimetres per texel)
and screen-space AO can't resolve a 3 cm groove. Occlusion alone still left joints facing the sun as light lines: the
bevels also need a stain.
**At a distance** the joint becomes a line averaged over the pixel's footprint (F-054). Measure distance and footprint on
the plank's face, not on the bevel hit: a bevel facing the camera has a smaller footprint, and the line broke into dashes.
**Planks overlap by 0.2 mm:** bevels that only touch leave hairline cracks the sky sparkles through.

### A-107 · 2026-12-22 · Ambient occlusion: GTAO at half resolution, from a depth pass of its own
**Decision (user, approved from the game's own on/off comparison):** GTAO (Jimenez et al. 2016), written in Kiln: about 250
lines, no library. It dims ambient light only, never the sun, and isn't exaggerated: what still looks like floating is
the sun shadow's softness at the contact (PLAN 12.4).
**Its own depth pass**, cleared again by the scene: the depth copy that screen-space reflections march through must not
hold the reflective pieces, so the scene can't start from this depth.
**No history of its own:** the pattern is averaged over 4×4 tiles and by TAA, so no shade trails a spinner.
**Radius 1 m:** 0.5 m barely showed, 2 m dulled the open floor. **Cost:** 0.2-0.4 ms at 1280×720 (PERF.md).

### A-108 · 2026-12-22 · The sun shadow map gets a second, near layer around the marble
Extends A-040, whose one map had texels of 2.5 to 6.5 cm depending on the course, so shadows were soft and stood off
their casters' feet.
**Decision (user, approved in the game):** a two-layer map drawn in one multiview pass: the course's bounds, and 10 m
around the marble at 1 cm a texel on every course, blended over its last metre. The near view keeps the bounds' depth
range (a caster outside it still shades inside) and moves in whole texels (still edges don't crawl). The marble's
coloured shadow uses the near view too, so its ribbons show.
**Rejected:** one 4096² map (four times the fill, still 3.3 cm on course 5); cascades that follow the camera (they
crawl as it turns). **Cost:** the shadow pass takes 0.3 ms instead of 0.1 at 1280×720 (PERF.md), plus 16 MiB.

### A-109 · 2026-12-23 · The polished metal is gone; the reflection probe stays for the glass
Supersedes A-062 and A-077, and narrows A-065 to the glass. Since the pegs became brushed steel (G-111) nothing in the
game was drawn with `metal.frag`, screen-space reflections or the reflective pass, so they were removed. New metals build
on `brushed_steel.frag` and the conductor BRDF.
**Kept (tried without):** the probe. The marble's glass shows it where the screen can't: with the plain environment the
top of the ball turns dark grey, with a mirrored sky it loses the warm wood. Its cost is 0.07 ms of 0.5-0.6 a frame. Its
sampler's anisotropy stays too: NVIDIA's driver applies it even to `textureLod()`, and the glass changes without it.
**Comparing screenshots:** use `--samples 1`. TAA's jitter lands on a different step each run and changes every edge.

### A-112 · 2026-12-25 · Debug compiles at -O1, dependencies included
**Finding:** the Debug self test took 115 s (152 s beside clang-tidy) and heated the user's laptop; Release took 4 s. Nearly all of it was two
sections computing on the CPU at -O0 under the sanitizers: generated courses (61 s) and the glass shadows' reference (53 s).
**Decision:** `KILN_DEBUG_OPTIMIZE` (on by default) adds `-O1`: 7.5 s, the same checks, ASan and UBSan still on; all Debug tests take 11 s.
Turn it off to step through code with every variable visible. Not on clang-cl, which keeps `/Od` (not tried).

### A-115 · 2026-12-29 · Kiln becomes its own repository, taken by Taw as a submodule
**Decision (user):** Kiln is an engine for other games too: `hyzor/kiln`, public, MIT, with its history split out of this repository (PLAN 20).
Taw pins a commit of it as a submodule at `kiln/`.
**Why a submodule:** the sources stay where they can be edited and built together with the game, and the pin is explicit. FetchContent would hide
them under `build/_deps`; a subtree makes it easy to change Kiln in Taw and never send it back.
**Cost, accepted:** Kiln and the game still change together (21 of the 22 commits to Kiln since 2026-12-20 touched both), so such a change is two PRs.
**What follows for the build:** `KilnOptions.cmake` is included by the top-level project, before Kiln is added: its linker, LTO, sanitizer and
compiler cache settings are directory-wide and must reach the game's targets as well.

### A-116 · 2026-12-29 · Kiln stays in this repository, agnostic, and is published to its own
**Supersedes:** A-115's submodule (its note on `KilnOptions.cmake` still holds).
**Decision (user):** Kiln is developed in `kiln/` beside Taw and published to `hyzor/kiln` with its history after each merge; other games take it from there.
While Taw is developed, Kiln stays agnostic of it (AGENTS.md, "Kiln stays agnostic").
**Why:** nearly every engine change also changes the game (21 of 22 commits), so a split would make most of them two PRs, with no second game to gain
from it. `git subtree split` gives the same hashes every time, so a later split can start from the published history.
**Cost, accepted:** `hyzor/kiln` is read-only; a fix from another game comes in through Taw. **Reconsider** when a second game starts changing Kiln.

### A-117 · 2026-12-29 · Windows Debug compiles at -O1 too
**Decision (user):** `KILN_DEBUG_OPTIMIZE` now covers clang-cl, which A-112 left at `/Od`. In CI (lavapipe, ASan) all Debug tests take 139 s instead of 314.
**Quirk:** `-O1` alone is not enough: CMake's Debug flags hold `/Ob0`, which keeps every small function a call even at `-O1`. `/clang:-finline` undoes it.
`/clang:` options come last on the command line, so they win over CMake's. cl.exe keeps `/Od` (its `/RTC1` can't be combined with optimization).

### A-118 · 2026-12-31 · The UI is black-grey slate in thick walnut frames; icons are crafted wood
**Decision (user, from variants in the game):** supersedes A-103's thin frame and lighter slate, on the menu, the finish card and the HUD alike.
Turned down: green and navy felt, dark walnut boards, and black marble: its veins distracted from the text, and drawing them from noise made the
Courses screen's overlay five times as slow (5.8 to 31 ms at 1080p on a Ryzen 9800X3D's integrated GPU). Icons are maple, walnut and brass objects in
one style (`game/assets/icons/README.md` says how each is made), not renders of the game's glass, apart from the marble on the Courses track and the creator's
medal. Medals are real metal in a thin walnut ring.

### A-119 · 2027-01-01 · Particles run on the CPU and are drawn after TAA, onto a copy
User decision: simulated on the CPU, drawn after the temporal resolve, no bloom. The resolved image is also the next frame's
history, so sparks drawn into it would leave trails: when there are any, it is copied to the HDR target (free by then) and
they go there, before tonemapping. Accepted price: glass neither refracts nor hides them, as it writes no depth.

### A-120 · 2027-01-02 · Kiln leads, in parts and soon in its own repository; Taw is a first-class game on it
**Supersedes:** A-116's home for Kiln, once PLAN 23.2 is done; until then it is developed here as before.
**Decision (user):** Kiln becomes a project of its own: a modern, cross-platform engine with a low footprint and advanced rendering, driven by visual
demos that live in its repository. Taw stays fully supported and takes Kiln at a pinned commit.
**Why now:** A-116 kept them together because no second project changed Kiln; the demos do.
**Parts:** each is a static library (`kiln::core`, `render`, `physics`, `audio`, `ui`, `debug_ui`), chosen at build time, and a part that is off isn't
downloaded. Turned down: plugins or virtual interfaces (cost in hot paths), and 64 KB demos (SDL, Vulkan setup and the C++ runtime rule them out).

## Findings

### F-003 · 2026-12-10 · Dependency build quirks: Jolt and SDL
**Absorbs:** F-002, F-004.
- Jolt 5.7 builds GPU compute shaders with `dxc` by default (fails without it): `JPH_USE_DX12/VK/MTL/CPU_COMPUTE`
  off.
- Jolt compiles with AVX2 by default (x86 CPUs from ~2015 on). Revisit before distributing builds.
- `SYSTEM` silences a dependency's headers in our code, not warnings from its own sources (SDL's are harmless).

### F-005 · 2026-12-10 · LeakSanitizer false positives from SDL's runtime-loaded libraries
SDL `dlclose()`s libraries it probed, and memory referenced from their static data is then reported as leaked from
`<unknown module>`. `sanitizer_support.cpp` (sanitizer builds only) makes `dlclose` a no-op and suppresses one real
foreign leak (`wl_proxy_create_for_id`, libwayland). It is an `INTERFACE` source: the linker would never pull a
libc-override object out of a static library.

### F-008 · 2026-12-10 · Clang 23 warns on partial designated initializers
`-Wextra` includes `-Wmissing-designated-field-initializers`, which flags the idiomatic Vulkan
`VkFenceCreateInfo{.sType = ..., .flags = ...}`. Disabled in `KilnOptions.cmake`; all other warnings stay errors.

### F-012 · 2026-12-10 · GCC builds have no LTO with lld, and Jolt must agree
**Absorbs:** F-029.
lld can't link GCC LTO objects, so GCC Release builds without LTO (a portability check, not the shipping build). Jolt
runs its own IPO check and turned LTO on for itself, which broke the GCC link; its `INTERPROCEDURAL_OPTIMIZATION`
now follows Kiln's `KILN_IPO_SUPPORTED`.

### F-013 · 2026-12-10 · Compiler caches and precompiled headers
**Absorbs:** F-039.
ccache refuses PCH compiles by default; with `-Xclang -fno-pch-timestamp` and PCH sloppiness clang hits 100%, GCC's PCH
files differ per build, so the GCC job disables PCH. On Windows ccache can't cache clang-cl's `-clang:` options at all;
sccache can, but not MSVC-style PCH, so Windows CI uses sccache with PCH off and fixed build paths. Windows' inbox
`tar` can't extract LLVM's `tar.zst` (zstd window too large); CI uses 7-Zip.

### F-015 · 2026-12-10 · Running Kiln headless: SDL's offscreen driver + lavapipe
**Absorbs:** F-011.
SDL 3.4's `offscreen` video driver creates Vulkan surfaces without a display. Arch installs lavapipe's ICD as
`lvp_icd.json` (no arch suffix); a wrong `VK_DRIVER_FILES` path shows up as "Installed Vulkan doesn't implement
VK_KHR_surface". A planted leak fails every layer; VMA's own assertion aborts before LSan prints.

### F-017 · 2026-12-10 · Copies in one command buffer race without a barrier
Two transfer commands in one command buffer may run in any order: a whole-buffer write then a sub-range patch gave a
sync-validation `WRITE_AFTER_WRITE`. `UploadBatch` rejects overlapping regions in one batch.

### F-022 · 2026-12-10 · Filtered importance sampling leaks the sky into the ground's irradiance
With the usual +1 mip bias, grazing samples read coarse cube mips that average across the horizon: the ground-facing
irradiance came out 12% too blue and the roughest specular mip 37% off. No bias plus more samples per coarser mip
(256 × 4 per level) brought both within ~2%. If bias shows up again, cap the LOD for grazing samples first.

### F-027 · 2026-12-11 · Jolt caps convex radii at 5 cm, and its casts see rounded shapes sharp
Jolt silently clamps convex radii to 0.05 m, and ray and shape casts use the sharp shape (contacts use the rounded
one). Kiln rejects larger radii and offers `collide_sphere()` for rounded queries. Convex hulls also lower their
radius at acute corners; Kiln checks the created radius equals the requested one.

### F-028 · 2026-12-11 · Jolt's broadphase allocates on every step while a body moves
`QuadTree::UpdatePrepare` allocates a small array whenever a moving body's bounds outgrow its node, so a rolling
marble allocates every tick. Kiln's Jolt allocation hooks keep a bounded cache of small freed blocks (16 B–16 KiB):
zero steady-state allocations, also with 300 moving bodies.

### F-030 · 2026-12-11 · GCC omits the allocation of a new-expression that doesn't escape
Allowed since C++14: a self test's `make_unique` made no counted allocation under GCC Release. The test stores its
pointers through `volatile` globals (calling `::operator new` directly made CodeQL report a malloc/delete mismatch).

### F-031 · 2026-12-11 · Jolt: activating an awake body resets its sleep timer
`AddForce`/`AddTorque` with `EActivation::Activate` reset the sleep timer of awake bodies, so a body nudged every few
steps never sleeps (a stopped marble crept at 4 mm/s). Kiln passes `Activate` only for sleeping bodies.

### F-033 · 2026-12-12 · A freely rolling sphere is not carried by an accelerating platform
Rolling without slipping, a solid sphere's centre follows only 2/7 of its surface's acceleration (the rest goes into
spin), so a marble rolls off a shuttle unless resistance acts relative to the surface (G-022). On a turntable it
orbits at 2/7 of the spin. Tuning movers starts from this physics.

### F-034 · 2026-12-13 · Windows STL and ABI differences
**Absorbs:** F-035.
MSVC's `monotonic_buffer_resource::release()` doesn't rewind into the initial buffer (libstdc++ does), so the frame
arena reconstructs the resource on reset. `alignof(max_align_t)` is 8 on Windows while default `new` alignment is 16,
and Jolt assumes 16: the allocation hooks use `__STDCPP_DEFAULT_NEW_ALIGNMENT__`.

### F-036 · 2026-12-13 · Stale Vulkan layer registry entries make the Windows loader log errors
The Windows loader reads every registered implicit/explicit layer manifest, and stale entries from uninstalled
overlays log errors that the validation summary counts. `VK_LOADER_LAYERS_DISABLE` doesn't help. Fix: delete the stale
registry values (machine state, not code).

### F-041 · 2026-12-13 · Software Vulkan on Windows has no headless surface
lavapipe on Windows lacks `VK_EXT_headless_surface` (both downloadable builds), dozen is Vulkan 1.2, SwiftShader lacks
push descriptors. lavapipe through a hidden Win32 window works. GitHub's Windows runners run elevated, and the loader
ignores `VK_DRIVER_FILES` for elevated processes, so CI also registers the ICD under
`HKLM\SOFTWARE\Khronos\Vulkan\Drivers`.

### F-042 · 2026-12-13 · GLM swizzles are off by default; Windows PowerShell 5.1 misreports native commands
`.yzw` on a `glm::vec4` doesn't compile without `GLM_FORCE_SWIZZLE` (not defined here): extract components explicitly.
Run `verify.ps1` under PowerShell 7: under 5.1 a native command's stderr makes `$?` false and builds look failed.

### F-046 · 2026-12-14 · CI's lavapipe doesn't average `textureGrad` cube footprints
The probe's footprint self test passed on local lavapipe and failed in CI, where `textureGrad` averaged nothing
despite anisotropy being enabled. `probe_reflection()` averages four explicit `textureLod` taps along the footprint
instead: the same on every driver.

### F-048 · 2026-12-14 · Wayland window visibility
**Absorbs:** F-006.
Wayland maps no window until something is presented. A compositor-minimized window arrives only as occluded
(xdg-shell has no minimized state), so `minimized()` stays false and rendering continues; `Window::occluded()` and
`consume_hidden()` track it.

### F-053 · 2026-12-18 · A found ccache overrode the sccache launcher: Windows CI was never cached
**Finding:** `KilnOptions.cmake` set `CMAKE_<LANG>_COMPILER_LAUNCHER` to ccache whenever `find_program` found one,
a plain `set()` that shadows the `-D...=sccache` CI passed. The Windows runner image has ccache, which can't cache
clang-cl (F-039) and ran the compiler uncached: sccache logged 0 compile requests and no sccache cache entry had
ever been saved, so every Windows CI build was cold. Now a given launcher wins (per language), CI passes sccache
through CMake's launcher environment variables, and `.github/scripts/check-sccache.ps1` fails a build sccache served
nothing. Measured: the Windows release build 7.6 → 3.5 min (PLAN Track C.7).

### F-054 · 2026-12-22 · TAA doesn't save a feature thinner than a pixel; filter it in the shader
The finish line blinked at a low angle: 0.3 m deep is about 0.4 pixels tall from 23 m, so pixels hit or miss it, and TAA
rejects the history each time. `line.frag` draws a mesh wider than the paint and blends paint and floor by the paint's
share of the pixel's footprint; checks average out analytically. Use the same for other thin markings.

### F-055 · 2026-12-22 · Indexing a constant array in a shader can copy the whole table to scratch, per use
The first sheet-based marble cost 12.9 ms instead of 2.9: about ten inlined lookups in a `const vec3[]` palette with a
dynamic index gave the shader 270 KB of scratch per wave (RADV). Halving the march's steps changed nothing. Looking the
colours up once when the look is decoded: no scratch, 1.2 ms. When a shader's cost doesn't follow its work, check
`Scratch size` with `RADV_DEBUG=shaderstats,nocache`.

### F-056 · 2026-12-22 · LeakSanitizer reports the NVIDIA Linux driver (CachyOS) and libdbus at exit
On CachyOS with NVIDIA's Linux driver 620.85.02 (`nvidia-utils`), not Windows, every Debug run reported 549 bytes in 12 allocations from `libnvidia-glcore`
and `libnvidia-glsi`, the same whatever the run's length, and one run a libdbus message; no stack had a frame of ours
beyond the allocator. Suppressed in `sanitizer_support.cpp`, extending F-005. The cause isn't confirmed:
`nvidia-utils` was repackaged that day (same driver version), and the older package wasn't tested. **Cost:** driver
memory held by a Vulkan object we forget to destroy no longer shows in LeakSanitizer on NVIDIA; the validation layers
and the VMA check still report the object.

### F-057 · 2026-12-22 · Optimized metal.frag hangs the GPU on NVIDIA's Linux driver
On CachyOS (driver 620.85.02, shaderc 2026.5) the Release build froze the whole desktop once the marble rolled in the
playground: Xid 109, `CTX SWITCH TIMEOUT`. With glslc's `-O`, 8 of 8 runs with a rolling marble hung; swapping in
only the unoptimized `metal.frag.spv` stopped it, and swapping any other group of shaders didn't. Its loops are bounded and
validation is clean, so a miscompile (spirv-opt or driver) is likely but not proven. `metal.frag` is built with `-O0`
through `kiln_add_shaders(... UNOPTIMIZED ...)`; try `-O` again after a driver or shaderc update, with work saved.
The hung runs had exited with 0: the hang only showed in the wait at shutdown, so `main` now calls
`Renderer::wait_idle()` before it reads `failed()`. A still marble doesn't trigger it, so the automated runs miss it.
**Narrowed down:** applying `spirv-opt -O`'s 44 passes one by one, the shader is clean after pass 16 (`ssa-rewrite`,
one run) and hangs after pass 19 (dead code removal, `ccp`, dead code removal). Both versions pass `spirv-val`. Not
the cause: the returns inside `screen_reflection()`'s loop (rewritten to one exit, still hung), nor `sun_occlusion()`
(without its early return, and left out of floor reflections: both still hung).
