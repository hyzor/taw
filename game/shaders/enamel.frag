#version 460
#extension GL_GOOGLE_include_directive : require

// Enamelled steel with black and yellow warning stripes, for what turns: spinners all over, disks round their rim, with a dark plate
// inside it. Smooth and glossy, so that it isn't taken for the track's wood.
// Per draw: pc.params.x is a disk's radius (0: striped all over). No other colour counts, not the draw's nor the vertices'. The
// stripes are laid out in object space, whose origin is on the axis it turns about.

#include "lighting.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 3) in vec3 in_object_position;

layout(location = 0) out vec4 out_color;

const vec3 kYellow = vec3(0.80, 0.40, 0.008);
const vec3 kBlack = vec3(0.012);
const vec3 kPlate = vec3(0.050, 0.053, 0.058);
const float kTurn = 6.2831853;
const float kStripePair = 0.56; // metres a black and a yellow one take
const float kRim = 0.24;        // of a disk's radius that is striped
const float kGroove = 0.012;    // half the width of the line between rim and plate, metres
const float kGlaze = 0.09;      // roughness of the clear coat

void main()
{
    const vec3 o = in_object_position;
    const vec3 ox = dFdx(o);
    const vec3 oy = dFdy(o);
    const float disk = pc.params.x;
    float phase = (o.x + o.y + o.z) / kStripePair; // leaning on every face of a box
    vec3 rate = vec3(1.0 / kStripePair);
    float rim = 1.0;
    float groove = 0.0;
    if (disk > 0.0) {
        const float out_from = max(length(o.xz), 1e-3);
        const vec3 outwards = vec3(o.x, 0.0, o.z) / out_from;
        const float pairs = round(kTurn * disk / kStripePair);
        phase = pairs * atan(o.z, o.x) / kTurn + (out_from + o.y) / kStripePair;
        // Not from its derivatives: the angle jumps by a whole turn.
        rate = pairs / kTurn * vec3(-o.z, 0.0, o.x) / (out_from * out_from) + (outwards + vec3(0.0, 1.0, 0.0)) / kStripePair;
        const float pixel = max(abs(dot(outwards, ox)) + abs(dot(outwards, oy)), 1e-5);
        const float inside = out_from - (1.0 - kRim) * disk;
        rim = clamp(inside / pixel + 0.5, 0.0, 1.0);
        groove = clamp((kGroove - abs(inside)) / pixel + 0.5, 0.0, 1.0) * min(2.0 * kGroove / pixel, 1.0);
    }
    const float extent = max(abs(dot(rate, ox)) + abs(dot(rate, oy)), 1e-5);
    const float edge = clamp((abs(fract(phase) - 0.5) - 0.25) / extent + 0.5, 0.0, 1.0);
    const float yellow = mix(edge, 0.5, smoothstep(0.4, 0.9, extent)); // their mean where they are finer than a pixel

    const vec3 albedo = mix(kPlate, mix(kBlack, kYellow, yellow), rim) * (1.0 - 0.8 * groove);
    // The plate is duller: a floor to roll on, on which the marble is to be seen.
    const Material material = Material(albedo, mix(0.45, 0.3, rim), 0.0);
    const ClearCoat glaze = ClearCoat(mix(0.25, 0.7, rim), mix(0.3, kGlaze, rim));
    out_color = vec4(shade_surface(material, glaze, in_world_position, normalize(in_world_normal)), 1.0);
}
