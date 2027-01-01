# Taw — Usage

Reference for running Taw beyond playing it: options, debug keys, benchmark, screenshots, levels and saved files.
Building and the game's controls are in the [README](../README.md).

## Command-line options

| Option | Effect |
|---|---|
| `--level <file.toml>` | Load a level file (default: `levels/level1.toml` next to the executable) |
| `--generate <difficulty>-<seed>` | Start on a generated course, as `4-48213` ([below](#generated-courses)) |
| `--generator-sweep <n> [difficulty]` | Generate `n` courses, of one difficulty or of each in turn, and drive a marble through each, both ways round its forks, without a window; exits with 1 if one can't be finished or a fall skips too much of it. Logs per difficulty how long, fast and varied the courses are; 1000 take two to three minutes |
| `--playground` | The physics and handling playground: every piece as a test station |
| `--test-scene` | The lighting test scene instead of a level |
| `--marble-seed <n>` | A marble's look instead of the one picked in the menu, 0 to 16777215. 16777152 to 16777159 are the designed ones, any other is random. Benchmark and screenshot runs use 1 by default |
| `--fullscreen` | Start fullscreen |
| `--size <width>x<height>` | Window size (default 1280x720) |
| `--present-mode mailbox\|fifo\|immediate` | Default `fifo` (vsync); `mailbox` for `--benchmark` |
| `--max-fps <n>` | Frame cap, 0 = uncapped. `fifo` defaults to uncapped (vsync paces it), the others to the display's refresh rate |
| `--samples <1..16>` | Temporal anti-aliasing: jittered frames each pixel accumulates (default 4; 1 = off) |
| `--no-occlusion` | No ambient occlusion, to compare |
| `--probe-size <64..512>` | Face size of the reflection probe the marble's glass shows, a power of two (default 256) |
| `--probe-interval <frames>` | That probe's capture cadence (default: every 3rd frame) |
| `--debug-menu` | Start with the debug panel open (never in benchmark and screenshot runs) |
| `--run-for <seconds>` | Exit after this long |
| `--self-test [topic]` | Run Taw's self tests, or only one topic's (`camera`, `saves`, `controller`, ...; an unknown name lists them all; the engine's are `kiln-tests [topic]`, beside `taw`); exits with 0 on success |
| `--benchmark` | See [Benchmark](#benchmark) |
| `--screenshots`, `--screenshot` | See [Screenshots](#screenshots) |
| `--ui hud\|hud-missed\|tutorial\|tutorial-finish\|finish\|finish-creator\|finish-slow\|finish-pad\|menu\|menu-courses\|menu-tutorial\|menu-locked\|menu-random\|menu-saved\|menu-marbles\|menu-marbles-locked\|menu-controls\|menu-controls-pad\|menu-settings` | Draw that piece of UI with sample data over a benchmark or screenshot run |

## Debug keys

| Key | Action |
|---|---|
| `F1` | Debug panel: frame stats, marble state, live tuning (not saved). A run with tuned marble dynamics saves no best or ghost |
| `F` | Fly camera: `W`/`S` forward/back, `A`/`D` strafe, `Q`/`E` down/up, arrow keys turn, `Shift` faster |

## Benchmark

`taw --benchmark` shows each `[[view]]` of `levels/benchmark.toml` for 4 s (measured after 1 s of settling), saves a
screenshot of each, logs one table of fps and per-pass GPU times, then exits.

- It runs uncapped unless `--max-fps` is given. `--level` picks another level with views.
- Resizing, minimizing or hiding the window starts the run over.
- A run stopped before its table exits with status 1.

Use it for before/after numbers on rendering changes ([PERF.md](PERF.md)).

## Screenshots

Images go to `screenshots/` in the working directory (gitignored; run from the repository root), or to
`--shots <directory>`.

| Command | Saves |
|---|---|
| `taw --screenshots [--level <file>] [--view <name>]` | One PNG per `[[view]]` (default level `benchmark.toml`) in `<level>/latest/`; the run before is kept in `<level>/previous/` |
| `taw --screenshot --camera x,y,z --target x,y,z` | One image from any pose, as `<level>/shot.png` (default level `level1.toml`) |
| `F12` in play | The current frame, in `manual/` (the newest 20 are kept) |

`--screenshot` also takes `--marble x,y,z`, `--level`, `--marble-seed` and `--at <seconds>` (how long the scene runs
first; default 1).

`F12` logs its pose as `--screenshot` flags and as a `[[view]]` block to paste into the level file. If the level's path
contains an apostrophe, the flags hold a placeholder and the path is on the next log line.

## Levels

Levels are TOML files in `game/levels/`. The format is described by the comments in
[level1.toml](../game/levels/level1.toml) and [playground.toml](../game/levels/playground.toml), which has every piece.

- The build copies levels next to the executable. To try an edit without rebuilding:
  `taw --level game/levels/level1.toml`.
- A broken file stops the game with the file, line and key at fault.
- `[collapse]` makes the track fall away behind the marble (Insane courses have it): `ways` are lists of `[x, y, z, seconds]` along the route, and each
  piece falls at the time of the place nearest to it. Optional: `pace` (times as fast as those seconds), `head_start` (seconds it waits when the marble leaves the
  start or a checkpoint), `lead` (how many seconds ahead the marble may get before it comes faster) and `catch_up` (how much faster for each second beyond that).
  The debug panel (F1) has the same settings under "Falling track".
- `[marble]` gives a level a marble that handles differently: `push` (m/s²), `top_speed` (m/s, where the push fades out), `assist` and
  `cornering` (m/s²); what it leaves out stays ordinary. Insane random courses have one.
- A course's picture in the menu is taken from its `[[view]]` named `menu`. After changing that view or the layout, take it
  again: `cmake -D TAW=build/release/taw -P tools/course_pictures.cmake` (needs ImageMagick 7), then build.
- `[[prompt]]` with `teaches` (`roll`, `camera` or `jump`), a `position` and a `radius` (metres) shows that control's keys near the place.
  A level with any is a tutorial, as `tutorial.toml` is: no clock, best or ghost. The game starts in that one while there is no
  `progress.toml` (not with `--run-for`).
- Raise a course's `revision` when a layout change makes old times incomparable: its saved best and ghost are dropped.

### Generated courses

The menu's Courses screen has a "Random" tab: pick a difficulty, 1 to 5, to play a new course of it. After its finish, `Enter` (the
bottom button) makes another. The same difficulty and seed, shown as its name, give the same course on every machine, as
long as the generator's version (in the file's first line) is the same.

Each is written as an ordinary level file, `generated/random-<difficulty>-<seed>.toml` in the folder of
[saved files](#saved-files). Only the newest 10 are kept: "Save this course", on the same tab, copies the one being played to
`courses/`, and the "Saved" tab lists those, to play or delete (it asks first). `N` while playing one
makes another of the same difficulty. Generated courses save no best times or ghosts.

## Marbles

"Marbles" in the menu shows the eight designed marbles; the one picked is kept for the next start. After changing a
marble's look (`game/src/marble_look.hpp` and `game/shaders/marble_look.glsl`, kept in step), take the pictures again:
`cmake -D TAW=build/release/taw -P tools/marble_pictures.cmake` (needs ImageMagick 7), then build.

## Saved files

Kept in `~/.local/share/Taw/` on Linux and `%APPDATA%\Taw\` on Windows:

| File | Contents |
|---|---|
| `progress.toml` | Best times, unlocks, stars taken, last course. An unparsable file is renamed `progress.toml.bad` and play starts fresh |
| `ghosts/<course>-r<revision>.ghost` | Each course's best run. Unreadable or outdated ones are ignored |
| `settings.toml` | The race ghost, controller rumble and animations on/off settings, and the marble picked |
| `generated/` | The newest 10 generated courses |
| `courses/` | The generated courses you saved, each with a picture (`.png`) for the menu |
| `pipeline_cache.bin` | Vulkan pipeline cache; safe to delete |

## Windows notes

- The toolchain is clang-cl with the MSVC standard library; `cl.exe` is not supported.
- `windows-debug` has AddressSanitizer only: UBSan and LeakSanitizer coverage comes from the Linux Debug build.
- Runs need a real display and GPU, as SDL's offscreen driver has no headless Vulkan surface on Windows.
