#version 460
#extension GL_EXT_samplerless_texture_functions : require

// Tonemap pass: reads the linear Rec.709 HDR target and writes the sRGB swapchain with AgX and a mild
// "punchy" look: AgX's base look is deliberately flat, made to be graded afterwards.
// The HDR target and the swapchain have the same size, so texels are fetched 1:1 without a sampler.
//
// AgX after Troy Sobotka's design, using the polynomial fit and matrices of Benjamin Wrensch's minimal
// implementation (https://iolite-engine.com/blog_posts/minimal_agx_implementation). HANDBOOK A-031.

layout(set = 0, binding = 0) uniform texture2D hdr_image;

layout(location = 0) out vec4 out_color;

layout(push_constant) uniform PushConstants {
    float exposure; // linear multiplier applied before tonemapping
} pc;

// Sigmoid "base contrast" curve, fitted to AgX's default look (input and output in [0, 1]).
vec3 agx_contrast(vec3 x)
{
    const vec3 x2 = x * x;
    const vec3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

// The look (an ASC CDL: power, then saturation about the luma), applied to AgX's display-encoded result. Between the
// base look (1, 1) and AgX's own "punchy" (1.35, 1.4): deeper mid-tones and richer colour, whites stay white.
const float kLookPower = 1.15;
const float kLookSaturation = 1.3;

vec3 agx_look(vec3 color)
{
    color = pow(max(color, vec3(0.0)), vec3(kLookPower));
    const float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    return luma + kLookSaturation * (color - luma);
}

vec3 agx(vec3 color)
{
    // Rec.709 → AgX "inset" space: desaturates highlights before the curve, so bright colors move towards white.
    const mat3 inset = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051,
                            0.0784335999999992, 0.878468636469772, 0.0784336,
                            0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    // Log2 encoding over 16.5 stops around middle grey (0.18).
    const float min_ev = -12.47393;
    const float max_ev = 4.026069;

    color = inset * color;
    color = clamp(log2(max(color, vec3(1e-10))), min_ev, max_ev); // max(): log2 of 0 or negatives is undefined
    color = (color - min_ev) / (max_ev - min_ev);
    return agx_look(agx_contrast(color));
}

// Back from AgX space to display-encoded Rec.709, then to linear for the sRGB swapchain (which re-encodes).
vec3 agx_to_display_linear(vec3 color)
{
    const mat3 outset = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438,
                             -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
                             -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    color = outset * color;
    return pow(max(color, vec3(0.0)), vec3(2.2));
}

void main()
{
    const vec3 hdr = texelFetch(hdr_image, ivec2(gl_FragCoord.xy), 0).rgb * pc.exposure;
    out_color = vec4(agx_to_display_linear(agx(hdr)), 1.0);
}
