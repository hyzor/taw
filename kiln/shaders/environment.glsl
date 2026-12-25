// The procedural environment (linear HDR radiance by direction), rendered once into the environment cube map
// (env.comp): the sky gradient (sky.glsl) plus a few soft, bright rectangular "workshop" panels (softboxes and a
// window) that give glossy surfaces something to reflect. The sun is not part of it: it is the analytic
// directional light (HANDBOOK A-038). Mirrored on the CPU by the self tests (environment_reference() in
// src/render/tests/references.cpp): keep the panels in sync.

#include "sky.glsl"

struct Panel {
    vec3 centre;     // direction towards the panel's centre (normalized where used)
    vec3 up_hint;    // roughly the panel's "up" in the world; must not be parallel to centre
    vec2 half_size;  // half extents on the plane at distance 1 along centre (tan of the angular half sizes)
    float softness;  // edge falloff width, same units as half_size
    vec3 radiance;   // linear HDR
};

const int kPanelCount = 3;
const Panel kPanels[kPanelCount] = Panel[](
    // Large softbox overhead, slightly behind the default view: the main reflection on tops of shiny objects.
    Panel(vec3(0.15, 1.0, 0.35), vec3(0.0, 0.0, -1.0), vec2(0.55, 0.35), 0.12, vec3(3.2, 3.1, 2.9)),
    // Tall window to the left (-X), cool daylight.
    Panel(vec3(-1.0, 0.3, -0.25), vec3(0.0, 1.0, 0.0), vec2(0.30, 0.45), 0.06, vec3(2.0, 2.3, 2.8)),
    // Small warm strip light low to the front right.
    Panel(vec3(0.8, 0.12, -1.0), vec3(0.0, 1.0, 0.0), vec2(0.30, 0.06), 0.04, vec3(3.5, 2.6, 1.6))
);

// Coverage (0..1) of panel `p` along unit direction `dir`: a gnomonic projection onto the panel's plane, with
// smooth edges.
float panel_coverage(Panel p, vec3 dir)
{
    const vec3 c = normalize(p.centre);
    const float along = dot(dir, c);
    if (along <= 0.0) {
        return 0.0;
    }
    const vec3 right = normalize(cross(p.up_hint, c));
    const vec3 up = cross(c, right);
    const vec2 q = abs(vec2(dot(dir, right), dot(dir, up)) / along);
    const vec2 inside = 1.0 - smoothstep(p.half_size - p.softness, p.half_size, q);
    return inside.x * inside.y;
}

// Environment radiance along unit direction `dir`, without the sun.
vec3 environment_radiance(vec3 dir)
{
    vec3 radiance = sky_radiance(dir);
    for (int i = 0; i < kPanelCount; ++i) {
        radiance = mix(radiance, kPanels[i].radiance, panel_coverage(kPanels[i], dir));
    }
    return radiance;
}
