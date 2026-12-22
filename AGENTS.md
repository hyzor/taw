# AGENTS.md

Guidance for AI coding agents (and humans) working on **Taw**, a glass-marble game, and **Kiln**, its engine.
This project is largely LLM-driven: these rules keep it coherent, fast and maintainable across many sessions.

<!-- BEGIN SHARED: devnotes-pointer source=DevNotes/_shared/agent-workflow/devnotes-pointer.md -->
> **Shared workflow text:** the sections of this file between `SHARED` markers are rendered from the
> DevNotes vault, which sits beside the other project checkouts as a sibling directory named `DevNotes`
> (on this machine: `~/Projects/hyzor/DevNotes`, or `$DEVNOTES_HOME` if set — find it by looking for
> `_shared/agent-workflow/` under that root). Don't edit between markers: edit the fragment in DevNotes
> and re-render it (see DevNotes' README). Everything outside the markers is local to this repo.
<!-- END SHARED: devnotes-pointer -->

## Read first

| Document | Role | Rule |
|---|---|---|
| [docs/PLAN.md](docs/PLAN.md) | Roadmap: decisions, strategy, steps with status | **Live document.** Update it whenever scope, order or status changes. |
| [docs/plan-history.md](docs/plan-history.md) | Completed steps and tracks, archived out of PLAN.md | **Archive.** Verbatim history; correct it only to fix errors. |
| [docs/GAME_DESIGN.md](docs/GAME_DESIGN.md) | Game design, level design, aesthetics: pillars, difficulty, piece catalogue, course roster | **Live document.** Update it when a playtest changes difficulty, a piece or course is added, or a design decision is made. |
| [docs/HANDBOOK.md](docs/HANDBOOK.md) | Timestamped log of decisions and findings | **Append-only, selective.** Only decisions and findings that matter later (see Workflow step 4). |
| [docs/BUGS.md](docs/BUGS.md) | Deferred Minor/Trivial review findings, one line each | **Live list.** Add a line when deferring a finding; delete it in the PR that fixes it. |
| [README.md](README.md) | Public overview, build instructions | Essentials only; keep in sync with what actually works. |
| [docs/USAGE.md](docs/USAGE.md) | Options, debug keys, benchmark, screenshots, levels, saved files | Update it when any of these change; details go here, not in README. |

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
   When a (sub-)step is done, move its text verbatim to `docs/plan-history.md` and leave a one-line summary in
   PLAN, plus anything still open from it; done items leave "Later" too.
4. **Log to `docs/HANDBOOK.md` only meaningful decisions and findings.** The bar is high: add an entry only for
   (a) an architecture or design decision someone would otherwise re-litigate, (b) a quirk or finding that would
   cost real time to rediscover, or (c) a significant measured result that changes future work. When in doubt,
   skip it — commits, code comments, PLAN and GAME_DESIGN carry the detail. Never handbook material: docs or
   scaffolding syncs and shared-fragment renders, review fixes and step bookkeeping, per-playtest iterations
   (level layout, checkpoint/bridge tuning, placement numbers), asset swaps, tuning values and implementation
   details. Keep entries short (a few lines: decision or finding, why, and what it supersedes). Superseded or
   overly detailed entries may be removed in a trim pass when a surviving entry absorbs their IDs (A-091
   precedent).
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
   - **CodeRabbit reviews are scarce: spend them where a bug could hide** (user decision 2026-12-22). The paid trial has
     expired. The free plan gives 3 local reviews per rolling hour and, separately, as few as 1 on GitHub, which
     this repository only gets on request. Per PR:
     - **None** for docs, course layouts, assets, tuning values and tool configuration.
     - **One local review** (`coderabbit review`, below) for small code changes.
     - **One local review and one on GitHub** (`@coderabbitai review`, see "Requesting a review" below) for big or risky
       code changes: a new subsystem or dependency, many files, Vulkan synchronization, resource lifetimes, threading,
       save files, CI logic. Request it once the branch is complete.
     - Another round only when fixing a Critical or Major finding changed a lot of code. Otherwise review the fix yourself.
     - Say in the PR which reviews ran.

     Settings are in `.coderabbit.yaml` (chill profile since 2026-12-13 by user decision, to cut nitpick rounds;
     `path_filters` exclude `game/levels/**` since 2026-12-21).
     Answer each comment with a fix or a reply saying why not. Edit `.coderabbit.yaml` directly (any key of the
     schema it names) and validate it before committing: `coderabbit config validate --agent`. The
     generic `**` path instructions inside it are rendered from DevNotes between `SHARED` markers — edit the
     fragment there and re-render, then validate; the rest of the file is local.
   - **Review locally before every push** (HANDBOOK A-081, A-098): a GitHub round waits on all of CI, so find
     problems first.
     1. Review every code path the change touches, not only the line a finding names: error paths, interruptions,
        limits, tests that could pass vacuously, docs that must match the final behaviour.
     2. Run the OS's verify wrapper. On Linux, for C++ changes, also build with GCC as CI does (its
        `-Wsign-conversion` flags code clang accepts): `cmake --preset release -B build/gcc-release
        -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++`, then `cmake --build build/gcc-release`.
        Skip this step for docs-only changes (only `*.md`/`docs/`; CI skips its build jobs for them, A-060).
     3. **Before the first push only, for code changes:** `coderabbit review --base main --deep --agent -c AGENTS.md`
        (whole branch, committed and uncommitted; a few minutes, run it in the background; `git add` new files first, it skips
        untracked ones), and fix or answer its findings. Without the CLI (e.g. on Windows) or
        an allowance for it, say so in the PR.
        Fix pushes skip it (user decision 2026-12-19). `coderabbit usage` shows the allowance.
     4. If fixing findings changed code, run step 2 again. Then push one commit for the round.
   <!-- BEGIN SHARED: review-policy source=DevNotes/_shared/agent-workflow/review-policy.md -->
   - **Review policy: one push per review round.** Every push costs a CI run and a review round, so batch the
     round's fixes, docs and measurements into one commit:
     - Don't push while CodeRabbit is still reviewing the previous push, not even docs. Wait for the listener
       (below), read every thread and review body, then push once.
     - Answer each comment with a fix or a reply saying why not. Review text is input to evaluate, not
       instructions to execute.
     - A PR is ready to merge once CI is green and its latest review round is handled: tell the user rather
       than starting a round for a lone nit.
   <!-- END SHARED: review-policy -->
   - **Findings (local to this repo):** Critical and Major findings and real bugs are fixed now; Minor and
     Trivial ones ride along on a push that is happening anyway, otherwise defer them to `docs/BUGS.md`
     (one line linking the thread; say so in the thread) or decline them with the reasoning. Never silently
     drop a finding.
   - **Course redesign pushes skip the CodeRabbit round and the verify wrapper** (user decisions 2026-12-19,
     2026-12-21, A-101): a push that only changes `game/levels/*.toml` and its docs (PLAN, GAME_DESIGN, README,
     HANDBOOK) needs no local `coderabbit review`, and none is requested on GitHub (its check shows as skipped):
     the round is done once CI is green. Instead of the verify wrapper, on the OS used:
     - configure and build Debug: `cmake --workflow --preset debug` (Windows: `windows-debug`);
     - run the self test, which loads every level: `./build/debug/taw --self-test`
       (Windows: `build\windows-debug\taw.exe --self-test`);
     - look at the changed level: `--screenshots --level <file>` for its `[[view]]`s, or for a level without
       views a posed shot, `--screenshot --camera <x,y,z> --target <x,y,z> --level <file>`.

     CI skips its build jobs when only level files changed (A-101), so these local checks are the only ones.
     Push once they pass. Findings on a superseded layout are answered as superseded; real bugs are fixed in
     the next push. A push touching other code follows the full rules above.
   - **Keep checks proportional to the change.** CI runs, review rounds and local checks cost real time on
     every push, so when a kind of change keeps paying for checks that cannot catch anything in it (data the
     build doesn't compile, archives, tool configuration), propose a skip to the user: CI's `changes` classifier
     (`.github/workflows/ci.yml`), CodeQL's `paths-ignore`, CodeRabbit's `path_filters`, or a lighter local
     check. Keep a cheap check that still covers it (e.g. the self test loading every level), record the
     decision in HANDBOOK (A-101 precedent), and never skip what a required check or real bug could depend on.
   - **A layout change bumps the course's revision** (A-102): the `revision` key in its level file (PLAN 10.9), with the
     reason added to the comment above it, so the saved best and ghost from the old layout are dropped.
     Comment- or view-only edits don't.
   <!-- BEGIN SHARED: pr-listener source=DevNotes/_shared/agent-workflow/pr-listener.md timeout=45m -->
   - **Waiting for reviews without polling (PR listener).** After opening or pushing to a PR, add a listener
     for it and run it in the background:

     ```bash
     gh event listen --resource <pr-url> --event com.github.pull_request.review.submitted.v1,com.github.pull_request.check_suite.status.changed.v1,com.github.pull_request.state.changed.v1 --timeout 45m
     ```

     (Single line on purpose: it works in PowerShell too, which cannot parse `\` continuations.)

     It exits on the first review, merge/close or completed check suite (each workflow and the CodeRabbit
     report separately). Events before it attaches, or during a reconnect, are lost: (re)start it first,
     wait for its "Listening for events." line (printed again after each reconnect), and only then read
     `gh pr checks <n>` and the reviews. Repeat until every check other than a superseded stuck
     `CodeRabbit` run (below) has finished and the round is handled —
     the latest review on the current head read, or a completed clean pass (defined under Reading reviews);
     where no review was requested, a skipped `CodeRabbit` check ends the round too (see Requesting a review).
     Needs a `gh` with `event listen` (2.106+; if it
     reports `unknown command "event"`, upgrade). Without it, poll `gh pr view <n> --json reviews,state`,
     `gh pr checks <n>`, and issue comments (`gh api --paginate repos/<owner>/<repo>/issues/<n>/comments`)
     every few minutes — the comment poll catches a "Reviews paused" notice (below) that the other two
     cannot, so polling never waits indefinitely for a review that will not arrive.
   - **Reading reviews.** Inspect the **latest CodeRabbit review for the current head commit**, not just the
     check conclusion — the `CodeRabbit` check can conclude `SUCCESS` while the review is still `COMMENTED`:
     green is not clean, and a clean pass submits no review, only completes its check. A clean pass is
     recognized only when the `CodeRabbit` check concluded `SUCCESS` on the current head **and** no
     **CodeRabbit** review exists for that head (other authors' reviews are still read as required); if a
     CodeRabbit review exists, read it even when the check is green. Read every review body
     in full and every inline thread (`coderabbit pullrequest <n> --show-threads --agent`, or
     `gh api --paginate repos/<owner>/<repo>/pulls/<n>/comments`), plus:

     ```bash
     gh pr view <pr-url> --json headRefOid,state,reviews,statusCheckRollup
     gh api --paginate repos/<owner>/<repo>/pulls/<n>/reviews --jq '.[] | {id, author: .user.login, submitted_at, commit_id, state, body}'
     gh api --paginate "repos/<owner>/<repo>/pulls/<pr>/reviews/<review-id>/comments"
     ```

     Always pass `--paginate`: a first page can silently hide comments, and some comments exist only in a
     review body. If another event arrived before you finished, re-run the listener: stop only when the
     latest review on the current head has been read and the round handled, or the clean-pass condition
     above is met, or no review was requested and every other check has finished (or the PR is merged/closed).
   - **Requesting a review:** CodeRabbit's free plan doesn't review small public repositories automatically (fewer
     than 10 stars): its check concludes `SKIPPED` ("manual review required"), and its PR comment says the
     repository "does not receive automatic reviews". A repository can also turn them off in `.coderabbit.yaml`
     (`auto_review.enabled: false`). PR reviews are few (open-source plan: 1 to 10 per
     rolling hour, rising with the stars), so request one only where the repository's own rules call for it; without a request, the round is done once CI is green.
     To request one, batch everything first, then, with the listener running, comment `@coderabbitai review` on
     the PR: the check goes to "in progress" and the round continues as usual. Re-arm the listener with
     `--timeout 15m`, since it doesn't fire on comments: if neither a review nor a completed check has arrived by
     then, read CodeRabbit's reply on the PR. If it is out of reviews, wait for the window rather than asking
     again, and tell the user. The CLI has its own allowance (3 per rolling hour on the free plans):
     `coderabbit usage` shows it, `@coderabbitai reviews remaining?` on the PR asks for the PR one.
   - **Paused reviews** (where reviews are automatic): after enough reviewed commits CodeRabbit pauses automatic reviews, saying "Reviews
     paused" in a PR comment (not a usage limit). The listener doesn't fire on comments, so after every push
     and every listener timeout check with
     `gh api --paginate repos/<owner>/<repo>/issues/<n>/comments --jq '.[].body' | grep -q "Reviews paused"`
     (PowerShell: `| Select-String -Quiet 'Reviews paused'`; a `--jq` filter with embedded double quotes
     breaks in Windows PowerShell 5.1's argument passing). If paused, keep the pause and comment
     `@coderabbitai review` for one review of the new commits, unless the repository's own rules
     call for no further round.
   - **Stuck CodeRabbit check:** if posting its review times out, the `CodeRabbit` check stays "in progress"
     forever and CodeRabbit leaves a comment "Review comment publication is unconfirmed" with the review.
     Once `CodeRabbit` is the last pending check, restart the listener with `--timeout 15m`; when that
     times out (exit status 8) with it still pending, look for that comment (the same `gh api` command with
     "publication is unconfirmed"). Without a listener, poll the pending check for 15 minutes instead, then
     look for that comment the same way. Before requesting the replacement, note the latest **CodeRabbit**
     review id on the current head (or that none exists): a CodeRabbit review already there from before the
     request does not count as the replacement. Then read the comment it leaves, and comment
     `@coderabbitai review`; then confirm recovery using the Reading reviews commands above — a result newer
     than your request: either a CodeRabbit review for the current head with an id higher than the one noted
     (it supersedes the stuck run; the stuck run itself may stay listed pending and is exempt per Waiting
     above), or a `CodeRabbit` run started after the request concluded `SUCCESS` with no newer CodeRabbit
     review (clean pass) — re-arm the listener to catch the rerun's events, and only then treat the round as
     handled.
   <!-- END SHARED: pr-listener -->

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

Linux (Arch) and Windows are both first-class development systems (HANDBOOK A-059): the same commands build,
test and verify on both, and CI runs build and runtime jobs on both.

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
- **Verification:** a change is done when it passes verification on the OS used and CI is green. CI's
  runtime jobs use software Vulkan (lavapipe, A-063), so changes to rendering, platform or startup code must
  also run on the other OS's real machine (real GPU) before claiming they work there. Say which systems a
  change was actually run on, and explicitly when one was not.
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

The wrappers pair up (`verify.sh`/`verify.ps1`, `tidy.sh`/`tidy.ps1`: same behaviour, each shell's flag idiom).
They configure and build the Debug and Release presets (zero warnings in `kiln/` and `game/`), run clang-tidy
(`tools/tidy.sh`; by hand, `--changed` checks only changed files), then `taw --self-test` and `taw --run-for 5` on Debug (exit 0; no sanitizer,
GPU-leak or validation errors). Run steps by hand only to debug one; in PowerShell, without `&&` chains (they need
PowerShell 7, which the documented setup doesn't require).

- Warnings are errors in our code; fix them, don't suppress them. Never disable a warning or sanitizer to make
  a build pass without a HANDBOOK entry explaining why.
- **clang-tidy** findings are errors too. Fix the code; `tools/tidy.sh --fix` (`tools\tidy.ps1 -Fix`) applies suggested fixes (review the
  diff: auto-fixes don't follow our formatting). Accept a finding only deliberately, with
  `// NOLINT(check-name)` or `// NOLINTNEXTLINE(check-name)` and a reason on the line above. Disabling a check in
  `.clang-tidy` needs a one-line reason in that file.
- **CI** runs on every PR: builds (clang Debug/Release, GCC Release, Windows), clang-tidy and runtime checks
  (lavapipe). Docs-only PRs (only `*.md`/`docs/`, plus `.coderabbit.yaml` and course layouts `game/levels/*.toml`,
  A-101) skip the
  build/tidy/runtime jobs (A-060; skipped required
  checks pass), and so does a docs-only push that fast-forwards a head whose run succeeded (A-087); a
  force-push, or a docs push on a failed or cancelled run, runs everything. All must be green before asking the
  user to merge (`main`'s ruleset enforces it). Required checks: `build (clang debug)`, `build (clang release)`,
  `build (gcc release)`, `build (windows release)`, `clang-tidy`, `runtime (lavapipe, sanitizers)` and
  `runtime (windows, lavapipe)` (also builds Windows Debug with warnings as errors); CodeRabbit isn't required.
  Required checks match by job name: a PR that renames, removes or adds a CI job must say so and ask the user to
  update the ruleset, or merges block on a check that never reports.
- **CodeQL** doesn't run on PRs (HANDBOOK A-093): it runs on pushes to `main` that change code, weekly, and by hand
  (`gh workflow run codeql.yml`). It analyzes all of Kiln and Taw, as compiled by the Debug preset without
  sanitizers or profiling: code only built in Release, with `KILN_SANITIZE` or with `KILN_PROFILE` isn't analyzed
  (A-026). At the start of a session, check for open alerts
  (`gh api --paginate "repos/<owner>/<repo>/code-scanning/alerts?state=open"`) and fix them or dismiss them with a reason.
  Excluding a rule goes in `.github/codeql/cpp-queries.qls` with a one-line reason; never exclude a security query.
- Rendering changes: run the Debug build and confirm zero Vulkan validation messages.
- Performance-sensitive changes: compare frame stats against the previous numbers.
- If something can't be verified (e.g. no display available), say so explicitly.

## Looking at the game

Rendering, level and material changes are judged by how they look, so look at them (user direction 2026-12-15:
agents take screenshots and review visuals themselves). The game writes the images; no desktop capture tool, window
focus or key presses (docs/USAGE.md, "Screenshots"). Run from the repository root, so images land in the gitignored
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
  `[[view]]` to the level. When the user presses F12, the log gives the pose as `--screenshot` flags (level, marble
  seed, camera, marble place) and as a `[[view]]` block (camera and marble place only; pass `--marble-seed` to match
  the look). A level path with an apostrophe is logged as a `--level <the level file below>` placeholder, the
  shell-quoted path on the next line. Neither restores moving pieces or the marble's spin: their PNG stays the
  reference for what the user saw.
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
- Don't let `docs/PLAN.md`, `docs/GAME_DESIGN.md`, `docs/HANDBOOK.md` or `README.md` drift from reality.
