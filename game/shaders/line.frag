#version 460
#extension GL_GOOGLE_include_directive : require

// A line painted across the wood: the finish's checks or a checkpoint's plain stripe (taw::line_band_mesh()). Seen low
// and far a line is thinner than a pixel, so drawn as plain geometry it blinks as pixels hit and miss it (TAA can't hold
// it either: its history is rejected each time). So the mesh is wider than the paint, and the paint is filtered here:
// its share of the pixel's footprint is mixed with the floor's average colour, and checks finer than a pixel average out.
//   - vertex uv: metres along the line from its start, and across it from its middle;
//   - the draw's color: the paint (times the checks, where there are any);
//   - pc.params: x = half the paint's width, y = the checks' size across the line (0: a plain stripe), z = along it.

#include "lighting.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;
layout(location = 4) in vec2 in_uv;

layout(location = 0) out vec4 out_color;

// The finish's checks, black and cream (linear albedo), as on its flags (checker_color() in level.cpp).
const vec3 kCheckDark = vec3(0.02);
const vec3 kCheckLight = vec3(0.76, 0.74, 0.64);
// The floor under a line: maple (taw::species_albedo) at wood.frag's average over its rings, 0.9 of the early wood.
const vec3 kFloorAlbedo = vec3(0.52, 0.26, 0.09) * 0.9;
const float kMinCoverage = 0.004; // less paint than this isn't drawn: the wood itself shows

// Integral from 0 of a square wave of period 2 that is 1 on [0, 1) and -1 on [1, 2).
float square_wave_integral(float x)
{
    return 1.0 - abs(mod(x, 2.0) - 1.0);
}

// That wave's average over [low, high].
float square_wave(float low, float high)
{
    return (square_wave_integral(high) - square_wave_integral(low)) / max(high - low, 1e-6);
}

void main()
{
    const float half_width = pc.params.x;
    const vec2 footprint = max(abs(dFdx(in_uv)) + abs(dFdy(in_uv)), vec2(1e-5));
    // The part of the footprint across the line that is painted.
    const float low = max(in_uv.y - 0.5 * footprint.y, -half_width);
    const float high = min(in_uv.y + 0.5 * footprint.y, half_width);
    const float coverage = clamp((high - low) / footprint.y, 0.0, 1.0);
    if (coverage < kMinCoverage) {
        discard;
    }
    vec3 paint = in_color.rgb;
    if (pc.params.y > 0.0) {
        const vec2 along = (in_uv.x + vec2(-0.5, 0.5) * footprint.x) / pc.params.z;
        const vec2 across = (vec2(low, high) + half_width) / pc.params.y;
        const float checks = square_wave(along.x, along.y) * square_wave(across.x, across.y); // 1: dark, -1: light
        paint *= mix(kCheckLight, kCheckDark, 0.5 + 0.5 * checks);
    }
    const Material material = Material(mix(kFloorAlbedo, paint, coverage), pc.roughness, 0.0);
    const ClearCoat no_coat = ClearCoat(0.0, 0.0);
    const vec3 n = normalize(in_world_normal);
    const AmbientVisibility ambient = AmbientVisibility(ball_ambient(in_world_position, n), n, 1.0);
    out_color = vec4(shade_surface(material, no_coat, in_world_position, n, ambient), 1.0);
}
