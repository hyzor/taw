#include "metal.hpp"

#include <complex>

namespace taw {
namespace {

// Fresnel equations with a complex index (air outside): the s and p reflectances, averaged.
float reflectance(float n, float k, float cos_i)
{
    using Complex = std::complex<double>;
    const auto c = static_cast<double>(cos_i);
    const Complex eta{static_cast<double>(n), static_cast<double>(k)};
    const Complex cos_t = std::sqrt(1.0 - ((1.0 - (c * c)) / (eta * eta)));
    const Complex rs = (c - (eta * cos_t)) / (c + (eta * cos_t));
    const Complex rp = ((eta * c) - cos_t) / ((eta * c) + cos_t);
    return static_cast<float>((std::norm(rs) + std::norm(rp)) * 0.5);
}

} // namespace

glm::vec3 conductor_reflectance(const ComplexIor& ior, float cos_i) noexcept
{
    return {reflectance(ior.n.r, ior.k.r, cos_i), reflectance(ior.n.g, ior.k.g, cos_i),
            reflectance(ior.n.b, ior.k.b, cos_i)};
}

MetalFresnel metal_fresnel_from_ior(const ComplexIor& ior) noexcept
{
    constexpr float kF82Cosine = 1.0f / 7.0f;
    const glm::vec3 f0 = conductor_reflectance(ior, 1.0f);
    const float m = 1.0f - kF82Cosine;
    const glm::vec3 schlick = f0 + ((1.0f - f0) * (m * m * m * m * m));
    return {.f0 = f0, .f82_tint = conductor_reflectance(ior, kF82Cosine) / schlick};
}

} // namespace taw
