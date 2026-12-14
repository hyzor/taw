# Taw — Performance Log

Raw GPU/CPU performance numbers over time, in tables, so progress and regressions are easy to trace.
This is the data companion to the prose in [HANDBOOK.md](HANDBOOK.md) and [PLAN.md](PLAN.md) (which keep the
interpretation); this file keeps the numbers themselves.

## Rules

- **Append-only.** Add rows at the bottom of the relevant table. Never edit or delete an old row; a corrected
  number gets a new row that says what it supersedes.
- **One row per measurement.** Include enough context to reproduce it: date, commit or PR, machine/GPU/driver,
  build preset, resolution, and the exact view/scene (what was on screen, camera, coverage).
- **Standard measurement** (unless a row says otherwise): Debug build, uncapped (`--max-fps 0`), per-pass GPU
  times from the per-second `Frame stats:` line (average column), over at least a few stable seconds
  (skip warm-up/ramp-up samples). GPU clocks are **not pinned** unless a row says so — treat differences
  under ~10% as noise.
- Passes are the renderer's GPU timestamps: `shadow`, `scene`, `transparent`, `tonemap` (PLAN 10.2g adds
  `probe`). Release-build numbers belong in a row too, labelled as such; the Debug/Release delta is itself
  worth tracking.
- Summaries and targets live in PLAN/HANDBOOK; this file only records what was measured, with a pointer to
  the entry that interpreted it.

## Per-pass GPU times

All rows: Radeon 780M (RADV, Mesa 26.3), Debug, uncapped, clocks not pinned, unless noted.
Historical rows are transcribed from the step Results in PLAN.md (each cites its step).

| Date | Commit / step | Config | shadow | scene | transparent | tonemap | Notes |
|---|---|---|---|---|---|---|---|
| 2026-12-10 | Step 4.4 | 1280×720, clear only | — | 0.12 | — | 0.21 | HDR clear colour; first GPU timings |
| 2026-12-10 | Step 4.5 | 1280×720, sky only | — | 0.14 | — | — | Was 0.11 with only the clear |
| 2026-12-10 | Step 4.7 | 1280×720, sky + lit cube | — | 0.151 | — | 0.096 | Debug shaders, uncapped |
| 2026-12-10 | Step 5.1 | 1280×720, BRDF test scene (~62k tris) | — | 0.260 | — | 0.092 | Was 0.151 (sky + cube) |
| 2026-12-10 | Step 5.2 | 1280×720, cube-sampling skybox | — | 0.297 | — | 0.091 | Was 0.260 (analytic gradient) |
| 2026-12-10 | Step 5.3 | 1280×720, + IBL | — | 0.339 | — | — | Was 0.298; IBL generation 5.5 ms GPU once at startup |
| 2026-12-10 | Step 5.4 | 1280×720, + shadow map | 0.12 | 0.385 | — | — | Was 0.339 without the shadow pass |
| 2026-12-11 | Step 6.2 | 1280×720, wood test scene | — | ~1.0 | — | — | Was ~0.45; grain pattern is most of the increase (G-006) |
| 2026-12-11 | Step 6.3 | 1280×720 (720p), glass marble | — | — | 0.225 | — | Copy 0.135 + glass draw ~0.09 |
| 2026-12-13 | Step 10.2f closeout (F-043) | 1280×720, level 1 start view, no metal | 0.064 | 0.524 | 0.296 | 0.057 | Baseline: one capture + glass; windowed and offscreen runs agree (means) |
| 2026-12-13 | Step 10.2f closeout (F-043) | 1280×720, playground fly cam at big peg (+ pegs behind) | 0.111 | ~1.59 | 0.793–0.800 | 0.090 | Pass difference to baseline ≈ 0.50 ms (incl. peg shading/glass coverage, F-043); whole-frame GPU avg 2.59 ms |
| 2026-12-13 | Step 10.2f closeout (F-043) | 1920×1142, level 1 start view, no metal | 0.065 | ~1.20 | 0.620–0.630 | 0.134 | Window maximised, not fullscreen; baseline pair for the row below |
| 2026-12-13 | Step 10.2f closeout (F-043) | 1920×1142, playground, regular cam, marble at back peg, all pegs in view | ~0.115 | ~2.23 | 1.461–1.517 | ~0.151 | Pass difference to baseline ≈ 0.85 ms (incl. peg shading/glass coverage, F-043); whole-frame GPU avg ~3.97 ms |
| 2026-12-14 | Step 10.2h (F-044) | 1280×720, level 1 start view, Debug, before (cube-sampling sky) | 0.062 | 0.520 | 0.296 | 0.057 | Baseline for the cloud sky, same session |
| 2026-12-14 | Step 10.2h (F-044) | 1280×720, level 1 start view, Debug, cloud sea 4 octaves | 0.063 | 0.842 | 0.306 | 0.061 | +0.32 ms scene; not shipped |
| 2026-12-14 | Step 10.2h (F-044) | 1280×720, level 1 start view, Debug, cloud sea 3 octaves | — | 0.737 | — | — | +0.215 ms scene; shipped; 1920×1142 ≈ +0.51 ms by pixel scaling, not measured |

## Startup / one-time costs

| Date | Commit / step | Cost | Notes |
|---|---|---|---|
| 2026-12-10 | Step 5.2 | Environment cube generation 0.39 ms GPU (Debug), 0.17 ms GPU (Release) | 256², 9 mips; CPU 1.1 ms incl. pipeline creation (Release, cache hit) |
| 2026-12-10 | Step 5.3 | IBL generation 5.5 ms GPU (Release and Debug alike) | 13 ms CPU for environment + IBL, incl. pipeline creation (Release) |

## How to add a measurement

1. Build Debug (`cmake --preset debug`; Windows: `cmake --preset windows-debug`), run uncapped
   (`--max-fps 0`) at a stated window size.
2. Hold the view steady for a few seconds; copy the stable `Frame stats:` lines (skip the first seconds —
   GPU clocks ramp).
3. For a delta (a new pass, a capture), run the closest no-op baseline at the same size and view it against.
4. Append the row(s) here, then interpret in HANDBOOK (F- entry) and PLAN as usual.
