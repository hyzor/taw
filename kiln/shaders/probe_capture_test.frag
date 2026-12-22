#version 460
#extension GL_GOOGLE_include_directive : require

// Self-test material for the reflection probe capture (PLAN 10.2g): a colour of its own when the capturing flag is set,
// grey otherwise, which proves that the capture recorded the flag into the face frame data. The blue channel also
// encodes the enabled flag (0.875 set, 0.375 clear): the fixture's capture is the probe's first, binding 7 is the
// environment stand-in, and enabled must be clear so shaders don't box-project the stand-in as a local capture.

#include "lighting.glsl"

layout(location = 0) out vec4 out_color;

void main()
{
    out_color = probe_capturing() ? vec4(0.125, 0.625, probe_enabled() ? 0.875 : 0.375, 1.0) : vec4(0.25, 0.25, 0.25, 1.0);
}
