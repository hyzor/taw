#version 460
#extension GL_GOOGLE_include_directive : require

// Kiln's own UI batch, one pipeline for every kind of quad (in_kind.x, kiln/src/ui/ui.cpp): glyphs (coverage from the
// R8 font atlas), solid rectangles, and plates: a rounded slab in a bevelled frame with a soft shadow, all from one
// signed distance; and icons and pictures, from mipmapped texture arrays.
// Output is premultiplied linear RGBA for the overlay stage's blend into
// the sRGB swapchain image.

#include "lattice_noise.glsl"

layout(set = 0, binding = 0) uniform sampler2D atlas;
layout(set = 0, binding = 1) uniform sampler2DArray icons; // premultiplied, one icon a layer
layout(set = 0, binding = 2) uniform sampler2DArray pictures; // likewise
layout(set = 0, binding = 3) uniform sampler2DArray extra_picture; // a single one, replaced while running

layout(location = 0) in vec2 in_uv;                // glyphs: atlas coordinates; plates: units from the plate's centre
layout(location = 1) in vec4 in_color;             // plates: the fill
layout(location = 2) flat in vec4 in_frame_color;  // plates: the frame; relief letters: the rim
layout(location = 3) flat in vec4 in_shape;        // plates: half width, half height, corner radius, frame width (units); pictures: the same
layout(location = 4) flat in vec4 in_kind;         // the kind, then: plates: the shadow's reach (units), mottle, grain;
                                               // icons, pictures: the layer; relief letters: pixels per unit, -, grain
layout(location = 0) out vec4 out_color;

const float kKindGlyph = 0.0;
const float kKindSolid = 1.0;
const float kKindPlate = 2.0;
const float kKindIcon = 3.0;
const float kKindImage = 5.0;
const float kKindExtraImage = 6.0;

const vec2 kLight = vec2(-0.45, -0.89); // towards the light, y down: from above, a little left, like the sun's key

// Signed distance to a rounded rectangle, negative inside.
float rounded_box(vec2 p, vec2 half_size, float radius)
{
    const vec2 q = abs(p) - half_size + radius;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

// The outward direction of the nearest edge: the distance's gradient.
vec2 edge_normal(vec2 p, vec2 half_size, float radius)
{
    const vec2 q = abs(p) - half_size + radius;
    const vec2 s = vec2(p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0);
    if (q.x > 0.0 && q.y > 0.0) {
        return s * normalize(q);
    }
    return q.x > q.y ? vec2(s.x, 0.0) : vec2(0.0, s.y);
}

// The fill's mottle (what to multiply its colour by), as in split stone: broad cloudy patches, a fine grit, and faint
// cleft lines running slightly off level.
float mottle(vec2 p)
{
    const float clouds = lattice_fbm(vec3(p * vec2(0.012, 0.022), 3.0), 3);
    const float grit = lattice_noise(vec3(p * 0.45, 11.0));
    const float cleft_height = lattice_fbm(vec3(p.x * 0.006, (p.y + (p.x * 0.08)) * 0.05, 21.0), 2);
    const float cleft = 1.0 - smoothstep(0.0, 0.03, abs(fract(cleft_height * 5.0) - 0.5));
    return 0.35 + (1.15 * clouds) + (0.22 * grit) + (0.30 * cleft);
}

// The frame's grain (likewise): fibres along each side, as in wood; the sides meet in mitres, as a joiner would cut them.
float frame_grain(vec2 p, vec2 half_size)
{
    const vec2 q = abs(p) - half_size;
    const bool upright = q.x > q.y;
    const float along = upright ? p.y + half_size.y : p.x + half_size.x; // from the top-left, as the mottle's
    const float across = max(q.x, q.y);
    const float side = upright ? (p.x < 0.0 ? 1.0 : 2.0) : (p.y < 0.0 ? 3.0 : 4.0);
    const float grain = lattice_fbm(vec3(along * 0.018, across * 0.38, side * 17.0), 3);
    const float pores = lattice_noise(vec3(along * 0.09, across * 0.9, side * 31.0));
    return 0.45 + (0.95 * grain) + (0.18 * pores);
}

vec4 plate(vec2 p, vec2 pixel)
{
    const vec2 half_size = in_shape.xy;
    const float radius = in_shape.z;
    const float frame = in_shape.w;
    const float reach = in_kind.y;
    const float aa = max(pixel.x, pixel.y);
    const float d = rounded_box(p, half_size, radius);
    const float inside = clamp(0.5 - (d / aa), 0.0, 1.0);

    // The shadow falls below the plate, soft over its reach.
    float shadow = 0.0;
    if (reach > 0.0) {
        const float ds = rounded_box(p - vec2(0.0, reach * 0.3), half_size, radius);
        const float s = 1.0 - smoothstep(-reach * 0.6, reach * 0.7, ds);
        shadow = 0.55 * s * s * in_color.a; // fades with the plate
    }

    if (inside == 0.0) {
        return vec4(0.0, 0.0, 0.0, shadow); // most of the quad's margin: no material to work out
    }

    // The mottle is anchored to the top-left corner, so it stays put when the plate grows with its text.
    const vec2 mottle_p = p + half_size;
    const float on_frame = frame > 0.0 ? clamp(0.5 + ((d + frame) / aa), 0.0, 1.0) : 0.0;
    vec3 face = in_color.rgb;
    if (on_frame < 1.0 && in_kind.z > 0.0) {
        face *= mix(1.0, mottle(mottle_p), in_kind.z);
    }
    float face_alpha = in_color.a;
    if (frame > 0.0) {
        const vec2 n = edge_normal(p, half_size, radius);
        // Recessed: the frame shades the fill's edge, most on the lit side, where it stands between it and the light.
        const float rim = clamp((-d - frame) / 9.0, 0.0, 1.0);
        face *= mix(0.62 - (0.22 * dot(n, kLight)), 1.0, sqrt(rim));
    }
    if (on_frame > 0.0) {
        // A rounded moulding: its outer half faces out, its inner half faces in.
        const vec2 n = edge_normal(p, half_size, radius);
        const float t = clamp(-d / frame, 0.0, 1.0);
        const float slope = 1.0 - (2.0 * t);
        const float lit = dot(n, kLight) * slope;
        const float grain = in_kind.w > 0.0 ? mix(1.0, frame_grain(p, half_size), in_kind.w) : 1.0;
        vec3 moulding = in_frame_color.rgb * grain * (1.0 + (0.75 * lit));
        moulding += vec3(0.10, 0.085, 0.06) * pow(max(lit, 0.0), 6.0); // a glossy finish catching a warm light
        face = mix(face, moulding, on_frame);
        face_alpha = mix(face_alpha, in_frame_color.a, on_frame);
    }
    const float alpha = face_alpha * inside;
    return vec4(face * alpha, alpha + (shadow * (1.0 - alpha)));
}

// Coverage of a relief letter, never reading past its own cell of the atlas (in_shape: its corner uvs).
float letter(vec2 uv)
{
    return textureLod(atlas, clamp(uv, in_shape.xy, in_shape.zw), 0.0).r;
}

// A letter standing out: its edges bevelled by the same light as the frames, with a thin rim (in_frame_color).
vec4 relief(vec2 uv)
{
    const float scale = in_kind.y; // pixels per unit; the atlas is rasterised at one texel a pixel
    const vec2 unit = scale / vec2(textureSize(atlas, 0));
    const float coverage = letter(uv);
    const vec2 bevel = kLight * 2.6 * unit;
    const float lit = letter(uv - bevel) - letter(uv + bevel); // an edge towards the light has nothing beyond it
    const vec2 rim = 1.7 * unit;
    const float inner = min(min(letter(uv + vec2(rim.x, 0.0)), letter(uv - vec2(rim.x, 0.0))),
                            min(letter(uv + vec2(0.0, rim.y)), letter(uv - vec2(0.0, rim.y))));
    const vec2 p = gl_FragCoord.xy / scale;
    const float fibres = lattice_fbm(vec3(p.x * 0.30, p.y * 0.016, 5.0), 3); // upright
    const float grain = mix(1.0, 0.40 + (1.15 * fibres), in_kind.w);
    const vec3 face = in_color.rgb * grain * (1.0 + (0.7 * lit));
    const vec3 edge = in_frame_color.rgb * (1.0 + (0.55 * lit));
    const float alpha = in_color.a * coverage;
    return vec4(mix(edge, face, inner) * alpha, alpha);
}

void main()
{
    // Before any branch: derivatives need uniform control flow.
    const vec2 dx = dFdx(in_uv);
    const vec2 dy = dFdy(in_uv);
    if (in_kind.x == kKindGlyph) {
        const float alpha = in_color.a * textureLod(atlas, in_uv, 0.0).r;
        out_color = vec4(in_color.rgb * alpha, alpha);
    } else if (in_kind.x == kKindSolid) {
        out_color = vec4(in_color.rgb * in_color.a, in_color.a);
    } else if (in_kind.x == kKindPlate) {
        out_color = plate(in_uv, abs(dx) + abs(dy));
    } else if (in_kind.x == kKindIcon) {
        // Three quarters of the true footprint: a touch sharper than plain trilinear, without shimmer on a still UI.
        out_color = textureGrad(icons, vec3(in_uv, in_kind.y), dx * 0.75, dy * 0.75) * in_color.a;
    } else if (in_kind.x == kKindImage || in_kind.x == kKindExtraImage) {
        const vec2 size = in_shape.xy * 2.0;
        const vec2 units = (abs(dx) + abs(dy)) * size; // a pixel's, for the soft edge
        const float d = rounded_box((in_uv - 0.5) * size, in_shape.xy, in_shape.z);
        const float inside = clamp(0.5 - (d / max(max(units.x, units.y), 1e-4)), 0.0, 1.0);
        const vec3 at = vec3(in_uv, in_kind.y);
        const vec4 texel = in_kind.x == kKindImage ? textureGrad(pictures, at, dx * 0.75, dy * 0.75)
                                                   : textureGrad(extra_picture, at, dx * 0.75, dy * 0.75);
        out_color = vec4(texel.rgb * in_color.rgb, texel.a) * (in_color.a * inside);
    } else {
        out_color = relief(in_uv);
    }
}
