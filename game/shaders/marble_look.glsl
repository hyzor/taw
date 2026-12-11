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

// The marble's interior, shared by glass.frag (what the eye sees) and glass_shadow.frag (what the sun's light passes),
// so the shadow carries the same swirl. Densities are opacity per object unit of path (radius 1).
// Vanes: crossing one (~0.1 thick) square on leaves ~8%, so face-on ribbons stay slightly translucent.
const float kRibbonDensity = 25.0;
const float kCoreDensity = 6.0;

// Where object-space point `q` lies relative to the vanes, for vane_density().
struct MarbleInterior {
    float r;      // distance from the axis (object Y)
    float phi;    // angle about the axis
    float width;  // vane half thickness here
    float extent; // vane coverage here, 0..1: 0 beyond `reach`, near the poles and the glass
    float fade;   // 0 near the glass surface: vanes and core stay inside
};

MarbleInterior marble_interior(MarbleLook look, vec3 q)
{
    MarbleInterior s;
    s.r = length(q.xz);
    s.phi = atan(q.z, q.x);
    s.fade = 1.0 - smoothstep(0.75, 0.92, length(q));
    s.width = look.thickness * (1.0 - 0.5 * s.r / look.reach);
    // Narrow twisted vanes with crisp edges: they end at `reach` from the axis and short of the poles.
    s.extent = (1.0 - smoothstep(look.reach - 0.03, look.reach, s.r)) * (1.0 - smoothstep(0.72, 0.8, abs(q.y))) * s.fade;
    return s;
}

// Density of vane `ribbon` at `q`, times kRibbonDensity. Call only where s.extent > 0: outside, `width` turns negative
// and smoothstep's edges would be reversed (undefined in GLSL).
float vane_density(MarbleLook look, MarbleInterior s, vec3 q, uint ribbon)
{
    const float sheet = look.angle + float(ribbon) * 3.14159265 / float(look.ribbons) + look.twist * q.y;
    const float distance_to_sheet = s.r * abs(sin(s.phi - sheet));
    return (1.0 - smoothstep(0.5 * s.width, s.width, distance_to_sheet)) * s.extent * kRibbonDensity;
}

// Density of the milky core at `q`, times kCoreDensity.
float core_density(MarbleLook look, MarbleInterior s)
{
    return look.core * exp(-s.r * s.r / 0.02) * s.fade * kCoreDensity;
}
