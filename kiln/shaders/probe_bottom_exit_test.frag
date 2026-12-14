#version 460
#extension GL_GOOGLE_include_directive : require

// Self-test material for probe/SSR arbitration (PLAN 10.2g slice 2): a polished white conductor reflecting
// params.xyz, handed a synthetic bottom-exit ScreenReflection (screen_reflection.glsl's unvalidated fallback:
// red at 0.9 confidence, no surface distance) instead of marching. With the probe enabled the red must not
// blend over the probe image on a horizontal ray, and must on a downward one (the floor below the frame,
// G-044); disabled, it fills in over the environment as it did before the probe. A params.xyz longer than
// 1.5 instead hands a floor exit (bottom row sky, no radiance, G-045) with a maple ground proxy half a metre
// below the origin: downward over the probe it must read floor-like, not the probe's blue; horizontal, the
// gate keeps the probe.

#include "lighting.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main()
{
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 r = normalize(pc.params.xyz);
    const vec3 n = normalize(v + r); // reflects -v onto r
    const vec3 axis = abs(n.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(axis, n));
    const Conductor conductor = Conductor(in_color.rgb, vec3(1.0), pc.params.w, 0.0);
    const bool floor_exit = length(pc.params.xyz) > 1.5;
    const ScreenReflection bottom_exit =
        floor_exit ? ScreenReflection(vec3(0.0), 0.9, 1.0, false, true)
                   : ScreenReflection(vec3(0.8, 0.1, 0.1), 0.9, 1.0, false, false);
    const GroundProxy ground =
        floor_exit ? GroundProxy(-0.5, vec3(0.62, 0.40, 0.20) * 0.9, 3.0) : kNoGround;
    out_color = vec4(shade_conductor(conductor, in_world_position, n, t, ground, bottom_exit), 1.0);
}
