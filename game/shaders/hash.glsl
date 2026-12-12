// Integer hashing for Taw's procedural shaders (wood, glass, metal). Mirrored on the CPU by game/src/hash.hpp: the
// marble's look is decoded from its seed on both sides, so keep the two bit-identical.

// lowbias32 (Wellons): a well-mixed 32-bit hash.
uint hash(uint x)
{
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

// 0..1 (24 bits, exact in a float) from a seed and a stream index.
float hash01(uint seed, uint stream)
{
    return float(hash(seed ^ (stream * 0x9e3779b9u)) >> 8u) * (1.0 / 16777216.0);
}
