// A marble's look decoded from its seed (HANDBOOK G-007). Mirrored on the CPU by taw::MarbleLook
// (game/src/marble_look.hpp): same streams, palettes and formulas, so keep both in sync. Needs hash.glsl.

const uint kPaletteCount = 8u;
const uint kPaletteColors = 3u;
// Ribbon colors (linear), three per palette.
const vec3 kPalettes[kPaletteCount * kPaletteColors] = vec3[](
    vec3(0.80, 0.06, 0.02), vec3(0.95, 0.35, 0.02), vec3(0.95, 0.75, 0.10), // fire
    vec3(0.02, 0.10, 0.60), vec3(0.02, 0.45, 0.50), vec3(0.85, 0.90, 0.95), // ocean
    vec3(0.05, 0.40, 0.06), vec3(0.40, 0.75, 0.05), vec3(0.90, 0.85, 0.60), // forest
    vec3(0.90, 0.25, 0.45), vec3(0.95, 0.92, 0.95), vec3(0.25, 0.55, 0.95), // candy
    vec3(0.35, 0.05, 0.65), vec3(0.03, 0.05, 0.45), vec3(0.95, 0.70, 0.15), // galaxy
    vec3(0.80, 0.04, 0.04), vec3(0.95, 0.95, 0.95), vec3(0.04, 0.12, 0.75), // classic
    vec3(0.35, 0.15, 0.05), vec3(0.75, 0.50, 0.10), vec3(0.90, 0.82, 0.65), // earth
    vec3(0.30, 0.85, 0.60), vec3(0.95, 0.97, 0.95), vec3(0.02, 0.45, 0.25)  // mint
);
const uint kTintCount = 4u;
// Glass color: the light left after crossing the whole marble (one diameter).
const vec3 kTints[kTintCount] = vec3[](
    vec3(0.97, 0.98, 0.97), // clear
    vec3(0.80, 0.95, 0.85), // sea green
    vec3(0.82, 0.90, 0.98), // pale blue
    vec3(0.98, 0.88, 0.70)  // amber
);

struct MarbleLook {
    uint ribbons;    // 2..4 twisted vanes through the marble's axis
    uint palette;    // index into kPalettes
    float twist;     // radians per unit of height (object space, radius 1)
    float thickness; // vane half thickness at the axis, object units
    float reach;     // vanes' radial extent (object units): clear glass shows outside it
    float angle;     // first vane's angle about the axis, radians
    vec3 tint;       // kTints entry
    float core;      // density of the milky core, 0..0.6
};

MarbleLook marble_look(uint seed)
{
    MarbleLook look;
    look.ribbons = 2u + min(uint(hash01(seed, 1u) * 3.0), 2u);
    look.palette = min(uint(hash01(seed, 2u) * float(kPaletteCount)), kPaletteCount - 1u);
    look.twist = mix(-3.0, 3.0, hash01(seed, 3u));
    look.thickness = mix(0.025, 0.07, hash01(seed, 4u));
    look.angle = 6.2831853 * hash01(seed, 5u);
    look.tint = kTints[min(uint(hash01(seed, 6u) * float(kTintCount)), kTintCount - 1u)];
    look.core = mix(0.0, 0.6, hash01(seed, 7u));
    look.reach = mix(0.35, 0.65, hash01(seed, 8u));
    return look;
}

vec3 ribbon_color(MarbleLook look, uint ribbon)
{
    return kPalettes[look.palette * kPaletteColors + ribbon % kPaletteColors];
}
