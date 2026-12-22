// Cloth rippling in the wind (MeshDraw::ripple): bends a mesh in its own space. The cloth hangs from the Y axis along +X
// in the XY plane; waves run along it from that edge, which stays put, and grow towards the free end. Every pass that
// draws the mesh (mesh_vertex.glsl, shadow.vert, motion.vert) bends it here, so its shadow and motion vectors match.

const float kRippleWaves = 9.0; // radians per metre: a wave is about 0.7 m long
const float kRippleSlant = 1.6; // radians per metre down the cloth, so the crests lean
const float kRippleLift = 0.5;  // the part of the bend that also goes up and down: the edges wave seen from the front

// The draw's strength, from the half float in the low 16 bits (kiln::pack_ripple()): metres of bend per metre from the
// pole; 0 for a rigid mesh.
float unpack_ripple(uint packed)
{
    return unpackHalf2x16(packed).x;
}

// Where a wave is at `position`, in radians. `clock` is FrameData::time.y or, for the previous frame, .z. Cloths at
// different places don't ripple in step.
float ripple_angle(vec3 position, vec3 origin, float clock)
{
    return (kRippleWaves * position.x) - (kRippleSlant * position.y) + dot(origin, vec3(1.7, 0.0, 2.3)) - clock;
}

vec3 ripple_position(vec3 position, float ripple, vec3 origin, float clock)
{
    if (ripple == 0.0) {
        return position;
    }
    // A second, shorter wave at twice the pace keeps it from looking like a plain sine.
    const float angle = ripple_angle(position, origin, clock);
    const float reach = ripple * position.x;
    return position + vec3(0.0, kRippleLift * reach * cos(angle), reach * (sin(angle) + (0.3 * sin(2.0 * angle))));
}

// The normal after the bend towards Z (the lift within the cloth's plane barely turns it).
vec3 ripple_normal(vec3 normal, vec3 position, float ripple, vec3 origin, float clock)
{
    if (ripple == 0.0) {
        return normal;
    }
    const float angle = ripple_angle(position, origin, clock);
    const float wave = sin(angle) + (0.3 * sin(2.0 * angle));
    const float turn = ripple * position.x * (cos(angle) + (0.6 * cos(2.0 * angle)));
    const vec2 slope = vec2((ripple * wave) + (kRippleWaves * turn), -kRippleSlant * turn);
    return vec3(normal.xy - (slope * normal.z), normal.z);
}
