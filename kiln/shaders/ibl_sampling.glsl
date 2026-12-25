// Monte Carlo helpers for generating the image-based lighting maps (HANDBOOK A-039): the Hammersley sequence,
// cosine and GGX importance sampling, a tangent frame, and the mip level for filtered importance sampling.
// Mirrored on the CPU by the self tests (src/render/tests/references.cpp: hammersley_reference() and friends): keep both in sync.

const float kIblPi = 3.14159265;

// Point `i` of an `count`-point Hammersley set in [0, 1)²: (i / count, base-2 radical inverse of i).
vec2 hammersley(uint i, uint count)
{
    return vec2(float(i) / float(count), float(bitfieldReverse(i)) * 2.3283064365386963e-10);
}

// Orthonormal basis around unit `n` (Duff et al. 2017, branchless apart from the sign): t, b, n right-handed.
mat3 tangent_frame(vec3 n)
{
    const float s = n.z >= 0.0 ? 1.0 : -1.0;
    const float a = -1.0 / (s + n.z);
    const float b = n.x * n.y * a;
    const vec3 t = vec3(1.0 + s * n.x * n.x * a, s * b, -s * n.x);
    const vec3 bt = vec3(b, s + n.y * n.y * a, -n.y);
    return mat3(t, bt, n);
}

// Cosine-weighted direction around +Z (pdf = cos(theta) / pi).
vec3 sample_cosine(vec2 xi)
{
    const float phi = 2.0 * kIblPi * xi.x;
    const float r = sqrt(xi.y);
    return vec3(r * cos(phi), r * sin(phi), sqrt(max(1.0 - xi.y, 0.0)));
}

// GGX-distributed half vector around +Z (pdf over half vectors = D(h) cos(theta_h)).
vec3 sample_ggx(vec2 xi, float alpha)
{
    const float phi = 2.0 * kIblPi * xi.x;
    const float cos_theta = sqrt((1.0 - xi.y) / (1.0 + (alpha * alpha - 1.0) * xi.y));
    const float sin_theta = sqrt(max(1.0 - cos_theta * cos_theta, 0.0));
    return vec3(sin_theta * cos(phi), sin_theta * sin(phi), cos_theta);
}

// Filtered importance sampling (Krivanek and Colbert 2008): the environment mip whose texels cover the solid angle
// one of `count` samples with density `pdf` stands for, plus `bias` levels. `size` is the environment's mip 0 side.
float sample_lod(float pdf, uint count, float size, float bias)
{
    const float sample_solid_angle = 1.0 / (float(count) * pdf + 1e-6);
    const float texel_solid_angle = 4.0 * kIblPi / (6.0 * size * size);
    return max(0.5 * log2(sample_solid_angle / texel_solid_angle) + bias, 0.0);
}
