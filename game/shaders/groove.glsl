// Light in the grooves between planks (PLAN 12.1). Neighbouring planks touch along a seam plane, and each rounds away
// from it with the same bevel: a quarter circle of radius r. On that quarter circle the surface normal alone says where
// the point is, so what the neighbour hides from it has a closed form, whatever r is. It is exact at any distance,
// where the sun's shadow map (centimetres per texel) and screen-space methods can't resolve a groove.
//
// In the groove's cross-section, with r = 1: u points across the seam to the neighbour, f out of the face. Where the
// normal leans by t from f towards u, the point is at (sin t - 1, cos t - 1) from the groove's rim on the seam plane, and
// the neighbour's circle has its centre at (1, -1). Angles are measured from u, through f (90 degrees).
//
// Once a pixel covers more than a bevel, pixels hit or miss it at random and the joint breaks up and flickers (HANDBOOK
// F-054). There the joint is a dark line on a flat face instead, blended in by its share of the pixel's footprint.

struct Groove {
    float visible; // cosine-weighted share of the hemisphere above the point that the neighbours leave open
    vec3 bent;     // unit mean direction of the open part (world space)
    float sun;     // share of the sunlight that clears the neighbours
    float mirror;  // share of the reflection lobe that clears them
    float lean;    // how far into a groove: the sine of the normal's lean towards the seam, 0 on the face, 1 at the seam
    float line;    // share of the pixel that joints too fine to resolve cover
    vec3 normal;   // the normal to shade with: the face's where the bevel is too fine to resolve
};

// Where a point is from a seam, in metres along the face.
struct SeamDistance {
    float edge;      // to the seam
    float footprint; // the pixel's extent across the seam
    float half_size; // from the plank's middle to the seam
};

const float kSeamBevel = 0.015;    // the planks' bevel radius (level.cpp's kPlankBevel)
const float kSeamLineHalf = 0.009; // half width of the line standing in for a groove: the part of it that looks dark

// No light passes a neighbour's edge more sharply than this (radians, either side).
const float kGrooveSunBlur = 0.03;

Groove open_groove(vec3 n)
{
    return Groove(1.0, n, 1.0, 1.0, 0.0, 0.0, n);
}

// The unit vector v with `share` of its part along u taken out; v itself where nothing would be left.
vec3 flatten_along(vec3 v, vec3 u, float share)
{
    const vec3 rest = v - share * dot(v, u) * u;
    const float size = length(rest);
    return size > 1e-3 ? rest / size : v;
}

// Adds the neighbour across the seam facing the unit vector `u`: n the unit normal, l towards the sun, r the reflection
// direction, `lobe` the reflection lobe's half width in radians, `at` the point's place.
void add_seam(inout Groove g, vec3 u, vec3 n, vec3 l, vec3 r, float lobe, SeamDistance at)
{
    const float flattened = smoothstep(0.3 * kSeamBevel, kSeamBevel, at.footprint);
    if (flattened > 0.0) {
        const float low = max(at.edge - 0.5 * at.footprint, -kSeamLineHalf);
        const float high = min(at.edge + 0.5 * at.footprint, kSeamLineHalf);
        // Past a plank per pixel, the joints' mean share (half of it from each side of the plank).
        const float share = mix(max(high - low, 0.0) / at.footprint, 0.5 * kSeamLineHalf / at.half_size,
                                smoothstep(at.half_size, 2.0 * at.half_size, at.footprint));
        g.line = 1.0 - (1.0 - g.line) * (1.0 - share * flattened);
    }
    const float sin_t = dot(n, u);
    if (sin_t <= 1e-3 || sin_t >= 0.9999) {
        if (sin_t >= 0.9999) { // the faces that touch
            g = Groove(0.0, n, 0.0, 0.0, 1.0, 0.0, n);
        }
        return;
    }
    const float cos_t = sqrt(1.0 - sin_t * sin_t);
    const vec3 f = (n - sin_t * u) / cos_t;
    const float t = asin(sin_t);
    // The neighbour's horizon: the tangent from the point to its circle.
    const vec2 centre = vec2(2.0 - sin_t, -cos_t);
    const float horizon = asin(min(1.0 / length(centre), 1.0)) + atan(centre.y, centre.x);
    // Open from there to the point's own horizon, at 180 degrees - t.
    g.visible *= mix(0.5 * (1.0 + cos(horizon + t)), 1.0, flattened);
    const float middle = 0.5 * (horizon + 3.14159265 - t);
    // From what an earlier seam left, so a plank's corner, flattened both ways, ends up on the face.
    g.bent = normalize(mix(g.bent + cos(middle) * u + sin(middle) * f - n, flatten_along(g.bent, u, 1.0), flattened));
    g.normal = flatten_along(g.normal, u, flattened);
    g.sun *= mix(smoothstep(-kGrooveSunBlur, kGrooveSunBlur, atan(dot(l, f), dot(l, u)) - horizon), 1.0, flattened);
    g.lean = max(g.lean, sin_t * (1.0 - flattened));
    g.mirror *= mix(smoothstep(-lobe, lobe, atan(dot(r, f), dot(r, u)) - horizon), 1.0, flattened);
}
