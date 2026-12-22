#version 460
#extension GL_GOOGLE_include_directive : require

// The glass marble's sun transmittance shader (HANDBOOK A-044, G-007): drawn from the sun into Kiln's sun
// transmittance map, it follows the straight sun ray through the ball (the same interior as glass.frag, from the seed
// in pc.params) and writes the light its swirl lets through: the ribbons, core and threads pass
// their own color. The glass tint isn't included: Kiln's sun occluder applies it. Kiln reads the map where the
// light entered the ball, so the swirl's colors travel with the light into the caustic of the marble's shadow.

#include "frame_data.glsl"
#include "mesh_push.glsl"
#include "hash.glsl"
#include "marble_look.glsl"

layout(location = 0) in vec3 in_world_position;

layout(location = 0) out vec4 out_transmittance;

vec3 g_transmittance;
float g_strength;

float marble_hit(float t, vec3 normal, vec3 color, float alpha)
{
    g_transmittance *= 1.0 - alpha * g_strength * (1.0 - color); // colored glass passes its color
    return max(g_transmittance.r, max(g_transmittance.g, g_transmittance.b));
}

void main()
{
    const vec3 l = pc.frame.sun_direction.xyz;
    const vec3 centre = pc.model[3].xyz;
    const float radius = length(pc.model[0].xyz);
    const vec3 offset = in_world_position - centre;
    const vec3 lateral = offset - dot(offset, l) * l;
    const float lateral2 = dot(lateral, lateral);
    // Only the sun-facing half writes, so each texel is filtered once (Kiln draws this without culling).
    if (dot(offset, l) < 0.0 || lateral2 >= radius * radius) {
        discard;
    }
    const float strength = clamp(pc.params.z, 0.0, 1.0);
    if (strength <= 0.0) {
        out_transmittance = vec4(1.0);
        return;
    }
    const MarbleLook look = marble_look(uint(max(pc.params.x, 0.0)));

    // From where the sun ray enters the analytic sphere, straight across it (refraction left out: an approximation).
    const float half_chord = sqrt(radius * radius - lateral2);
    const vec3 entry = centre + lateral + l * half_chord;
    const mat3 to_object = transpose(mat3(pc.model)) / (radius * radius); // inverse of rotation × uniform scale
    const vec3 start = to_object * (entry - centre);
    const float footprint = max(length(fwidth(in_world_position)) / radius, 1e-3); // a shadow map texel

    g_transmittance = vec3(1.0);
    g_strength = strength;
    trace_marble(look, start, normalize(to_object * -l), footprint);
    out_transmittance = vec4(g_transmittance, 1.0);
}
