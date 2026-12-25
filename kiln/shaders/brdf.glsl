// Physically based BRDF for opaque surfaces (HANDBOOK A-037): Cook-Torrance specular with the GGX (Trowbridge-Reitz)
// distribution, height-correlated Smith visibility and Schlick Fresnel, plus Lambert diffuse. Metallic/roughness
// parameterization: perceptual roughness is squared into GGX alpha; dielectrics reflect 4% at normal incidence.
// An optional clear coat (varnish, lacquer) adds a second, dielectric GGX lobe on top whose Fresnel takes its share
// of the light from the base layer (Filament's clear-coat model; HANDBOOK A-042).
// Conductors (metals with measured color, brushed or turned) have their own model: anisotropic GGX with the matching
// anisotropic Smith visibility, and the F82-tint Fresnel (Hoffman 2019), which bends Schlick's curve near grazing
// towards a metal's measured reflectance at 82°, so its edge highlights get their real color (HANDBOOK A-053).
// Mirrored on the CPU by the self tests (brdf_reference() in src/render/tests/references.cpp): keep both in sync.

const float kPi = 3.14159265;
const float kDielectricF0 = 0.04;
// Perceptual roughness floor: alpha = 0.045² ≈ 0.002 keeps D's peak (1 / (pi alpha²)) finite in fp32.
const float kMinRoughness = 0.045;

// GGX normal distribution function.
float d_ggx(float n_dot_h, float alpha)
{
    const float a2 = alpha * alpha;
    const float d = n_dot_h * n_dot_h * (a2 - 1.0) + 1.0;
    return a2 / (kPi * d * d);
}

// Height-correlated Smith masking-shadowing, folded with the 1 / (4 n·l n·v) of the microfacet BRDF (Heitz 2014).
float v_smith_ggx_correlated(float n_dot_v, float n_dot_l, float alpha)
{
    const float a2 = alpha * alpha;
    const float view = n_dot_l * sqrt(n_dot_v * n_dot_v * (1.0 - a2) + a2);
    const float light = n_dot_v * sqrt(n_dot_l * n_dot_l * (1.0 - a2) + a2);
    return 0.5 / (view + light);
}

// Exact Fresnel reflectance of unpolarized light from air into a dielectric of index `ior` (Walter et al. 2007), at
// incidence cosine `cos_i`. Unlike Schlick's approximation it vanishes for ior 1 at every angle; 0.04 at normal
// incidence for ior 1.5.
float fresnel_dielectric(float cos_i, float ior)
{
    const float g2 = ior * ior - 1.0 + cos_i * cos_i;
    if (g2 < 0.0) {
        return 1.0; // total internal reflection (only for ior < 1)
    }
    const float g = sqrt(g2);
    const float a = (g - cos_i) / (g + cos_i);
    const float b = (cos_i * (g + cos_i) - 1.0) / (cos_i * (g - cos_i) + 1.0);
    return 0.5 * a * a * (1.0 + b * b);
}

vec3 f_schlick(vec3 f0, float v_dot_h)
{
    const float f = pow(1.0 - v_dot_h, 5.0);
    return f0 + (1.0 - f0) * f;
}

struct Material {
    vec3 albedo;     // linear base color
    float roughness; // perceptual, 0..1
    float metallic;  // 0..1
};

// Reflected radiance per unit irradiance from a directional light (the BRDF times n·l), for unit vectors n, v, l.
// `min_alpha` widens the specular lobe for lights with an angular size (a sun disk can't make a highlight narrower
// than itself); pass 0 for none.
vec3 brdf_directional(Material m, vec3 n, vec3 v, vec3 l, float min_alpha)
{
    const float n_dot_l = dot(n, l);
    if (n_dot_l <= 0.0) {
        return vec3(0.0);
    }
    // n·v can be slightly negative for visible pixels (interpolated normals at silhouettes); clamp, don't cut.
    const float n_dot_v = max(dot(n, v), 1e-4);
    const vec3 h = normalize(l + v);
    const float n_dot_h = max(dot(n, h), 0.0);
    const float v_dot_h = max(dot(v, h), 0.0);

    const float roughness = clamp(m.roughness, kMinRoughness, 1.0);
    const float alpha = max(roughness * roughness, min_alpha);
    const vec3 f0 = mix(vec3(kDielectricF0), m.albedo, m.metallic);
    const vec3 specular =
        d_ggx(n_dot_h, alpha) * v_smith_ggx_correlated(n_dot_v, n_dot_l, alpha) * f_schlick(f0, v_dot_h);
    const vec3 diffuse = m.albedo * (1.0 - m.metallic) / kPi;
    return (diffuse + specular) * n_dot_l;
}

// A clear dielectric layer (F0 = 0.04) over the base material: `strength` 0..1 scales its Fresnel (0 = no coat),
// `roughness` is perceptual, like Material::roughness.
struct ClearCoat {
    float strength;
    float roughness;
};

// brdf_directional() under a clear coat: the coat reflects F_c = strength * F_schlick(0.04, v·h) of the light through
// its own GGX lobe, and the base layer gets the remaining 1 - F_c. Equals brdf_directional() for strength 0.
vec3 brdf_directional_coated(Material m, ClearCoat coat, vec3 n, vec3 v, vec3 l, float min_alpha)
{
    const vec3 base = brdf_directional(m, n, v, l, min_alpha);
    const float n_dot_l = dot(n, l);
    if (coat.strength <= 0.0 || n_dot_l <= 0.0) {
        return base;
    }
    const float n_dot_v = max(dot(n, v), 1e-4);
    const vec3 h = normalize(l + v);
    const float n_dot_h = max(dot(n, h), 0.0);
    const float v_dot_h = max(dot(v, h), 0.0);
    const float roughness = clamp(coat.roughness, kMinRoughness, 1.0);
    const float alpha = max(roughness * roughness, min_alpha);
    const float fresnel = coat.strength * f_schlick(vec3(kDielectricF0), v_dot_h).x;
    const float specular = d_ggx(n_dot_h, alpha) * v_smith_ggx_correlated(n_dot_v, n_dot_l, alpha) * fresnel;
    return base * (1.0 - fresnel) + specular * n_dot_l;
}

// ---- Conductors ----------------------------------------------------------------------------------------------------

// The cosine at which F82's tint is specified (82°; Hoffman's μ̄ = 1/7, where Schlick's error is largest).
const float kF82Cosine = 1.0 / 7.0;

// F82-tint Fresnel (Hoffman 2019, "Generalization of Adobe's Fresnel Model"): Schlick's curve minus a term
// a μ (1 - μ)^6 that vanishes at normal incidence and at grazing, scaled so that at μ̄ = 1/7 the reflectance is `tint`
// × Schlick's. tint = 1 is plain Schlick.
vec3 f82_factor(vec3 f0, vec3 tint)
{
    const float m = 1.0 - kF82Cosine;
    const vec3 schlick = f0 + (1.0 - f0) * pow(m, 5.0);
    return schlick * (1.0 - tint) / (kF82Cosine * pow(m, 6.0));
}

vec3 f_schlick_f82(vec3 f0, vec3 a, float v_dot_h)
{
    const float m = 1.0 - v_dot_h;
    return f_schlick(f0, v_dot_h) - a * v_dot_h * pow(m, 6.0);
}

// Anisotropic GGX: roughness `at` along the tangent t, `ab` along the bitangent b (Burley 2012).
float d_ggx_anisotropic(float n_dot_h, float t_dot_h, float b_dot_h, float at, float ab)
{
    const vec3 d = vec3(ab * t_dot_h, at * b_dot_h, at * ab * n_dot_h);
    const float d2 = dot(d, d);
    const float w = at * ab / d2;
    return at * ab * w * w / kPi;
}

// Height-correlated anisotropic Smith, folded with 1 / (4 n·l n·v) like v_smith_ggx_correlated() (Heitz 2014).
float v_smith_ggx_correlated_anisotropic(vec3 tbn_v, vec3 tbn_l, float at, float ab)
{
    const float view = tbn_l.z * length(vec3(at * tbn_v.x, ab * tbn_v.y, tbn_v.z));
    const float light = tbn_v.z * length(vec3(at * tbn_l.x, ab * tbn_l.y, tbn_l.z));
    return 0.5 / (view + light);
}

// A metal: no diffuse. `anisotropy` in -1..1 stretches the roughness along the tangent (> 0) or the bitangent (< 0):
// at = α (1 + anisotropy), ab = α (1 - anisotropy) (Kulla and Conty 2017), each at least kMinRoughness². The tangent
// frame is passed to the shading functions.
struct Conductor {
    vec3 f0;          // reflectance at normal incidence (linear)
    vec3 f82_tint;    // reflectance at 82° over Schlick's (1: plain Schlick)
    float roughness;  // perceptual, 0..1
    float anisotropy; // -1..1
};

// The GGX alphas of a conductor along its tangent and bitangent, widened to at least `min_alpha`.
vec2 conductor_alphas(Conductor m, float min_alpha)
{
    const float roughness = clamp(m.roughness, kMinRoughness, 1.0);
    const float alpha = roughness * roughness;
    const float anisotropy = clamp(m.anisotropy, -1.0, 1.0);
    const float floor_alpha = max(kMinRoughness * kMinRoughness, min_alpha);
    return max(alpha * vec2(1.0 + anisotropy, 1.0 - anisotropy), vec2(floor_alpha));
}

// brdf_directional() for a conductor, with unit tangent `t` perpendicular to `n` (the bitangent is cross(n, t)).
vec3 brdf_directional_conductor(Conductor m, vec3 n, vec3 t, vec3 v, vec3 l, float min_alpha)
{
    const float n_dot_l = dot(n, l);
    if (n_dot_l <= 0.0) {
        return vec3(0.0);
    }
    const vec3 b = cross(n, t);
    const vec3 h = normalize(l + v);
    const vec3 tbn_v = vec3(dot(t, v), dot(b, v), max(dot(n, v), 1e-4));
    const vec3 tbn_l = vec3(dot(t, l), dot(b, l), n_dot_l);
    const float v_dot_h = max(dot(v, h), 0.0);
    const vec2 alphas = conductor_alphas(m, min_alpha);
    const float d = d_ggx_anisotropic(max(dot(n, h), 0.0), dot(t, h), dot(b, h), alphas.x, alphas.y);
    const float visibility = v_smith_ggx_correlated_anisotropic(tbn_v, tbn_l, alphas.x, alphas.y);
    return d * visibility * f_schlick_f82(m.f0, f82_factor(m.f0, m.f82_tint), v_dot_h) * n_dot_l;
}
