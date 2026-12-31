#version 460
#extension GL_GOOGLE_include_directive : require

// A dome of coloured glass with a bulb in it, as a warning lamp: the bumpers' top. The bulb is a hot spot where one looks at it,
// with the glass aglow around it and deep in colour towards the rim, faceted like a lens, under a clear surface that mirrors the
// sky and the sun. Its light swells slowly, so that it is seen from afar. It lights nothing around it.
// Per draw: pc.color (times the vertex color) is the glass's colour, pc.params.x how much brighter than usual it is (0: as
// usual, 1: twice), pc.params.y where in its swell it starts (radians). Its object must not be turned or scaled.

#include "lighting.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec3 in_object_position;

layout(location = 0) out vec4 out_color;

const vec3 kBulb = vec3(0.0, 0.73, 0.0); // in the object
const float kSwell = 0.3;                // of its light, up and down
const float kSwellRate = 4.4;            // radians per second
const float kFacets = 12.0;
const float kSurfaceRoughness = 0.12;

void main()
{
    const vec3 n = normalize(in_world_normal);
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 l = pc.frame.sun_direction.xyz;
    const float facing = clamp(dot(n, v), 0.0, 1.0);

    // Facets inside the glass bend the way to the bulb a little, each its own; none at the top, where they meet.
    const vec2 across = in_object_position.xz;
    const float out_from = length(across);
    const float facet = fract(kFacets * atan(across.y, across.x) / 6.2831853) - 0.5;
    const vec3 around = vec3(-across.y, 0.0, across.x) / max(out_from, 1e-3);
    const vec3 inward = normalize(refract(-v, normalize(n + 0.5 * facet * smoothstep(0.06, 0.2, out_from) * around), 1.0 / 1.5));
    const vec3 to_bulb = kBulb - in_object_position;
    const float miss = length(to_bulb - dot(to_bulb, inward) * inward); // how far off the bulb this look passes, metres
    const float light = (1.0 + kSwell * sin(pc.frame.time.x * kSwellRate + pc.params.y)) * (1.0 + pc.params.x);
    const vec3 deep = in_color.rgb * in_color.rgb;
    const vec3 bulb = light * (0.22 * deep + 0.75 * in_color.rgb * exp(-miss * miss / 0.012) +
                               vec3(7.0, 1.5, 1.1) * exp(-miss * miss / 0.0016));

    const vec3 t = normalize(cross(n, abs(n.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    const Conductor surface = Conductor(vec3(0.04), vec3(1.0), kSurfaceRoughness, 0.0);
    const vec3 sun = brdf_directional_conductor(surface, n, t, v, l, kSunSinRadius) * sun_light(in_world_position, n, l);
    const float mips = float(textureQueryLevels(specular_cube));
    const vec3 mirrored = textureLod(specular_cube, reflect(-v, n), kSurfaceRoughness * (mips - 1.0)).rgb;
    // Of the sky only its light, not its blue, which on red glass looks purple.
    const vec3 sky = vec3(0.7 * dot(mirrored, vec3(0.2126, 0.7152, 0.0722)));
    const vec2 ab = textureLod(brdf_lut, vec2(max(facing, 1e-4), kSurfaceRoughness), 0.0).rg;
    // And the daylight that falls on the glass itself.
    const vec3 day = in_color.rgb * 0.05 * textureLod(irradiance_cube, n, 0.0).rgb;
    out_color = vec4(bulb + sun + ((0.04 * ab.x + ab.y) * sky + day) * screen_ambient(), 1.0);
}
