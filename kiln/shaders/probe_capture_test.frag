#version 460
#extension GL_GOOGLE_include_directive : require

// Self-test material for the reflection probe capture (PLAN 10.2g): like screen_reflection_test.frag, but writes a
// distinct colour when the capturing flag is set, before marching. The probe fixture's -X box marches towards the
// face camera, so the march's towards-camera guard returns the grey fallback whether or not the flag is set; only
// this colour proves the capture recorded the flag into the face frame data. The blue channel also encodes the
// enabled flag (0.875 set, 0.375 clear): the fixture's capture is the probe's first, binding 7 is the environment
// stand-in, and enabled must be clear so conductors don't box-project the stand-in as a local capture.

#include "lighting.glsl"
#include "scene_inputs.glsl"
#include "screen_reflection.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;

layout(location = 0) out vec4 out_color;

void main()
{
    if (probe_capturing()) {
        out_color = vec4(0.125, 0.625, probe_enabled() ? 0.875 : 0.375, 1.0);
        return;
    }
    const ScreenReflection screen =
        screen_reflection(in_world_position, normalize(in_world_normal), normalize(pc.params.xyz), pc.params.w);
    out_color = vec4(mix(vec3(0.25), screen.radiance, screen.confidence), 1.0);
}
