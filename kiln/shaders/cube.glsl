// Cube map texel directions, following the Vulkan spec's face selection table (16.5.4, "Cube Map Face
// Selection"): layer 0..5 = +X, -X, +Y, -Y, +Z, -Z; `st` in [-1, 1] with s along the texel x axis and t along y.
// Mirrored on the CPU by the self tests (cube_direction_reference() in src/render/tests/environment.cpp).

// Unnormalized direction through point `st` of cube face `face`.
vec3 cube_direction(uint face, vec2 st)
{
    switch (face) {
    case 0u: return vec3(1.0, -st.y, -st.x);
    case 1u: return vec3(-1.0, -st.y, st.x);
    case 2u: return vec3(st.x, 1.0, st.y);
    case 3u: return vec3(st.x, -1.0, -st.y);
    case 4u: return vec3(st.x, -st.y, 1.0);
    default: return vec3(-st.x, -st.y, -1.0);
    }
}
