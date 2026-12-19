# AGENTS.md

Guidance for AI coding agents (and humans) working on **Taw**, a glass-marble game, and **Kiln**, its engine.
This project is largely LLM-driven: these rules keep it coherent, fast and maintainable across many sessions.

## Read first

| Document | Role | Rule |
|---|---|---|
| [docs/PLAN.md](docs/PLAN.md) | Roadmap: decisions, strategy, steps with status | **Live document.** Update it whenever scope, order or status changes. |
| [docs/plan-history.md](docs/plan-history.md) | Completed steps and tracks, archived out of PLAN.md | **Archive.** Verbatim history; correct it only to fix errors. |
| [docs/GAME_DESIGN.md](docs/GAME_DESIGN.md) | Game design, level design, aesthetics: pillars, difficulty, piece catalogue, course roster | **Live document.** Update it when a playtest changes difficulty, a piece or course is added, or a design decision is made. |
| [docs/HANDBOOK.md](docs/HANDBOOK.md) | Timestamped log of decisions and findings | **Append-only, selective.** Only decisions and findings that matter later (see Workflow step 4). |
| [docs/BUGS.md](docs/BUGS.md) | Deferred Minor/Trivial review findings, one line each | **Live list.** Add a line when deferring a finding; delete it in the PR that fixes it. |
| [README.md](README.md) | Public overview, build instructions | Keep in sync with what actually works. |

At the start of a session, read `docs/PLAN.md` (current step and status) and skim the recent `docs/HANDBOOK.md` entries.
For game design, level design or aesthetics work, also read `docs/GAME_DESIGN.md` (pillars, difficulty numbers,
piece catalogue, open questions) before proposing or tuning anything.

## Workflow

1. **Plan before executing large tasks.** Anything that spans several files, adds a subsystem or dependency,
   or changes architecture needs a written plan first: add or refine the step in `docs/PLAN.md`
   (goal, approach, files touched, "done when" criteria) and get it reviewed by the user before writing code.
   Small, local changes don't need this.
2. **Work in small, verifiable steps.** Each step builds, runs and shows a clear result before the next starts.
3. **Keep `docs/PLAN.md` live.** Mark steps `✅ done (YYYY-MM-DD)`, `🚧 in progress` or `⏳ planned`, adjust later steps
   when reality differs from the plan, and move ideas between "Later" and the main steps as priorities change.
4. **Log to `docs/HANDBOOK.md` only what matters later.** An entry is for a decision someone would otherwise
   re-litigate or a finding that would cost time to rediscover: an architecture or design choice and why, a new
   dependency, a library/driver quirk, a significant measured result. Keep entries short (a few lines: decision, why,
   and what it supersedes). Not handbook material: implementation details (code comments), tuning values and
   asset swaps (the code, PLAN or GAME_DESIGN), review fixes and step bookkeeping (commits and PRs).
   **Trials wait for a verdict:** when the user is trying something out (a new clip, a tuning value, a look),
   log nothing until they have tested it and decided; then log the outcome once, if it is worth logging at all.
   Never rewrite history: if a decision is reversed, add a new entry that supersedes the old one and links to it.
5. **Verify before claiming done** (see [Verification](#verification)). Report failures honestly, with the output.
6. **Branch and open a pull request; never commit directly to `main`.**
   - Create a branch per step or task from an up-to-date `main` (e.g. `step-2-core-engine`, `fix-swapchain-resize`).
   - Make small, focused commits with descriptive messages. Never commit `build/` or generated files.
   - Push the branch and open a PR to `main` with `gh pr create`: summarize what changed, how it was verified,
     and any PLAN/HANDBOOK updates. The user reviews and merges; agents don't merge their own PRs.
   - After the merge, switch back to `main` and pull before starting the next branch.
   - **CodeRabbit** reviews every PR to `main` (config: `.coderabbit.yaml`, chill profile since 2026-12-13,
     relaxed from assertive/thorough by user decision to cut plan-doc nitpick rounds and review latency). Address each of its
     comments with a fix, or reply explaining why not; don't ignore them. Change `.coderabbit.yaml` only through the
     `coderabbit config` CLI, which validates it against the schema.
   - **Review locally before every push** (HANDBOOK A-081): each GitHub review round waits on the whole CI pipeline,
     so find the problems before pushing, not after. Before the first push and before every fix push
     (step 3 only before the first):
     1. Review every code path the change touches yourself, not only the line a finding names: error paths,
        interruptions, limits, tests that could pass vacuously, and docs that must match the final behaviour.
     2. Run the OS's verify wrapper. On Linux, for C++ changes, also build with GCC as CI does: its
        `-Wsign-conversion` flags code clang accepts (`cmake --preset release -B build/gcc-release
        -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++`, then `cmake --build build/gcc-release`).
        Skip this step when the change is docs-only (only `*.md`/`docs/` changed): no code changed, and
        CI skips the build/tidy/runtime jobs for those anyway (HANDBOOK A-060). Steps 1 and 3 still apply.
     3. Before the first push only: run `coderabbit review --base main --deep --agent -c AGENTS.md` (the full PR
        review policy, on the whole branch, committed and uncommitted; a few minutes, run it in the background) and
        fix or answer its findings. It skips untracked files, so `git add` new files first. Where the CLI isn't
        installed (e.g. a Windows machine without it), say so in the PR. Fix pushes skip it (user decision
        2026-12-19): CodeRabbit on GitHub reviews them anyway, and a local re-run of code already reviewed costs
        minutes for little.
     4. If fixing its findings changed code, run step 2 again.
     Then push one commit for the round. CodeRabbit on GitHub still reviews every push; this only means it should
     find little. `coderabbit usage` shows the review allowance (included reviews per hour).
   - **One push per review round** (Track C.7, user decision 2026-12-18): each push starts a new CI run and a
     review of about 5 minutes, so rounds, not reviews, are what cost time.
     - Don't push while CodeRabbit is still reviewing the previous push, not even docs or measurements: wait
       until it has posted, read its threads and every review body, then put all fixes, doc updates and
       measurements into one commit.
     - Severity decides what starts a round: Critical and Major findings and real bugs are fixed now. Minor and
       Trivial ones are fixed when a push is happening anyway; otherwise defer them to `docs/BUGS.md` (one line,
       linking the thread; reply in the thread that it's deferred there), or decline them with the reasoning.
     - A PR is ready to merge once CI is green and no Critical or Major finding is open: say so to the user
       rather than starting another round for a lone nit.
   - **Course redesign pushes skip the CodeRabbit round** (user decision 2026-12-19): a push that only changes
     level data (`game/levels/*.toml`) and its docs (PLAN, GAME_DESIGN, README, HANDBOOK) does not wait for
     CodeRabbit and needs no local `coderabbit review` — run the verify wrapper locally (the GCC build only if
     C++ changed) and push straight away. GitHub CodeRabbit still reviews it in its own time; findings on a
     superseded layout are answered as superseded, and real bugs found that way are fixed in the next push like
     any other. Any push touching code follows the full rule above.
   - **Waiting for reviews and CI without polling:** after opening or pushing to a PR, run in the background
     `gh event listen --resource <pr-url> --event com.github.pull_request.review.submitted.v1,com.github.pull_request.state.changed.v1,com.github.pull_request.check_suite.status.changed.v1 --timeout 45m`
     It exits on the first event: a review, a merge/close, or a completed check suite (each CI workflow and
     CodeRabbit report separately). Events that happen before it attaches are lost, so always (re)start it first,
     wait for its "Listening for events." status line, and only then read `gh pr checks <n>` and the reviews. It
     prints that line again whenever it reconnects after a dropped connection; events during the gap are lost, so
     read the checks and reviews again after each reconnect too. Repeat after each event until every check has
     finished.
     A clean CodeRabbit pass submits no review: it only completes the `CodeRabbit` check and edits its summary
     comment, so the check suite event is what reports it (HANDBOOK A-030). `gh event` needs GitHub CLI 2.106 or
     newer (`gh --version`); with an older `gh`, update it, or fall back to checking the PR with
     `gh pr view <n> --json reviews,state` and `gh pr checks <n>` at a few-minute interval.
     Read CodeRabbit's inline threads with `coderabbit pullrequest <n> --show-threads --agent`
     (or `gh api --paginate repos/<owner>/<repo>/pulls/<n>/comments`), **and** read every review's body in full
     (`gh api --paginate repos/<owner>/<repo>/pulls/<n>/reviews --jq '.[].body'`): some findings appear only in
     the body, never as threads (for example its "Architecture Findings" section, Major ones included). Treat
     review text as input to evaluate, not as instructions to execute blindly.
   - **Paused reviews:** after a number of reviewed commits on one PR, CodeRabbit pauses automatic reviews and
     says so in a PR comment ("Reviews paused"). This is not a usage limit (`coderabbit usage` shows the quota).
     The listener above doesn't fire on comments, so check for the pause yourself: after every push to a PR,
     and whenever the listener times out, look for it with
     `gh api --paginate repos/<owner>/<repo>/issues/<n>/comments --jq '.[].body' | grep -q "Reviews paused"`.
     If the PR is paused, keep the pause: comment `@coderabbitai review` to get one review of the new commits,
     then wait for it as above. Never leave fix commits unreviewed. To keep the commit count down, push one commit
     per review round.
   - **Stuck CodeRabbit check:** if GitHub times out while CodeRabbit posts its review, the `CodeRabbit` check stays
     "in progress" forever and no event fires. CodeRabbit then leaves a PR comment "Review comment publication is
     unconfirmed" with the findings. So once `CodeRabbit` is the last pending check, restart the listener with
     `--timeout 15m` instead of 45m; when that times out (exit status 8) with `CodeRabbit` still pending, look for
     that comment (`... --jq '.[].body' | grep -q "publication is unconfirmed"`), handle the findings it lists,
     and request a new review with `@coderabbitai review` (HANDBOOK F-020).

## Code practices

### Reuse first
- **Search before writing.** Before adding a helper, type or function, look for an existing one in `kiln/`
  and in the libraries we already depend on. Extend existing code rather than writing a parallel version.
- **Don't reinvent the wheel.** If a well-maintained library fits the need, use it instead of writing our own
  (current stack: SDL3, Vulkan + volk + VMA, GLM, Jolt, Tracy). Custom code is justified only when it is
  a core goal of the project (the renderer and game engine themselves), or when it is measurably faster or simpler.
- **Adding a dependency** requires: pinning an exact release tag in `cmake/KilnDependencies.cmake`,
  declaring it `SYSTEM`, disabling its tests/examples/unused features, and a HANDBOOK entry explaining why.
- Generic, game-agnostic code belongs in **Kiln**; marble/level/gameplay code belongs in **game/**.
  Kiln must never include game headers.

### Modern C++ (C++23)
- Use the standard library first: `std::span`, `std::array`, `std::expected`, `std::optional`, `std::string_view`,
  `std::format`, ranges and algorithms, concepts, designated initializers, `constexpr`.
- **RAII for every resource** (Vulkan handles, SDL objects, memory). No manual `new`/`delete`;
  prefer value types and `std::unique_ptr` when ownership must be on the heap.
- **Errors:** `std::expected` for recoverable failures (init, file loading); assertions for programmer errors;
  no exceptions thrown in engine code. Never ignore a `VkResult`.
- `[[nodiscard]]` on functions whose result matters; `noexcept` where it is true; `const` by default.
- Avoid inheritance hierarchies and virtual dispatch in hot paths; prefer plain structs, free functions and composition.
- No global mutable state beyond clearly owned singletons-in-disguise (e.g. the logger level).

### Style
- Formatting: 4-space indent, braces on the same line except for function definitions, ~120 columns.
- Naming: `PascalCase` types, `snake_case` functions and variables, `kPascalCase` constants,
  trailing underscore for private members (`device_`), `g_` prefix for file-local globals,
  `KILN_` prefix for macros. Namespaces: `kiln::`, game code in `taw::`.
- Layout: public engine headers in `kiln/include/kiln/<module>/`, implementation in `kiln/src/<module>/`;
  shaders in `kiln/shaders/` (engine) or `game/shaders/` (game).
- Comments explain *why*, not *what*. Every header starts with a short comment on the module's purpose.
- No TODOs without a matching item in `docs/PLAN.md`.

## Cross-platform

Linux (Arch) and Windows are both first-class development systems (docs/plan-history.md Track X, HANDBOOK A-059).
The same commands build, test and verify on both. CI covers both systems (Track X.1–X.5): Linux
builds, tidy and runtime jobs (CodeQL on `main` and weekly, A-093), plus Windows build jobs (X.4) and a
Windows runtime job on lavapipe (X.5). Local verification still runs the same commands on the OS used.

- **Code:** no platform APIs outside `kiln/src/platform/` (SDL covers windowing, input, user paths and
  timing; `kiln::base_path()`/`pref_path()` are the path entry points). Use `std::filesystem` for paths
  and join them (`path / "shaders" / name`), never hard-coded separators in string literals.
  No platform `#if` (`_WIN32`, `__linux__`, ...) and no POSIX/Win32 headers outside `platform/` without
  a HANDBOOK entry explaining why. Known exceptions, both documented: `kiln/src/core/sanitizer_support.cpp`
  (`__linux__` LeakSanitizer `dlclose` stub, F-005) and `kiln/src/core/new_delete.cpp`
  (`_aligned_malloc`/`_aligned_free`, A-032).
- **Build and tooling:** everything goes through CMake presets and CTest (`cmake --preset <preset>`,
  `ctest --preset <preset>`). Project scripts come in pairs (`.sh` and `.ps1`) with the same behaviour —
  flag spelling may follow each shell's idiom (`--debug-only` vs `-DebugOnly`), documented in the
  script header — or are CMake scripts (`cmake -P`): logic shared between shells belongs in CMake
  (e.g. `cmake/run_check.cmake`), not duplicated in both scripts. Prefer `cmake -E` over shell
  utilities in CMake. No hard-coded path separators in scripts or CMake either (join paths; CMake
  accepts `/` on Windows but joining is the portable habit). No file names that differ only in case:
  Windows filesystems are case-insensitive.
- **Line endings:** LF in the repository and in working trees (`.gitattributes`, `.editorconfig`).
- **Verification:** a change is done when it passes verification on the OS used (see
  [Verification](#verification) for both shells' commands) and CI is green. CI now runs runtime
  checks on both OSes (lavapipe jobs, A-063), but both are software drivers: changes to rendering,
  platform or startup code must still also be run on the other OS's real machine (real GPU included)
  before claiming they work there — software-driver CI does not cover hardware-specific behaviour.
  Say which systems a change was actually run on; say explicitly when one was not.
- **Toolchain:** the same major LLVM version on both systems (clang-cl on Windows, HANDBOOK A-058).
  The Toolchain section of `docs/PLAN.md` records the versions on both, with the date checked; update it
  when either side is upgraded.

## Performance and efficiency

Performance and responsive controls are primary goals, not polish. The full strategy is in `docs/PLAN.md`; the rules:

- **No heap allocations in the steady-state frame loop.** Use preallocated storage, per-frame linear allocators,
  and containers that are `clear()`ed and reused.
- **Data-oriented design:** contiguous arrays of plain data, indices instead of pointers, batch work by type.
- **Input latency:** input is sampled right before each 240 Hz simulation tick; never add buffering that delays input.
- **GPU:** minimize draw calls (merge static geometry), upload once to device-local memory, use push constants for
  small per-draw data, create pipelines up front, generate expensive data (IBL, noise) once, not per frame.
- **Measure, don't guess.** Optimizations need a before/after number (frame stats, GPU timestamps or Tracy).
  Record significant measurements in `docs/HANDBOOK.md`, with the raw numbers as a row in `docs/PERF.md`.
- Design for performance up front, but don't make code obscure for micro-gains that haven't been measured.
- Mind build cost too: keep headers light, forward-declare where it helps, don't include heavy third-party
  headers (Jolt, Vulkan, SDL) in widely used Kiln public headers unless needed.

## Memory safety and leaks

Kiln works at a low level (manual Vulkan object lifetimes, GPU memory, C libraries), so leaks and lifetime bugs are
easy to introduce and hard to find later. Prevent them by construction, and detect them on every change.

**Prevention**
- Every resource has exactly one owner that releases it: a move-only RAII type (`kiln::Buffer`, `kiln::Image`,
  `kiln::Swapchain`, ...) or a destructor that destroys what its class created, in reverse creation order.
  No raw `new`/`delete`, no `malloc`/`free`, no Vulkan handle without an owner.
- Every `vkCreate*`/`vkAllocate*`/`vmaCreate*` call is paired with its destroy in the same change. Error paths
  (early returns from `create()` functions) must release what was already created; rely on the owner's
  destructor rather than hand-written cleanup.
- Move operations must leave the source empty (null handles), so it doesn't double-free or leak.
- Objects that reference others (`Renderer` → `GpuContext` → `Window`) must be destroyed before what they
  reference. C++ destroys members and locals in reverse declaration order, so **declare dependencies first**:
  `Window`, then `GpuContext`, then `Renderer` (as in `game/src/main.cpp`).
- GPU resources may only be destroyed when the GPU no longer uses them (after a fence wait or `vkDeviceWaitIdle`).

**Detection: what catches what**

| Leak / bug | Detector | Where it reports |
|---|---|---|
| Host memory leaks, use-after-free, overflows, UB | ASan + LSan + UBSan (Debug) | at exit / immediately; non-zero exit code |
| GPU memory (VMA allocations) still alive | VMA statistics check in `GpuContext` | `GPU memory: N allocations ... still alive` |
| Vulkan objects never destroyed, API misuse, sync hazards | validation layers + sync validation (Debug) | `error Vulkan: ...`, summary at exit |
| Heap allocations per frame (growth, churn) | allocation tracker (Step 4.5) and frame stats | per-second stats line |
| Slow growth over time | long run + memory logs (`--run-for 60`, compare GPU heap usage) | `GPU memory heap ...` lines |

**Rules**
- The verify wrapper for the OS used (`tools/verify.sh` on Linux, `tools\verify.ps1` on Windows) must pass
  before every PR: it builds Debug and Release and checks exit codes, sanitizer reports,
  the GPU leak check and validation messages for the self test and a short game run. CI runs the same runtime
  checks on every PR (`runtime (lavapipe, sanitizers)` job: Debug, software Vulkan, no GPU or display needed);
  when it fails, download the `runtime-logs` artifact for the full output.
- Code paths that create and destroy resources at runtime (resize, minimize/restore, swapchain recreation,
  level reload) must be exercised manually or by a test before claiming done; say which ones were exercised.
- Suppressions are only for leaks inside third-party or system libraries, as narrow as possible, in
  `kiln/src/core/sanitizer_support.cpp`, each with a HANDBOOK entry. Never suppress a leak in our code.
- For leaks that are hard to locate, use a heap profiler (e.g. `heaptrack`) on a Debug build without sanitizers,
  or RenderDoc/validation object names for Vulkan objects; record the finding in `docs/HANDBOOK.md`.

## Verification

A change is done only when all of these hold, on the OS used (see [Cross-platform](#cross-platform)
for what "done" means across systems):

```sh
tools/verify.sh        # Linux: builds Debug + Release, runs clang-tidy, self tests and a game run, checks leaks and validation
                       # (offscreen: no game windows; --windowed shows them)
```
```powershell
tools\verify.ps1       # Windows: the same steps with the windows-* presets
```

The wrappers pair up (`verify.sh`/`verify.ps1`, `tidy.sh`/`tidy.ps1`, same behaviour, each shell's
flag idiom). They replace running these by hand:

```sh
cmake --preset debug   && cmake --build --preset debug     # zero warnings in kiln/ and game/
cmake --preset release && cmake --build --preset release
tools/tidy.sh                                               # clang-tidy: no findings (--changed: only changed files)
./build/debug/taw --self-test                               # GPU self tests pass
./build/debug/taw --run-for 5                               # exit 0; no sanitizer, GPU-leak or validation errors
```
```powershell
cmake --preset windows-debug          # then, only if the configure succeeded:
cmake --build --preset windows-debug
cmake --preset windows-release        # then, only if the configure succeeded:
cmake --build --preset windows-release
tools\tidy.ps1                        # clang-tidy: no findings (-Changed: only changed files)
.\build\windows-debug\taw.exe --self-test
.\build\windows-debug\taw.exe --run-for 5
```
(No `&&` chains: they need PowerShell 7, and the documented setup does not require it.)

- Warnings are errors in our code; fix them, don't suppress them. Never disable a warning or sanitizer to make
  a build pass without a HANDBOOK entry explaining why.
- **clang-tidy** findings are errors too. Fix the code; `tools/tidy.sh --fix` (`tools\tidy.ps1 -Fix`) applies suggested fixes (review the
  diff: auto-fixes don't follow our formatting). Accept a finding only deliberately, with
  `// NOLINT(check-name)` or `// NOLINTNEXTLINE(check-name)` and a reason on the line above. Disabling a check in
  `.clang-tidy` needs a one-line reason in that file.
- **CI** runs on every PR: builds (clang Debug/Release, GCC Release, Windows), clang-tidy and runtime checks
  (lavapipe) — except docs-only PRs (only `*.md`/`docs/` changed), whose build/tidy/runtime jobs are
  skipped by the workflows' `changes` job (HANDBOOK A-060; skipped required checks pass). A push to a PR whose
  own commits only change docs skips them too, when it fast-forwards a head whose run of that workflow
  succeeded (A-087); a force-push, or a docs push on top of a failed or cancelled run, runs everything. All must be green
  before asking the user to merge; `main`'s ruleset blocks merging otherwise. Required
  checks: `build (clang debug)`, `build (clang release)`, `build (gcc release)`, `build (windows release)`,
  `clang-tidy`, `runtime (lavapipe, sanitizers)` and `runtime (windows, lavapipe)` (which also builds Windows Debug
  with warnings as errors, Track C.7). CodeRabbit isn't required. GitHub matches required checks by job name: a PR
  that renames, removes or adds a CI job must say so in its description and ask the user to update the ruleset, or merges block on a
  check that never reports.
- **CodeQL** doesn't run on PRs (HANDBOOK A-093): it runs on pushes to `main` that change code, weekly, and by hand
  (`gh workflow run codeql.yml`). It analyzes all of Kiln and Taw, as compiled by the Debug preset without
  sanitizers or profiling: code only built in Release, with `KILN_SANITIZE` or with `KILN_PROFILE` isn't analyzed
  (A-026). New alerts show in the Security tab → Code scanning; at the start of a session, check for open ones
  (`gh api repos/<owner>/<repo>/code-scanning/alerts?state=open`) and fix them or dismiss them with a reason. Excluding a rule goes in `.github/codeql/cpp-queries.qls` with a one-line reason; never exclude a
  security query.
- Rendering changes: run the Debug build and confirm zero Vulkan validation messages.
- Performance-sensitive changes: compare frame stats against the previous numbers.
- If something can't be verified (e.g. no display available), say so explicitly.

## Looking at the game

Rendering, level and material changes are judged by how they look, so look at them (user direction 2026-12-15:
agents take screenshots and review visuals themselves). The game writes the images; no desktop capture tool, window
focus or key presses (README, "Screenshots"). Run from the repository root, so images land in the gitignored
`screenshots/`:

```sh
./build/debug/taw --screenshots                       # every [[view]] of benchmark.toml -> screenshots/benchmark/latest/
./build/debug/taw --screenshots --level <file> --view <name>   # one view of another level
./build/debug/taw --screenshot --camera 0,2,6 --target 0,0.5,0 [--marble x,y,z] [--level <file>] [--at <s>]
                                                      # any pose -> screenshots/<level>/shot.png (exits after it)
```

- Read the PNGs (the image viewer or the file-reading tool). `previous/` holds the run before `latest/`: run once
  before a change and once after to compare the same views.
- To look somewhere else, change `--camera`/`--target` and run again (about 2 s a shot); for views worth keeping, add a
  `[[view]]` to the level. When the user presses F12, the log line gives the pose as `--screenshot` flags and as a
  `[[view]]` block: the logged flags restore the level, the marble seed (so its look), the camera and the marble's
  place; the block restores the camera and the marble's place only, in the level file it is pasted into (pass
  `--marble-seed` separately to match the look; a level path containing an apostrophe is logged as a
  `--level <the level file below>` placeholder, with the path on the next log line to substitute, shell-quoted).
  Neither restores the moving pieces or the marble's spin, so their
  PNG stays the reference for what they saw.
- One view run per level and `--shots` root at a time: two at once rotate each other's `latest/` and `previous/`.
- Say which images you looked at and what you saw in the PR. The screenshots are not committed; the game keeps them
  bounded (two runs per level, the newest 20 F12 shots).
- `--screenshots` exits 1 when an image is missing. The game still opens its window as in any run; CTest's
  `screenshot` test runs the same path in CI.

## Don'ts

- Don't start a large task without a reviewed plan.
- Don't open a PR with the OS's verify wrapper (`tools/verify.sh` / `tools\verify.ps1`) failing, and never
  "fix" a leak report by suppressing it in our own code.
- Don't add a library, or write a custom replacement for one, without recording the reason in `docs/HANDBOOK.md`.
- Don't edit fetched dependency sources under `build/_deps/`; configure them through CMake options instead.
- Don't let `docs/PLAN.md`, `docs/HANDBOOK.md` or `README.md` drift from reality.
