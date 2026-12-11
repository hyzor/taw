#version 460
#extension GL_GOOGLE_include_directive : require

// The glass marble's sun transmittance shader (HANDBOOK A-044, G-007): drawn from the sun into Kiln's sun
// transmittance map, it marches the straight sun ray through the ball (the same interior as glass.frag, from the seed
// in pc.params) and writes the light its swirl lets through: colored vanes pass their own color, the milky core
// scatters light away. The glass tint isn't included: Kiln's sun occluder applies it. Kiln reads the map where the
// light entered the ball, so the swirl shows inside the focused spot of the marble's shadow, as a lens would project it.

#include "frame_data.glsl"
#include "mesh_push.glsl"
#include "hash.glsl"
#include "marble_look.glsl"

layout(location = 0) in vec3 in_world_position;

layout(location = 0) out vec4 out_transmittance;

const int kSteps = 48; // as glass.frag: about a vane's thickness per step across the diameter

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
    const vec3 step_object = to_object * (-l * (2.0 * half_chord / float(kSteps)));
    const float step_length = 2.0 * half_chord / (float(kSteps) * radius); // object units

    vec3 transmittance = vec3(1.0);
    for (int i = 0; i < kSteps; ++i) {
        const vec3 q = start + step_object * (float(i) + 0.5);
        const MarbleInterior s = marble_interior(look, q);
        for (uint ribbon = 0u; s.extent > 0.0 && ribbon < look.ribbons; ++ribbon) {
            const float alpha = 1.0 - exp(-vane_density(look, s, q, ribbon) * step_length * strength);
            transmittance *= 1.0 - alpha * (1.0 - ribbon_color(look, ribbon)); // colored glass passes its color
        }
        transmittance *= exp(-core_density(look, s) * step_length * strength);
    }
    out_transmittance = vec4(transmittance, 1.0);
}
