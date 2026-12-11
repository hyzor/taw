#pragma once

// Integer hashing for Taw's procedural content, bit-identical to game/shaders/hash.glsl: the marble's look is decoded
// from its seed on the CPU (logs, tests) and in glass.frag, so keep the two in sync.

#include <cstdint>

namespace taw {

// lowbias32 (Wellons): a well-mixed 32-bit hash.
[[nodiscard]] constexpr std::uint32_t hash32(std::uint32_t x) noexcept
{
    x ^= x >> 16U;
    x *= 0x7feb352dU;
    x ^= x >> 15U;
    x *= 0x846ca68bU;
    x ^= x >> 16U;
    return x;
}

// 0..1 (24 bits, exact in a float) from a seed and a stream index.
[[nodiscard]] constexpr float hash01(std::uint32_t seed, std::uint32_t stream) noexcept
{
    return static_cast<float>(hash32(seed ^ (stream * 0x9e3779b9U)) >> 8U) * (1.0f / 16777216.0f);
}

// GLSL's mix(): x (1 - a) + y a, in the same order, so CPU and GPU decode the same values.
[[nodiscard]] constexpr float glsl_mix(float x, float y, float a) noexcept
{
    return (x * (1.0f - a)) + (y * a);
}

} // namespace taw
