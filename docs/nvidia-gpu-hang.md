# NVIDIA Linux driver: fragment shader hangs the GPU (Xid 109, CTX SWITCH TIMEOUT)

Bug report for NVIDIA, written 2026-12-23. Attach `nvidia-gpu-hang-shaders.tar.gz` and the output of
`sudo nvidia-bug-report.sh`.

## Summary

A Vulkan fragment shader hangs the GPU on an RTX 5080 with driver 620.85.02 on Linux when its SPIR-V has been optimized
with `glslc -O`. The kernel logs Xid 109 (`CTX SWITCH TIMEOUT`) and the whole desktop freezes, mouse pointer included.
The same GLSL compiled with `-O0` runs without a hang. Both SPIR-V modules pass `spirv-val`, and the shader's loops are
bounded.

We suspect a shader compiler bug in the driver, but haven't proven it: a fault in spirv-opt's output that `spirv-val`
can't detect is also possible.

## System

| | |
|---|---|
| GPU | GeForce RTX 5080, VBIOS 98.03.6C.00.3F |
| Driver | 620.85.02, open kernel modules (`nvidia-utils` 620.85.02-2) |
| OS | CachyOS, kernel 7.4.0-1-cachyos |
| Desktop | KDE Plasma 6.8.4, Wayland |
| CPU | AMD Ryzen 7 9800X3D (its integrated GPU is enabled, but the game renders on the RTX 5080) |
| Shader tools | shaderc 2026.5, SPIRV-Tools 1.4.370.0, target `vulkan1.3` |

Not tested: other driver versions, other NVIDIA GPUs, the proprietary kernel modules, Windows.

## Steps to reproduce

**Save your work first: this freezes the desktop.**

1. Build the commit before our workaround (needs CMake, Ninja, Clang and the Vulkan SDK tools; see its README):

   ```sh
   git clone https://github.com/hyzor/taw && cd taw
   git checkout c4f1989d5ab0b55819ce1879c04024772c388d32
   cmake --workflow --preset release
   ```

2. Make a level where the marble starts on a slope and rolls by itself, by changing the start position:

   ```sh
   sed 's/^position = \[0.0, 0.0, 2.0\]$/position = [8.0, 1.95, -4.0]/' game/levels/playground.toml > roll.toml
   ```

3. Run it for 6 seconds, then check the kernel log:

   ```sh
   ./build/release/taw --level roll.toml --run-for 6
   journalctl -k | grep Xid
   ```

**Expected:** the marble rolls and the game exits after 6 seconds.
**Actual:** the GPU hangs. With the marble standing still there was no hang (5 of 5 runs, on another level).

To try another variant of the shader, copy it over `build/release/shaders/metal.frag.spv` and run step 3 again.

## Kernel log

```
NVRM: loading NVIDIA UNIX Open Kernel Module for x86_64  620.85.02  Release Build
NVRM: Xid (PCI:0000:01:00): 109, pid=16165, name=taw, channel 0x0000001d, errorString CTX SWITCH TIMEOUT, Info 0xbc02c
NVRM: GPU0 nvAssertFailedNoLog: Assertion failed: KGSP service called when no KGSP interrupt pending
NVRM: Xid (PCI:0000:01:00): 109, pid=54084, name=taw, channel 0x00000020, errorString CTX SWITCH TIMEOUT, Info 0xbc034
```

There were 17 such Xid 109 entries on 2026-12-22, all from this program and all within one boot. The assertion was
logged once, a second after the first hang. All later entries have Info `0xbc034`, except one with `0x13c034`.

## What we narrowed down

**It is this one shader.** With every shader optimized, or with other groups of shaders swapped for unoptimized ones,
8 of 8 runs hung. With only `metal.frag` unoptimized, none did.

**It depends on three optimizer passes.** `spirv-opt -O` runs 44 passes. We applied the first N of them to the `-O0`
module:

| Module | Result | Attached as |
|---|---|---|
| `glslc -O0` | no hang (4 runs of about 1,200 frames) | `metal-O0-ok.spv` |
| first 16 passes, up to `ssa-rewrite` | no hang (1 run, 1,200 frames) | `metal-pass16-ok.spv` |
| first 19 passes | **hang** (1 run) | `metal-pass19-hangs.spv` |
| first 24 passes | **hang** (1 run) | |
| all 44 passes | **hang** (1 run) | |
| `glslc -O`, as the game shipped it | **hang** (8 of 8 runs) | `metal-O-hangs.spv` |

Passes 17 to 19 are `eliminate-dead-code-aggressive`, `ccp` and `eliminate-dead-code-aggressive`. `passes.txt` in the
archive lists all 44 in order. The closest pair to compare is `metal-pass16-ok.spv` and `metal-pass19-hangs.spv`.

**These changes to the source did not help** (one run each, all hung):

- giving the ray march loop in `screen_reflection()` a single exit instead of returns inside it
- removing the early return in `sun_occlusion()`
- leaving `sun_occlusion()` out of the floor reflections

## The shader

- Source: [`game/shaders/metal.frag`](https://github.com/hyzor/taw/blob/c4f1989d5ab0b55819ce1879c04024772c388d32/game/shaders/metal.frag),
  which includes files from `game/shaders/` and `kiln/shaders/`.
- It draws polished metal: a screen-space ray march through a depth copy, with a reflection cube as fallback, and
  analytic shadows from spheres.
- Compiled with `glslc --target-env=vulkan1.3 -O -I kiln/shaders -o metal.frag.spv game/shaders/metal.frag`. With the
  versions above, this gives `metal-O-hangs.spv` byte for byte.

## Workaround

Compiling `metal.frag` with `-O0` stopped the hang. The game has since replaced the material and no longer uses the
shader, so current versions don't reproduce this. Use the commit above.
