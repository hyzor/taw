#pragma once

// The sRGB transfer curve for 8-bit images handled on the CPU: averaging pixels is only right in linear light.

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace kiln {

[[nodiscard]] inline float srgb_to_linear(float value) noexcept
{
    return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

[[nodiscard]] inline std::byte linear_to_srgb8(float value) noexcept
{
    const float encoded = value <= 0.0031308f ? value * 12.92f : (1.055f * std::pow(value, 1.0f / 2.4f)) - 0.055f;
    return static_cast<std::byte>(std::lround(std::clamp(encoded, 0.0f, 1.0f) * 255.0f));
}

} // namespace kiln
