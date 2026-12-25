// Procedural noise for Kiln shaders: 3D value noise on an integer-hash lattice, and fractal sums of it (fbm).
// Names carry a lattice_ prefix so they never clash with a game's own noise helpers (Taw's game/shaders/noise.glsl).
// Integer hashing (not sin-based hashes) gives the same lattice values on every GPU and on the CPU, so the self
// tests can mirror it: keep in sync with the lattice_*_reference() functions in src/render/tests/sky.cpp.

// PCG3D (Jarzynski & Olano, "Hash Functions for GPU Rendering", JCGT 2020): a well-mixed hash of a 3D lattice point.
uvec3 lattice_hash(uvec3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

// Lattice value in [0, 1): the top 24 bits, exact in a float.
float lattice_value(ivec3 cell)
{
    return float(lattice_hash(uvec3(cell)).x >> 8u) * (1.0 / 16777216.0);
}

// Trilinear interpolation of the lattice values with a smoothstep fade: continuous, in [0, 1).
float lattice_noise(vec3 p)
{
    const vec3 cell = floor(p);
    const ivec3 i = ivec3(cell);
    const vec3 f = p - cell;
    const vec3 u = f * f * (3.0 - 2.0 * f);
    const float x00 = mix(lattice_value(i), lattice_value(i + ivec3(1, 0, 0)), u.x);
    const float x10 = mix(lattice_value(i + ivec3(0, 1, 0)), lattice_value(i + ivec3(1, 1, 0)), u.x);
    const float x01 = mix(lattice_value(i + ivec3(0, 0, 1)), lattice_value(i + ivec3(1, 0, 1)), u.x);
    const float x11 = mix(lattice_value(i + ivec3(0, 1, 1)), lattice_value(i + ivec3(1, 1, 1)), u.x);
    return mix(mix(x00, x10, u.y), mix(x01, x11, u.y), u.z);
}

// The same on the lattice plane z = 0: half the hashes, for patterns that live on a plane.
float lattice_noise2(vec2 p)
{
    const vec2 cell = floor(p);
    const ivec2 i = ivec2(cell);
    const vec2 f = p - cell;
    const vec2 u = f * f * (3.0 - 2.0 * f);
    const float y0 = mix(lattice_value(ivec3(i, 0)), lattice_value(ivec3(i + ivec2(1, 0), 0)), u.x);
    const float y1 = mix(lattice_value(ivec3(i + ivec2(0, 1), 0)), lattice_value(ivec3(i + ivec2(1, 1), 0)), u.x);
    return mix(y0, y1, u.y);
}

// `octaves` octaves of value noise, each at twice the frequency and half the weight of the previous, normalized to
// [0, 1). Successive octaves are offset so their lattices don't align at the origin.
float lattice_fbm(vec3 p, int octaves)
{
    float sum = 0.0;
    float weight = 0.5;
    float total = 0.0;
    for (int o = 0; o < octaves; ++o) {
        sum += weight * lattice_noise(p);
        total += weight;
        p = p * 2.0 + vec3(17.3, 31.7, 11.1);
        weight *= 0.5;
    }
    return sum / total;
}
