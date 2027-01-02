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
  `probe`; PLAN 10.3b adds `overlay`; PLAN 12.2 adds `occlusion`, in its own table). Release-build numbers belong in a row too, labelled as such; the Debug/Release delta is itself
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
| 2026-12-14 | Step 10.2h (F-044) | 1280×720, level 1 start view, Debug, cloud sea 4 octaves | 0.063 | 0.843 | 0.306 | 0.061 | +0.323 ms scene; not shipped |
| 2026-12-14 | Step 10.2h (F-044) | 1280×720, level 1 start view, Debug, cloud sea 3 octaves | — | 0.737 | — | — | +0.217 ms scene; shipped |

## Debug UI overlay (PLAN 10.3b)

Radeon 780M (RADV, Mesa 26.3), Debug, 1280×720, level 1 start view, FIFO (60 fps), clocks not pinned.
The `overlay` pass is the ImGui frame draw over the tonemapped swapchain image (its timestamp also covers the
empty no-overlay path, measured 0.000 ms closed).

| Date | Step | Config | overlay (ms) | Notes |
|---|---|---|---|---|
| 2026-12-18 | 10.3b | debug panel open (`--debug-menu`), all sections collapsed except defaults | 0.022 | ImGui frame + font-atlas draw, 6 samples after settle |
| 2026-12-18 | 10.3c | HUD shown (course name, time, falls) | 0.004 | one batched draw of ~40 quads; closed/hidden measured 0.000 ms |

Note (2026-12-19): the 10.3b row was measured in PR #102, the 10.3c row in PR #103.

## Game UI overlay (PLAN 11.1)

Radeon 780M (RADV, Mesa 26.3), **Release**, 1920×1080, `--benchmark --view halfpipe --level game/levels/level5.toml
--ui <piece>`, clocks not pinned. The `overlay` pass; 0.000 ms with no UI drawn. The old UI (main 0bcc4dd) was drawn with
the same sample data by a temporary patch.

| Date | Step | Config | hud (ms) | finish (ms) | menu (ms) | Notes |
|---|---|---|---|---|---|---|
| 2026-12-22 | before 11.1 (0bcc4dd) | flat panels | 0.002 | 0.011 | 0.007 | |
| 2026-12-22 | 11.1, first | slate and wood in the shader | 0.039 | 0.240 | 0.414 | materials worked out for the whole quad; not shipped |
| 2026-12-22 | 11.1 | the same, only where they show | 0.023 | 0.109 | 0.248 | shipped; the menu also dims the whole screen |

Another machine, not comparable with the rows above: the Ryzen 7 9800X3D's integrated GPU (RADV), the rest the same.

| Date | Step | Config | hud (ms) | finish (ms) | menu (ms) | menu-courses (ms) | Notes |
|---|---|---|---|---|---|---|---|
| 2026-12-31 | 18.7 | thin frames | 0.155 | 0.790 | 1.342 | 5.760 | GCC build; the others Clang |
| 2026-12-31 | 18.8, tried | black marble veins | 0.808 | 4.328 | 5.528 | 31.256 | not shipped |
| 2026-12-31 | 18.8 | slate, thick carved walnut frames | 0.241 | 1.133 | 1.756 | 6.829 | |

## Particles (PLAN 22.1)

Radeon 780M (RADV, Mesa 26.3.3), **Release**, the commit that added the particles, 1280×720, an empty scene with 4 TAA samples, clocks not pinned,
1200 frames each, measured by a temporary patch to `kiln-tests particles`: its `draw_frame()` in a loop, with that many sprites in view. The `particles` pass includes the copy of the resolved image, which is most of a small burst's cost; without particles it
is 0.000 ms.

| Date | Step | Particles | GPU (ms) | CPU, update and sprites (µs) |
|---|---|---|---|---|
| 2027-01-01 | 22.1 | 1 | 0.068 | 2 |
| 2027-01-01 | 22.1 | 200 sparks of 3 cm | 0.073 | 9 |
| 2027-01-01 | 22.1 | 4096 sparks of 3 cm | 0.120 | 142 |
| 2027-01-01 | 22.1 | 4096 puffs of 30 cm, 6 m away | 0.559 | 147 |

## Benchmark runs

`taw --benchmark` (PLAN 10.2i): `levels/benchmark.toml`'s views, each averaged over 3 s after a 1 s settle. All rows:
Radeon 780M (RADV, Mesa 26.3), Debug, 1280×720, uncapped, clocks not pinned (the user's work laptop in use),
marble seed 1, unless noted. Rows are comparable only while the benchmark level and its views are unchanged.

| Date | Commit / step | Config | View | fps | frame ms | gpu ms | shadow | probe | scene | transparent | tonemap |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 2026-12-14 | 10.2i slice 1 | probe 256² every 1 | overview | 329.5 | 3.03 | 2.741 | 0.101 | 0.868 | 1.186 | 0.527 | 0.060 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 1 | pegs-low | 256.2 | 3.90 | 3.554 | 0.099 | 0.973 | 1.603 | 0.806 | 0.071 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 1 | marble-pegs | 184.7 | 5.42 | 4.597 | 0.114 | 1.058 | 2.117 | 1.228 | 0.080 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 1 | movers | 267.8 | 3.73 | 2.953 | 0.108 | 0.982 | 1.104 | 0.691 | 0.068 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 1 | spinner-ramp | 216.3 | 4.62 | 3.795 | 0.110 | 0.839 | 2.074 | 0.707 | 0.065 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 1 | horizon | 216.4 | 4.62 | 3.790 | 0.112 | 0.974 | 1.753 | 0.883 | 0.069 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 2 | overview | 343.4 | 2.91 | 2.310 | 0.099 | 0.442 | 1.187 | 0.522 | 0.059 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 2 | pegs-low | 252.6 | 3.96 | 3.123 | 0.106 | 0.555 | 1.603 | 0.789 | 0.070 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 2 | marble-pegs | 192.5 | 5.20 | 4.101 | 0.117 | 0.598 | 2.099 | 1.207 | 0.080 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 2 | movers | 305.9 | 3.27 | 2.450 | 0.105 | 0.530 | 1.077 | 0.673 | 0.065 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 2 | spinner-ramp | 238.5 | 4.19 | 3.395 | 0.110 | 0.435 | 2.090 | 0.696 | 0.065 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 2 | horizon | 233.5 | 4.28 | 3.348 | 0.113 | 0.544 | 1.744 | 0.878 | 0.069 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 3 | overview | 366.5 | 2.73 | 2.209 | 0.103 | 0.324 | 1.194 | 0.527 | 0.061 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 3 | pegs-low | 262.0 | 3.82 | 3.020 | 0.109 | 0.422 | 1.619 | 0.798 | 0.073 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 3 | marble-pegs | 200.5 | 4.99 | 4.014 | 0.118 | 0.462 | 2.125 | 1.228 | 0.081 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 3 | movers | 329.8 | 3.03 | 2.331 | 0.108 | 0.377 | 1.096 | 0.684 | 0.065 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 3 | spinner-ramp | 237.1 | 4.22 | 3.300 | 0.114 | 0.353 | 2.074 | 0.694 | 0.066 |
| 2026-12-14 | 10.2i slice 1 | probe 256² every 3 | horizon | 244.4 | 4.09 | 3.229 | 0.114 | 0.394 | 1.763 | 0.888 | 0.070 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 1 | overview | 324.3 | 3.08 | 2.353 | 0.103 | 0.425 | 1.240 | 0.525 | 0.060 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 1 | pegs-low | 260.0 | 3.85 | 3.177 | 0.107 | 0.481 | 1.705 | 0.811 | 0.072 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 1 | marble-pegs | 197.3 | 5.07 | 4.156 | 0.119 | 0.536 | 2.204 | 1.216 | 0.082 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 1 | movers | 299.7 | 3.34 | 2.503 | 0.109 | 0.445 | 1.182 | 0.701 | 0.066 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 1 | spinner-ramp | 231.0 | 4.33 | 3.484 | 0.110 | 0.438 | 2.169 | 0.701 | 0.066 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 1 | horizon | 233.0 | 4.29 | 3.385 | 0.115 | 0.470 | 1.841 | 0.888 | 0.072 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 2 | overview | 327.9 | 3.05 | 2.201 | 0.109 | 0.260 | 1.248 | 0.524 | 0.060 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 2 | pegs-low | 259.0 | 3.86 | 2.961 | 0.112 | 0.283 | 1.695 | 0.799 | 0.072 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 2 | marble-pegs | 199.6 | 5.01 | 3.962 | 0.121 | 0.320 | 2.240 | 1.204 | 0.077 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 2 | movers | 315.6 | 3.17 | 2.334 | 0.114 | 0.257 | 1.194 | 0.702 | 0.065 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 2 | spinner-ramp | 232.5 | 4.30 | 3.330 | 0.119 | 0.262 | 2.189 | 0.695 | 0.065 |
| 2026-12-14 | 10.2i slice 1 | probe 128² every 2 | horizon | 237.7 | 4.21 | 3.237 | 0.119 | 0.274 | 1.871 | 0.901 | 0.072 |
| 2026-12-15 | 10.2j before | probe 256² every 1 | pegs-low | 185.3 | 5.40 | 4.569 | 0.163 | 1.323 | 1.618 | 1.321 | 0.144 |
| 2026-12-15 | 10.2j after | probe 256² every 1 | pegs-low | 270.8 | 3.69 | 3.535 | 0.097 | 0.968 | 1.611 | 0.792 | 0.067 |
| 2026-12-15 | 10.2j final | probe 256² every 1 | pegs-low | 252.0 | 3.97 | 3.684 | 0.099 | 1.002 | 1.679 | 0.826 | 0.078 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA off (--samples 1) | overview | 329.9 | 3.03 | 2.851 | 0.100 | 0.893 | 1.248 | 0.542 | 0.068 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA off (--samples 1) | pegs-low | 244.8 | 4.08 | 3.676 | 0.102 | 1.019 | 1.670 | 0.809 | 0.075 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA off (--samples 1) | marble-pegs | 177.5 | 5.63 | 4.766 | 0.113 | 1.100 | 2.232 | 1.238 | 0.084 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA off (--samples 1) | movers | 265.2 | 3.77 | 3.060 | 0.107 | 1.011 | 1.168 | 0.705 | 0.069 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA off (--samples 1) | spinner-ramp | 215.4 | 4.64 | 3.953 | 0.112 | 0.864 | 2.197 | 0.709 | 0.071 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA off (--samples 1) | horizon | 209.7 | 4.77 | 3.918 | 0.114 | 0.999 | 1.836 | 0.896 | 0.073 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA 4 samples (default) | overview | 280.1 | 3.57 | 3.087 | 0.104 | 0.926 | 1.280 | 0.543 | 0.234 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA 4 samples (default) | pegs-low | 207.7 | 4.81 | 4.004 | 0.112 | 1.093 | 1.728 | 0.810 | 0.261 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA 4 samples (default) | marble-pegs | 174.3 | 5.74 | 5.039 | 0.111 | 1.100 | 2.290 | 1.249 | 0.288 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA 4 samples (default) | movers | 245.8 | 4.07 | 3.247 | 0.112 | 1.029 | 1.161 | 0.708 | 0.237 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA 4 samples (default) | spinner-ramp | 204.8 | 4.88 | 4.145 | 0.114 | 0.866 | 2.214 | 0.711 | 0.241 |
| 2026-12-15 | 10.2k slice 1 | probe 256² every 1, TAA 4 samples (default) | horizon | 208.8 | 4.79 | 4.145 | 0.114 | 1.000 | 1.871 | 0.901 | 0.258 |
| 2026-12-16 | 10.2k slice 3 baseline (motion pass call disabled: slice-1 resolve) | probe 256² every 1, TAA 4 samples (default) | overview | 306.6 | 3.26 | 3.007 | 0.100 | 0.888 | 1.247 | 0.534 | 0.237 |
| 2026-12-16 | 10.2k slice 3 baseline (motion pass call disabled: slice-1 resolve) | probe 256² every 1, TAA 4 samples (default) | pegs-low | 239.0 | 4.18 | 3.805 | 0.100 | 0.984 | 1.659 | 0.798 | 0.264 |
| 2026-12-16 | 10.2k slice 3 baseline (motion pass call disabled: slice-1 resolve) | probe 256² every 1, TAA 4 samples (default) | marble-pegs | 183.0 | 5.47 | 4.938 | 0.105 | 1.040 | 2.272 | 1.234 | 0.288 |
| 2026-12-16 | 10.2k slice 3 baseline (motion pass call disabled: slice-1 resolve) | probe 256² every 1, TAA 4 samples (default) | movers | 258.8 | 3.86 | 3.210 | 0.108 | 1.002 | 1.159 | 0.701 | 0.241 |
| 2026-12-16 | 10.2k slice 3 baseline (motion pass call disabled: slice-1 resolve) | probe 256² every 1, TAA 4 samples (default) | spinner-ramp | 207.3 | 4.82 | 4.166 | 0.111 | 0.856 | 2.257 | 0.697 | 0.245 |
| 2026-12-16 | 10.2k slice 3 baseline (motion pass call disabled: slice-1 resolve) | probe 256² every 1, TAA 4 samples (default) | horizon | 190.6 | 5.25 | 4.222 | 0.127 | 1.046 | 1.848 | 0.931 | 0.271 |
| 2026-12-16 | 10.2k slice 3, first (motion image cleared to (0, 0, -1, 0)) | probe 256² every 1, TAA 4 samples (default) | overview | 296.8 | 3.37 | 3.166 | 0.101 | 0.892 | 1.249 | 0.536 | 0.389 |
| 2026-12-16 | 10.2k slice 3, first (motion image cleared to (0, 0, -1, 0)) | probe 256² every 1, TAA 4 samples (default) | pegs-low | 226.7 | 4.41 | 4.012 | 0.102 | 1.003 | 1.685 | 0.804 | 0.417 |
| 2026-12-16 | 10.2k slice 3, first (motion image cleared to (0, 0, -1, 0)) | probe 256² every 1, TAA 4 samples (default) | marble-pegs | 172.5 | 5.80 | 5.085 | 0.111 | 1.066 | 2.234 | 1.227 | 0.447 |
| 2026-12-16 | 10.2k slice 3, first (motion image cleared to (0, 0, -1, 0)) | probe 256² every 1, TAA 4 samples (default) | movers | 249.5 | 4.01 | 3.364 | 0.109 | 1.003 | 1.156 | 0.698 | 0.397 |
| 2026-12-16 | 10.2k slice 3, first (motion image cleared to (0, 0, -1, 0)) | probe 256² every 1, TAA 4 samples (default) | spinner-ramp | 200.3 | 4.99 | 4.261 | 0.111 | 0.850 | 2.198 | 0.700 | 0.401 |
| 2026-12-16 | 10.2k slice 3, first (motion image cleared to (0, 0, -1, 0)) | probe 256² every 1, TAA 4 samples (default) | horizon | 200.6 | 4.99 | 4.266 | 0.115 | 0.989 | 1.848 | 0.891 | 0.423 |
| 2026-12-16 | 10.2k slice 3 (motion image cleared to 0) | probe 256² every 1, TAA 4 samples (default) | overview | 301.8 | 3.31 | 3.083 | 0.100 | 0.902 | 1.263 | 0.536 | 0.283 |
| 2026-12-16 | 10.2k slice 3 (motion image cleared to 0) | probe 256² every 1, TAA 4 samples (default) | pegs-low | 228.6 | 4.37 | 3.928 | 0.104 | 1.019 | 1.691 | 0.803 | 0.311 |
| 2026-12-16 | 10.2k slice 3 (motion image cleared to 0) | probe 256² every 1, TAA 4 samples (default) | marble-pegs | 175.4 | 5.70 | 4.969 | 0.110 | 1.065 | 2.234 | 1.221 | 0.340 |
| 2026-12-16 | 10.2k slice 3 (motion image cleared to 0) | probe 256² every 1, TAA 4 samples (default) | movers | 249.4 | 4.01 | 3.292 | 0.110 | 1.020 | 1.170 | 0.700 | 0.293 |
| 2026-12-16 | 10.2k slice 3 (motion image cleared to 0) | probe 256² every 1, TAA 4 samples (default) | spinner-ramp | 208.0 | 4.81 | 4.162 | 0.111 | 0.848 | 2.209 | 0.696 | 0.298 |
| 2026-12-16 | 10.2k slice 3 (motion image cleared to 0) | probe 256² every 1, TAA 4 samples (default) | horizon | 203.9 | 4.91 | 4.175 | 0.115 | 1.000 | 1.851 | 0.892 | 0.318 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 1, TAA 4 samples | overview | 261.9 | 3.82 | 3.812 | 0.174 | 1.352 | 1.213 | 0.784 | 0.289 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 1, TAA 4 samples | pegs-low | 192.3 | 5.20 | 5.193 | 0.162 | 1.438 | 1.633 | 1.646 | 0.315 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 1, TAA 4 samples | marble-pegs | 145.7 | 6.86 | 6.857 | 0.164 | 1.459 | 2.173 | 2.712 | 0.348 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 1, TAA 4 samples | movers | 207.5 | 4.82 | 4.811 | 0.172 | 1.436 | 1.116 | 1.790 | 0.298 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 1, TAA 4 samples | spinner-ramp | 170.4 | 5.87 | 5.858 | 0.161 | 1.282 | 2.147 | 1.961 | 0.307 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 1, TAA 4 samples | horizon | 146.3 | 6.83 | 6.827 | 0.180 | 1.405 | 1.811 | 3.103 | 0.329 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 3, TAA 4 samples (new default, F-052) | overview | 341.2 | 2.93 | 2.920 | 0.173 | 0.450 | 1.229 | 0.781 | 0.287 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 3, TAA 4 samples (new default, F-052) | pegs-low | 234.9 | 4.26 | 4.250 | 0.163 | 0.479 | 1.646 | 1.647 | 0.314 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 3, TAA 4 samples (new default, F-052) | marble-pegs | 166.6 | 6.00 | 5.996 | 0.166 | 0.496 | 2.233 | 2.752 | 0.348 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 3, TAA 4 samples (new default, F-052) | movers | 256.6 | 3.90 | 3.889 | 0.172 | 0.481 | 1.137 | 1.800 | 0.299 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 3, TAA 4 samples (new default, F-052) | spinner-ramp | 198.0 | 5.05 | 5.045 | 0.161 | 0.429 | 2.174 | 1.972 | 0.307 |
| 2026-12-16 | 10.2g close (main 1246036), **Release** | probe 256² every 3, TAA 4 samples (new default, F-052) | horizon | 168.8 | 5.92 | 5.915 | 0.181 | 0.468 | 1.828 | 3.110 | 0.327 |
| 2026-12-22 | main (ccf5087) | 1280×720, Release, clocks not pinned | overview | 318.8 | 3.14 | 3.053 | 0.185 | 0.474 | 1.293 | 0.809 | 0.292 |
| 2026-12-22 | main (ccf5087) | 1280×720, Release, clocks not pinned | pegs-low | 217.2 | 4.60 | 4.484 | 0.173 | 0.508 | 1.751 | 1.735 | 0.316 |
| 2026-12-22 | main (ccf5087) | 1280×720, Release, clocks not pinned | marble-pegs | 157.5 | 6.35 | 6.188 | 0.174 | 0.513 | 2.304 | 2.852 | 0.346 |
| 2026-12-22 | main (ccf5087) | 1280×720, Release, clocks not pinned | movers | 246.5 | 4.06 | 3.953 | 0.177 | 0.490 | 1.156 | 1.834 | 0.297 |
| 2026-12-22 | main (ccf5087) | 1280×720, Release, clocks not pinned | spinner-ramp | 189.5 | 5.28 | 5.138 | 0.167 | 0.439 | 2.216 | 2.015 | 0.302 |
| 2026-12-22 | main (ccf5087) | 1280×720, Release, clocks not pinned | horizon | 161.7 | 6.18 | 6.022 | 0.184 | 0.479 | 1.855 | 3.186 | 0.318 |
| 2026-12-22 | 11.4 flag ripple | 1280×720, Release, clocks not pinned | overview | 314.2 | 3.18 | 3.100 | 0.187 | 0.488 | 1.314 | 0.818 | 0.293 |
| 2026-12-22 | 11.4 flag ripple | 1280×720, Release, clocks not pinned | pegs-low | 215.7 | 4.64 | 4.519 | 0.176 | 0.512 | 1.767 | 1.747 | 0.317 |
| 2026-12-22 | 11.4 flag ripple | 1280×720, Release, clocks not pinned | marble-pegs | 157.1 | 6.37 | 6.191 | 0.175 | 0.512 | 2.307 | 2.851 | 0.345 |
| 2026-12-22 | 11.4 flag ripple | 1280×720, Release, clocks not pinned | movers | 242.2 | 4.13 | 4.004 | 0.178 | 0.503 | 1.169 | 1.855 | 0.299 |
| 2026-12-22 | 11.4 flag ripple | 1280×720, Release, clocks not pinned | spinner-ramp | 188.0 | 5.32 | 5.175 | 0.165 | 0.450 | 2.229 | 2.028 | 0.303 |
| 2026-12-22 | 11.4 flag ripple | 1280×720, Release, clocks not pinned | horizon | 159.8 | 6.26 | 6.078 | 0.187 | 0.485 | 1.871 | 3.214 | 0.320 |
| 2026-12-22 | before 11.5 (1c73628) | 1280×720, Release, clocks not pinned | overview | 331.7 | 3.01 | 2.936 | 0.177 | 0.459 | 1.233 | 0.781 | 0.287 |
| 2026-12-22 | before 11.5 (1c73628) | 1280×720, Release, clocks not pinned | pegs-low | 221.8 | 4.51 | 4.381 | 0.170 | 0.497 | 1.708 | 1.694 | 0.312 |
| 2026-12-22 | before 11.5 (1c73628) | 1280×720, Release, clocks not pinned | marble-pegs | 158.1 | 6.33 | 6.141 | 0.173 | 0.508 | 2.288 | 2.829 | 0.343 |
| 2026-12-22 | before 11.5 (1c73628) | 1280×720, Release, clocks not pinned | movers | 246.3 | 4.06 | 3.947 | 0.176 | 0.494 | 1.150 | 1.830 | 0.297 |
| 2026-12-22 | before 11.5 (1c73628) | 1280×720, Release, clocks not pinned | spinner-ramp | 189.7 | 5.27 | 5.126 | 0.163 | 0.445 | 2.205 | 2.010 | 0.303 |
| 2026-12-22 | before 11.5 (1c73628) | 1280×720, Release, clocks not pinned | horizon | 161.4 | 6.20 | 6.015 | 0.186 | 0.481 | 1.847 | 3.181 | 0.320 |
| 2026-12-22 | 11.5 vibrant sky and wood | 1280×720, Release, clocks not pinned | overview | 202.5 | 4.94 | 4.800 | 0.178 | 0.623 | 2.908 | 0.796 | 0.295 |
| 2026-12-22 | 11.5 vibrant sky and wood | 1280×720, Release, clocks not pinned | pegs-low | 171.6 | 5.83 | 5.647 | 0.169 | 0.663 | 2.783 | 1.712 | 0.321 |
| 2026-12-22 | 11.5 vibrant sky and wood | 1280×720, Release, clocks not pinned | marble-pegs | 124.3 | 8.04 | 7.802 | 0.170 | 0.670 | 3.791 | 2.819 | 0.353 |
| 2026-12-22 | 11.5 vibrant sky and wood | 1280×720, Release, clocks not pinned | movers | 172.1 | 5.81 | 5.633 | 0.175 | 0.662 | 2.641 | 1.846 | 0.309 |
| 2026-12-22 | 11.5 vibrant sky and wood | 1280×720, Release, clocks not pinned | spinner-ramp | 142.1 | 7.04 | 6.834 | 0.163 | 0.594 | 3.732 | 2.029 | 0.315 |
| 2026-12-22 | 11.5 vibrant sky and wood | 1280×720, Release, clocks not pinned | horizon | 133.2 | 7.51 | 7.293 | 0.185 | 0.650 | 2.907 | 3.221 | 0.331 |
| 2026-12-22 | 11.6 marble, glass and steel | 1280×720, Release, clocks not pinned | overview | 232.4 | 4.30 | 4.192 | 0.093 | 0.436 | 2.854 | 0.521 | 0.289 |
| 2026-12-22 | 11.6 marble, glass and steel | 1280×720, Release, clocks not pinned | pegs-low | 226.1 | 4.42 | 4.300 | 0.092 | 0.467 | 2.703 | 0.723 | 0.316 |
| 2026-12-22 | 11.6 marble, glass and steel | 1280×720, Release, clocks not pinned | marble-pegs | 169.3 | 5.91 | 5.737 | 0.093 | 0.473 | 3.720 | 1.103 | 0.349 |
| 2026-12-22 | 11.6 marble, glass and steel | 1280×720, Release, clocks not pinned | movers | 235.5 | 4.25 | 4.137 | 0.095 | 0.473 | 2.630 | 0.634 | 0.305 |
| 2026-12-22 | 11.6 marble, glass and steel | 1280×720, Release, clocks not pinned | spinner-ramp | 189.6 | 5.27 | 5.126 | 0.091 | 0.400 | 3.706 | 0.621 | 0.307 |
| 2026-12-22 | 11.6 marble, glass and steel | 1280×720, Release, clocks not pinned | horizon | 217.5 | 4.60 | 4.475 | 0.093 | 0.450 | 2.857 | 0.754 | 0.322 |
| 2026-12-22 | 12.1 dark joints, filtered grain | 1280×720, Release, clocks not pinned | overview | 207.0 | 4.83 | 4.712 | 0.095 | 0.487 | 3.304 | 0.529 | 0.297 |
| 2026-12-22 | 12.1 dark joints, filtered grain | 1280×720, Release, clocks not pinned | pegs-low | 208.5 | 4.80 | 4.663 | 0.094 | 0.525 | 3.012 | 0.715 | 0.317 |
| 2026-12-22 | 12.1 dark joints, filtered grain | 1280×720, Release, clocks not pinned | marble-pegs | 158.1 | 6.33 | 6.163 | 0.094 | 0.530 | 4.087 | 1.100 | 0.351 |
| 2026-12-22 | 12.1 dark joints, filtered grain | 1280×720, Release, clocks not pinned | movers | 222.2 | 4.50 | 4.370 | 0.097 | 0.530 | 2.803 | 0.637 | 0.305 |
| 2026-12-22 | 12.1 dark joints, filtered grain | 1280×720, Release, clocks not pinned | spinner-ramp | 168.3 | 5.94 | 5.767 | 0.093 | 0.433 | 4.297 | 0.631 | 0.313 |
| 2026-12-22 | 12.1 dark joints, filtered grain | 1280×720, Release, clocks not pinned | horizon | 198.8 | 5.03 | 4.889 | 0.095 | 0.500 | 3.204 | 0.764 | 0.326 |

From PLAN 12.2 on, with the `occlusion` pass (all three of its passes together). The 12.2 rows were measured on PR #133's
first commit (a9cb5ed), before two small shader fixes. Both sets of 12.4 rows predate PR #137's rebase onto #134-#136, so
they still have the polished pegs: "before" is main at #133 (b54237f) plus documentation and #133's review follow-ups,
"near shadow layer" the same with 12.4's shadow changes:

| Date | Commit / step | Config | View | fps | frame ms | gpu ms | shadow | probe | occlusion | scene | transparent | tonemap |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 2026-12-22 | 12.2 ambient occlusion | 1280×720, Release, clocks not pinned | overview | 191.0 | 5.24 | 5.082 | 0.094 | 0.496 | 0.245 | 3.434 | 0.516 | 0.297 |
| 2026-12-22 | 12.2 ambient occlusion | 1280×720, Release, clocks not pinned | pegs-low | 187.6 | 5.33 | 5.148 | 0.094 | 0.546 | 0.309 | 3.169 | 0.711 | 0.319 |
| 2026-12-22 | 12.2 ambient occlusion | 1280×720, Release, clocks not pinned | marble-pegs | 142.7 | 7.01 | 6.771 | 0.094 | 0.550 | 0.387 | 4.293 | 1.097 | 0.350 |
| 2026-12-22 | 12.2 ambient occlusion | 1280×720, Release, clocks not pinned | movers | 207.7 | 4.81 | 4.673 | 0.096 | 0.539 | 0.209 | 2.891 | 0.632 | 0.305 |
| 2026-12-22 | 12.2 ambient occlusion | 1280×720, Release, clocks not pinned | spinner-ramp | 154.2 | 6.49 | 6.273 | 0.094 | 0.444 | 0.286 | 4.500 | 0.635 | 0.315 |
| 2026-12-22 | 12.2 ambient occlusion | 1280×720, Release, clocks not pinned | horizon | 179.8 | 5.56 | 5.394 | 0.096 | 0.518 | 0.275 | 3.398 | 0.776 | 0.330 |
| 2026-12-22 | 12.2 with --no-occlusion | 1280×720, Release, clocks not pinned | overview | 192.8 | 5.19 | 5.027 | 0.096 | 0.517 | 0.000 | 3.599 | 0.517 | 0.298 |
| 2026-12-22 | 12.2 with --no-occlusion | 1280×720, Release, clocks not pinned | pegs-low | 192.6 | 5.19 | 5.033 | 0.096 | 0.571 | 0.000 | 3.330 | 0.717 | 0.319 |
| 2026-12-22 | 12.2 with --no-occlusion | 1280×720, Release, clocks not pinned | marble-pegs | 147.3 | 6.79 | 6.589 | 0.096 | 0.572 | 0.000 | 4.458 | 1.111 | 0.352 |
| 2026-12-22 | 12.2 with --no-occlusion | 1280×720, Release, clocks not pinned | movers | 210.6 | 4.75 | 4.606 | 0.098 | 0.558 | 0.000 | 3.004 | 0.638 | 0.307 |
| 2026-12-22 | 12.2 with --no-occlusion | 1280×720, Release, clocks not pinned | spinner-ramp | 157.6 | 6.34 | 6.158 | 0.096 | 0.458 | 0.000 | 4.648 | 0.640 | 0.316 |
| 2026-12-22 | 12.2 with --no-occlusion | 1280×720, Release, clocks not pinned | horizon | 185.7 | 5.38 | 5.221 | 0.098 | 0.531 | 0.000 | 3.481 | 0.780 | 0.330 |
| 2026-12-22 | 12.4 before (main plus the plan) | 1280×720, Release, clocks not pinned | overview | 187.8 | 5.33 | 5.102 | 0.101 | 0.495 | 0.254 | 3.379 | 0.558 | 0.314 |
| 2026-12-22 | 12.4 before (main plus the plan) | 1280×720, Release, clocks not pinned | pegs-low | 103.9 | 9.62 | 9.107 | 0.160 | 1.002 | 0.511 | 6.127 | 0.903 | 0.403 |
| 2026-12-22 | 12.4 before (main plus the plan) | 1280×720, Release, clocks not pinned | marble-pegs | 109.2 | 9.16 | 8.732 | 0.120 | 0.719 | 0.478 | 5.802 | 1.240 | 0.373 |
| 2026-12-22 | 12.4 before (main plus the plan) | 1280×720, Release, clocks not pinned | movers | 179.0 | 5.59 | 5.353 | 0.110 | 0.624 | 0.237 | 3.394 | 0.670 | 0.318 |
| 2026-12-22 | 12.4 before (main plus the plan) | 1280×720, Release, clocks not pinned | spinner-ramp | 141.6 | 7.06 | 6.756 | 0.102 | 0.477 | 0.310 | 4.878 | 0.664 | 0.325 |
| 2026-12-22 | 12.4 before (main plus the plan) | 1280×720, Release, clocks not pinned | horizon | 177.6 | 5.63 | 5.405 | 0.099 | 0.520 | 0.279 | 3.387 | 0.786 | 0.334 |
| 2026-12-22 | 12.4 near shadow layer | 1280×720, Release, clocks not pinned | overview | 166.4 | 6.01 | 5.720 | 0.314 | 0.539 | 0.269 | 3.731 | 0.555 | 0.312 |
| 2026-12-22 | 12.4 near shadow layer | 1280×720, Release, clocks not pinned | pegs-low | 172.1 | 5.81 | 5.497 | 0.329 | 0.561 | 0.316 | 3.223 | 0.741 | 0.327 |
| 2026-12-22 | 12.4 near shadow layer | 1280×720, Release, clocks not pinned | marble-pegs | 135.1 | 7.40 | 6.993 | 0.325 | 0.547 | 0.386 | 4.237 | 1.142 | 0.355 |
| 2026-12-22 | 12.4 near shadow layer | 1280×720, Release, clocks not pinned | movers | 196.6 | 5.09 | 4.798 | 0.298 | 0.527 | 0.210 | 2.812 | 0.645 | 0.307 |
| 2026-12-22 | 12.4 near shadow layer | 1280×720, Release, clocks not pinned | spinner-ramp | 149.9 | 6.67 | 6.323 | 0.298 | 0.435 | 0.283 | 4.343 | 0.646 | 0.317 |
| 2026-12-22 | 12.4 near shadow layer | 1280×720, Release, clocks not pinned | horizon | 179.1 | 5.58 | 5.339 | 0.293 | 0.492 | 0.265 | 3.191 | 0.772 | 0.327 |
| 2026-12-23 | 12.3 before (45cfb09) | RTX 5080, 1280×720, Release, clocks not pinned | overview | 1801.3 | 0.56 | 0.489 | 0.063 | 0.070 | 0.045 | 0.250 | 0.030 | 0.031 |
| 2026-12-23 | 12.3 before (45cfb09) | RTX 5080, 1280×720, Release, clocks not pinned | pegs-low | 1684.9 | 0.59 | 0.527 | 0.063 | 0.075 | 0.061 | 0.261 | 0.035 | 0.031 |
| 2026-12-23 | 12.3 before (45cfb09) | RTX 5080, 1280×720, Release, clocks not pinned | marble-pegs | 1369.0 | 0.73 | 0.655 | 0.064 | 0.075 | 0.066 | 0.374 | 0.045 | 0.032 |
| 2026-12-23 | 12.3 before (45cfb09) | RTX 5080, 1280×720, Release, clocks not pinned | movers | 1901.5 | 0.53 | 0.462 | 0.063 | 0.073 | 0.041 | 0.220 | 0.034 | 0.032 |
| 2026-12-23 | 12.3 before (45cfb09) | RTX 5080, 1280×720, Release, clocks not pinned | spinner-ramp | 1463.3 | 0.68 | 0.611 | 0.063 | 0.062 | 0.053 | 0.363 | 0.037 | 0.032 |
| 2026-12-23 | 12.3 before (45cfb09) | RTX 5080, 1280×720, Release, clocks not pinned | horizon | 1656.8 | 0.60 | 0.536 | 0.062 | 0.070 | 0.054 | 0.275 | 0.043 | 0.032 |
| 2026-12-23 | 12.3 wood grain | RTX 5080, 1280×720, Release, clocks not pinned | overview | 1757.5 | 0.57 | 0.506 | 0.063 | 0.072 | 0.045 | 0.265 | 0.030 | 0.031 |
| 2026-12-23 | 12.3 wood grain | RTX 5080, 1280×720, Release, clocks not pinned | pegs-low | 1594.0 | 0.63 | 0.561 | 0.065 | 0.077 | 0.061 | 0.292 | 0.035 | 0.032 |
| 2026-12-23 | 12.3 wood grain | RTX 5080, 1280×720, Release, clocks not pinned | marble-pegs | 1293.6 | 0.77 | 0.694 | 0.065 | 0.077 | 0.066 | 0.409 | 0.045 | 0.032 |
| 2026-12-23 | 12.3 wood grain | RTX 5080, 1280×720, Release, clocks not pinned | movers | 1872.1 | 0.53 | 0.476 | 0.063 | 0.076 | 0.040 | 0.230 | 0.036 | 0.031 |
| 2026-12-23 | 12.3 wood grain | RTX 5080, 1280×720, Release, clocks not pinned | spinner-ramp | 1404.5 | 0.71 | 0.635 | 0.063 | 0.064 | 0.053 | 0.385 | 0.039 | 0.031 |
| 2026-12-23 | 12.3 wood grain | RTX 5080, 1280×720, Release, clocks not pinned | horizon | 1574.8 | 0.64 | 0.564 | 0.062 | 0.073 | 0.053 | 0.296 | 0.049 | 0.032 |

## Frame loop input gap

`input gap max` from the per-second `Frame stats:` line (PLAN 10.2l): the longest time between two input reads
(`pump_events()` before a tick). Ideal: one 240 Hz tick, 4.17 ms. Radeon 780M (RADV), Wayland, `--playground`,
1280×720, frame cap as the present mode sets it (FIFO: none; mailbox: 60 fps), clocks not pinned, a few stable
seconds each. Frame work = the line's `work avg` (CPU per frame).

| Date | Commit / step | Build | Present mode | input gap max (ms) | work avg (ms) | Notes |
|---|---|---|---|---|---|---|
| 2026-12-16 | 10.2l before (FIFO default, A-089) | Debug | fifo | 18.52–48.64 | — | blocked ≈ 16 ms per frame in `vkAcquireNextImageKHR` |
| 2026-12-16 | 10.2l before | Debug | mailbox | 4.25–4.91 | — | |
| 2026-12-16 | 10.2l (A-090) | Debug | fifo | 5.31–7.20 | 3.44–3.55 | a frame's CPU work can fall between two ticks |
| 2026-12-16 | 10.2l | Debug | mailbox | 4.83–4.86 | 3.27 | |
| 2026-12-16 | 10.2l | Release (profile preset) | fifo | 4.20–4.26 | 0.83–0.87 | 1 ms readiness polls while waiting |
| 2026-12-16 | 10.2l | Release (profile preset) | mailbox | 4.24–4.29 | 0.38–0.42 | |

## Startup / one-time costs

| Date | Commit / step | Cost | Notes |
|---|---|---|---|
| 2026-12-10 | Step 5.2 | Environment cube generation 0.39 ms GPU (Debug), 0.17 ms GPU (Release) | 256², 9 mips; CPU 1.1 ms incl. pipeline creation (Release, cache hit) |
| 2026-12-10 | Step 5.3 | IBL generation 5.5 ms GPU (Release and Debug alike) | 13 ms CPU for environment + IBL, incl. pipeline creation (Release) |

## Program size (PLAN 23.1)

Arch Linux x86-64, clang 23.1.7, Release with LTO, `strip -s`, then `xz -9e`. Without shaders and fonts. The `minimal` rows are this step's PR (the first with
only SDL's audio off); the first row is the Release build that was there before it, on a commit that wasn't noted.

| Date | Program | Stripped | Compressed | Notes |
|---|---|---|---|---|
| 2027-01-02 | `falling-boxes`, before the split | 5,544,096 | 1,749,612 | every part |
| 2027-01-02 | `minimal` | 4,379,976 | 1,335,076 | core and render only; its 20 shaders: 189,756, compressed 34,300 |
| 2027-01-02 | `minimal`, SDL without render, GPU and camera | 3,741,888 | 1,147,548 | what is built now |

## Generated courses

What `taw --generator-sweep 1000` logs (PLAN 15.4a), Release build. From 15.4b on, Time also gives the shortest and longest course. The test driver takes each course the safe way round its forks, keeping to the
route's careful speeds and waiting for movers: compare rows with each other, not with a player's times. All but "Generating" (measured with
every core busy: a Ryzen 7 8845HS here, a Ryzen 7 9800X3D from version 8 on) should come out the same on any machine.
Falls, from version 9 on: how often the driver falls and tries again on a course, both ways round its forks together (HANDBOOK G-128).

| Date | Commit / step | Difficulty | Courses | Time | Length | Average speed | Top speed (highest) | Time below 3 m/s | Sharp turns | Sections | Shared with the next course | Generating | Layouts tried (most) | Shortened | Falls |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 2026-12-27 | Step 15.4a, generator version 2 (baseline) | 1 | 200 | 58.8 s | 133 m | 2.27 m/s | 5.7 (6.1) m/s | 89% | 10.9 | 9.0 | 100% | 22 ms | 21.2 (36) | 0 |
| 2026-12-27 | Step 15.4a, generator version 2 (baseline) | 2 | 200 | 91.2 s | 184 m | 2.02 m/s | 5.9 (6.3) m/s | 91% | 16.1 | 12.0 | 100% | 32 ms | 18.2 (31) | 0 |
| 2026-12-27 | Step 15.4a, generator version 2 (baseline) | 3 | 200 | 122.2 s | 229 m | 1.87 m/s | 6.1 (6.4) m/s | 92% | 20.2 | 16.0 | 100% | 40 ms | 16.1 (30) | 0 |
| 2026-12-27 | Step 15.4a, generator version 2 (baseline) | 4 | 200 | 129.1 s | 248 m | 1.92 m/s | 6.2 (6.2) m/s | 91% | 22.0 | 18.0 | 100% | 52 ms | 18.2 (34) | 0 |
| 2026-12-27 | Step 15.4a, generator version 2 (baseline) | 5 | 200 | 154.8 s | 310 m | 2.00 m/s | 6.2 (6.2) m/s | 90% | 28.6 | 22.0 | 100% | 67 ms | 18.7 (35) | 0 |
| 2026-12-28 | Step 15.4b, generator version 3, seeds 1 to 1500 | 1 | 300 | 33.3 (16 to 59) s | 84 m | 2.52 m/s | 5.2 (6.2) m/s | 80% | 4.6 | 5.9 | 66% | 87 ms | 78.8 (274) | 167 |
| 2026-12-28 | Step 15.4b, generator version 3, seeds 1 to 1500 | 2 | 300 | 59.2 (31 to 94) s | 125 m | 2.12 m/s | 5.8 (6.3) m/s | 86% | 8.0 | 9.2 | 79% | 46 ms | 15.7 (90) | 65 |
| 2026-12-28 | Step 15.4b, generator version 3, seeds 1 to 1500 | 3 | 300 | 83.0 (47 to 120) s | 158 m | 1.91 m/s | 6.1 (6.4) m/s | 87% | 10.0 | 12.1 | 77% | 82 ms | 21.9 (110) | 79 |
| 2026-12-28 | Step 15.4b, generator version 3, seeds 1 to 1500 | 4 | 300 | 94.0 (48 to 138) s | 185 m | 1.97 m/s | 6.1 (6.2) m/s | 87% | 13.4 | 14.0 | 77% | 39 ms | 8.3 (75) | 27 |
| 2026-12-28 | Step 15.4b, generator version 3, seeds 1 to 1500 | 5 | 300 | 111.3 (62 to 161) s | 229 m | 2.06 m/s | 6.1 (6.2) m/s | 85% | 17.2 | 16.8 | 75% | 50 ms | 9.1 (73) | 31 |
| 2026-12-28 | Step 15.4c, generator version 5, seeds 1 to 1000 | 1 | 200 | 33.1 (16 to 59) s | 83 m | 2.52 m/s | 5.1 (6.2) m/s | 80% | 4.5 | 5.9 | 66% | 86 ms | 81.6 (245) | 124 |
| 2026-12-28 | Step 15.4c, generator version 5, seeds 1 to 1000 | 2 | 200 | 59.1 (33 to 94) s | 125 m | 2.12 m/s | 5.8 (6.3) m/s | 86% | 8.0 | 9.3 | 80% | 44 ms | 15.6 (80) | 44 |
| 2026-12-28 | Step 15.4c, generator version 5, seeds 1 to 1000 | 3 | 200 | 55.4 (29 to 72) s | 327 m | 5.89 m/s | 11.1 (12.9) m/s | 14% | 2.0 | 9.9 | 54% | 16 ms | 7.2 (65) | 27 |
| 2026-12-28 | Step 15.4c, generator version 5, seeds 1 to 1000 | 4 | 200 | 93.6 (48 to 138) s | 184 m | 1.97 m/s | 6.1 (6.2) m/s | 87% | 13.3 | 13.9 | 77% | 33 ms | 7.5 (75) | 16 |
| 2026-12-28 | Step 15.4c, generator version 5, seeds 1 to 1000 | 5 | 200 | 110.8 (62 to 161) s | 228 m | 2.06 m/s | 6.1 (6.2) m/s | 85% | 17.0 | 16.7 | 75% | 48 ms | 9.3 (73) | 22 |
| 2026-12-28 | Step 15.4d1, generator version 6, seeds 1 to 1000 | 1 | 200 | 33.1 (16 to 59) s | 83 m | 2.52 m/s | 5.1 (6.2) m/s | 80% | 4.5 | 5.9 | 66% | 92 ms | 81.6 (245) | 124 |
| 2026-12-28 | Step 15.4d1, generator version 6, seeds 1 to 1000 | 2 | 200 | 58.7 (33 to 94) s | 125 m | 2.13 m/s | 5.8 (6.3) m/s | 86% | 8.0 | 9.2 | 81% | 50 ms | 16.9 (78) | 48 |
| 2026-12-28 | Step 15.4d1, generator version 6, seeds 1 to 1000 | 3 | 200 | 60.5 (31 to 93) s | 283 m | 4.68 m/s | 9.8 (12.8) m/s | 29% | 2.0 | 10.1 | 41% | 6 ms | 3.2 (64) | 9 |
| 2026-12-28 | Step 15.4d1, generator version 6, seeds 1 to 1000 | 4 | 200 | 94.2 (48 to 133) s | 184 m | 1.96 m/s | 6.1 (6.2) m/s | 87% | 13.7 | 13.8 | 78% | 59 ms | 13.3 (93) | 32 |
| 2026-12-28 | Step 15.4d1, generator version 6, seeds 1 to 1000 | 5 | 200 | 111.5 (64 to 161) s | 230 m | 2.06 m/s | 6.2 (6.2) m/s | 85% | 17.3 | 16.6 | 76% | 74 ms | 14.6 (110) | 34 |
| 2026-12-28 | Step 15.4d2, generator version 7, seeds 1 to 1000 | 1 | 200 | 33.1 (16 to 59) s | 83 m | 2.52 m/s | 5.1 (6.2) m/s | 80% | 4.5 | 5.9 | 66% | 88 ms | 81.6 (245) | 124 |
| 2026-12-28 | Step 15.4d2, generator version 7, seeds 1 to 1000 | 2 | 200 | 58.7 (33 to 94) s | 125 m | 2.13 m/s | 5.8 (6.3) m/s | 86% | 8.0 | 9.2 | 81% | 49 ms | 16.9 (78) | 48 |
| 2026-12-28 | Step 15.4d2, generator version 7, seeds 1 to 1000 | 3 | 200 | 61.9 (31 to 102) s | 290 m | 4.69 m/s | 9.9 (12.4) m/s | 27% | 2.0 | 10.0 | 39% | 20 ms | 6.5 (151) | 20 |
| 2026-12-28 | Step 15.4d2, generator version 7, seeds 1 to 1000 | 4 | 200 | 94.2 (48 to 133) s | 184 m | 1.96 m/s | 6.1 (6.2) m/s | 87% | 13.7 | 13.8 | 78% | 58 ms | 13.3 (93) | 32 |
| 2026-12-28 | Step 15.4d2, generator version 7, seeds 1 to 1000 | 5 | 200 | 111.5 (64 to 161) s | 230 m | 2.06 m/s | 6.2 (6.2) m/s | 85% | 17.3 | 16.6 | 76% | 73 ms | 14.6 (110) | 34 |
| 2026-12-29 | Step 15.4d3, generator version 8, seeds 1 to 1000 | 1 | 200 | 34.6 (28 to 41) s | 158 m | 4.57 m/s | 6.7 (8.4) m/s | 13% | 0.0 | 3.6 | 38% | 49 ms | 19.6 (35) | 13 |
| 2026-12-29 | Step 15.4d3, generator version 8, seeds 1 to 1000 | 2 | 200 | 40.1 (34 to 49) s | 186 m | 4.65 m/s | 7.9 (10.4) m/s | 14% | 0.1 | 4.2 | 36% | 70 ms | 22.9 (39) | 30 |
| 2026-12-29 | Step 15.4d3, generator version 8, seeds 1 to 1000 | 3 | 200 | 53.4 (44 to 63) s | 262 m | 4.91 m/s | 8.8 (12.4) m/s | 10% | 0.2 | 5.2 | 42% | 125 ms | 24.7 (42) | 138 |
| 2026-12-29 | Step 15.4d3, generator version 8, seeds 1 to 1000 | 4 | 198 | 66.8 (50 to 82) s | 339 m | 5.08 m/s | 10.2 (13.8) m/s | 10% | 0.6 | 6.5 | 43% | 268 ms | 32.8 (61) | 190 |
| 2026-12-29 | Step 15.4d3, generator version 8, seeds 1 to 1000 | 5 | 199 | 76.1 (56 to 104) s | 388 m | 5.10 m/s | 11.1 (14.2) m/s | 9% | 0.8 | 7.6 | 47% | 570 ms | 56.4 (73) | 174 |
| 2026-12-30 | Step 15.4e, generator version 9, seeds 1 to 1000 | 1 | 200 | 34.6 (28 to 41) s | 158 m | 4.57 m/s | 6.7 (8.4) m/s | 13% | 0.0 | 3.6 | 38% | 42 ms | 19.6 (35) | 13 | 0.0 |
| 2026-12-30 | Step 15.4e, generator version 9, seeds 1 to 1000 | 2 | 200 | 40.1 (34 to 49) s | 186 m | 4.65 m/s | 7.7 (10.4) m/s | 14% | 0.1 | 4.2 | 36% | 67 ms | 22.9 (39) | 30 | 0.0 |
| 2026-12-30 | Step 15.4e, generator version 9, seeds 1 to 1000 | 3 | 200 | 53.4 (44 to 63) s | 262 m | 4.91 m/s | 8.4 (10.7) m/s | 10% | 0.2 | 5.2 | 42% | 127 ms | 24.7 (42) | 138 | 0.0 |
| 2026-12-30 | Step 15.4e, generator version 9, seeds 1 to 1000 | 4 | 200 | 66.7 (50 to 82) s | 339 m | 5.08 m/s | 9.9 (13.0) m/s | 10% | 0.6 | 6.5 | 43% | 325 ms | 32.8 (61) | 192 | 0.3 |
| 2026-12-30 | Step 15.4e, generator version 9, seeds 1 to 1000 | 5 | 200 | 75.8 (58 to 101) s | 466 m | 6.15 m/s | 12.7 (15.8) m/s | 7% | 0.6 | 8.8 | 48% | 601 ms | 46.4 (61) | 164 | 12.9 |

## CI job times

GitHub-hosted `ubuntu-latest` (4 cores), wall time of each step from the run's job data. Hosted runners vary
from run to run; treat differences under ~25% as noise.

| Date | Commit / step | Job | Step times | Notes |
|---|---|---|---|---|
| 2026-12-16 | PR #91 (b3eb7cb) | CodeQL | create database 272 s (build job 5 min 46 s), analyze job 8 min 7 s | one thread (CLI default) |
| 2026-12-16 | PR #91 (c7cd2cb) | CodeQL | configure 59 s, deps 104 s, create database 272 s, analyze 283 s | one thread; build job 7 min 57 s, analyze job 5 min 5 s |
| 2026-12-16 | PR #92, Track C.5 | CodeQL | configure 40 s, deps 51 s, create database 142 s, analyze 113 s | `--threads=0`; build job 4 min 33 s, analyze job 2 min 15 s (A-087) |

## How to add a measurement

**Preferred (since PLAN 10.2i): `taw --benchmark`.** It shows `levels/benchmark.toml`'s fixed views in turn, averages
each after a 1 s settle and logs a ready-made table whose columns (View onwards) match "Benchmark runs": paste its rows there, prefixed
with the date, commit and config (build, window size if not 1280×720, options such as `--probe-size`). Runs are only comparable while the benchmark
level and its views are unchanged; a row after a change to them says so. Run before and after a change, same build
and size; with clocks not pinned, repeat a run when a difference is under ~10%.

Ad hoc (a view the benchmark doesn't have):

1. Build Debug (`cmake --preset debug`; Windows: `cmake --preset windows-debug`), run uncapped
   (`--max-fps 0`) at a stated window size.
2. Hold the view steady for a few seconds; copy the stable `Frame stats:` lines (skip the first seconds —
   GPU clocks ramp).
3. For a delta (a new pass, a capture), run the closest no-op baseline at the same size and view it against.
4. Append the row(s) here, then interpret in HANDBOOK (F- entry) and PLAN as usual.
