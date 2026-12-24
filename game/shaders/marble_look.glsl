// A marble's look decoded from its seed (HANDBOOK G-007). Mirrored on the CPU by taw::MarbleLook
// (game/src/marble_look.hpp): same streams, palettes and formulas, so keep both in sync (the
// CPU leaves out what only the shaders use, marked below). Needs hash.glsl.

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

const uint kCoreNet = 0u;    // latticinio: two sets of pale threads wound against each other
const uint kCoreStriped = 1u; // solid, striped lengthwise
const uint kCoreRod = 2u;    // a thin solid rod

const uint kStyleMixed = 0u; // each ribbon its own
const uint kStylePlain = 1u; // one color
const uint kStyleSplit = 2u; // two colors with a bright line between
const uint kStylePinstripe = 3u;
const uint kStyleFiligree = 4u;

// The designed marbles (kNamedMarbles in marble_look.hpp) are the seeds from here on; every other seed is a random look.
const uint kNamedFirst = 16777152u; // 2^24 - 64
const uint kNamedCount = 8u;

struct MarbleLook {
    uint ribbons;      // 3..6 (8 in a designed marble) folded ribbons around the core
    uint palette;      // index into kPalettes
    float twist;       // radians per unit of height (object space, radius 1), either way
    float thickness;   // ribbon thickness, object units: sets its opacity
    float reach;       // the widest ribbon's radius at the equator: clear glass shows outside it
    float angle;       // first ribbon's angle about the axis, radians
    vec3 tint;         // kTints entry
    uint core;         // kCore*
    float core_radius; // at the equator
    uint threads;      // strands of outer threads just under the surface, 0..4
    // Shaders only:
    vec3 color0; // the palette's colors, looked up once: every indexing of kPalettes copies the table to scratch memory
    vec3 color1; // (measured on RADV: ten lookups made the marble four times as expensive)
    vec3 color2;
    uint seed;
    float curl;        // radians a ribbon bends about the axis per unit of radius
    float ruffle;      // amplitude of the ribbons' folds, radians per unit of radius
    float ruffle_rate; // folds, radians per unit of height
    uint style;        // kStyle*: every ribbon's pattern
    vec2 uneven;       // cosine and sine of the phase of the ribbons' uneven spacing
};

// Written out rather than looked up in tables, which are copied to scratch memory (see `color0`).
void named_look(uint index, inout MarbleLook look)
{
    look.palette = kPaletteCount + index;
    switch (index) {
    case 0u: // Cat's Eye
        look.ribbons = 3u;
        look.twist = 1.2;
        look.thickness = 0.07;
        look.reach = 0.6;
        look.angle = 0.4;
        look.tint = vec3(0.97, 0.98, 0.97);
        look.core = 2u;
        look.core_radius = 0.03;
        look.threads = 0u;
        look.color0 = vec3(0.1, 0.55, 0.08);
        look.color1 = vec3(0.45, 0.8, 0.06);
        look.color2 = vec3(0.1, 0.55, 0.08);
        look.curl = 0.0;
        look.ruffle = 0.05;
        look.ruffle_rate = 4.0;
        look.style = 1u;
        break;
    case 1u: // Bluebell
        look.ribbons = 4u;
        look.twist = 1.9;
        look.thickness = 0.065;
        look.reach = 0.62;
        look.angle = 1.1;
        look.tint = vec3(0.97, 0.98, 0.97);
        look.core = 2u;
        look.core_radius = 0.04;
        look.threads = 0u;
        look.color0 = vec3(0.02, 0.12, 0.7);
        look.color1 = vec3(0.9, 0.93, 0.96);
        look.color2 = vec3(0.02, 0.12, 0.7);
        look.curl = 0.4;
        look.ruffle = 0.08;
        look.ruffle_rate = 4.0;
        look.style = 1u;
        break;
    case 2u: // Ember
        look.ribbons = 3u;
        look.twist = -2.4;
        look.thickness = 0.065;
        look.reach = 0.66;
        look.angle = 2.0;
        look.tint = vec3(0.97, 0.98, 0.97);
        look.core = 2u;
        look.core_radius = 0.05;
        look.threads = 0u;
        look.color0 = vec3(0.8, 0.04, 0.02);
        look.color1 = vec3(0.95, 0.35, 0.02);
        look.color2 = vec3(0.95, 0.72, 0.08);
        look.curl = -0.6;
        look.ruffle = 0.12;
        look.ruffle_rate = 4.5;
        look.style = 1u;
        break;
    case 3u: // Toffee
        look.ribbons = 4u;
        look.twist = 2.6;
        look.thickness = 0.06;
        look.reach = 0.68;
        look.angle = 0.7;
        look.tint = vec3(0.95, 0.62, 0.24);
        look.core = 2u;
        look.core_radius = 0.07;
        look.threads = 0u;
        look.color0 = vec3(0.38, 0.13, 0.03);
        look.color1 = vec3(0.95, 0.88, 0.7);
        look.color2 = vec3(0.85, 0.45, 0.06);
        look.curl = 0.7;
        look.ruffle = 0.2;
        look.ruffle_rate = 5.0;
        look.style = 2u;
        break;
    case 4u: // Sea Glass
        look.ribbons = 5u;
        look.twist = -2.8;
        look.thickness = 0.055;
        look.reach = 0.7;
        look.angle = 1.6;
        look.tint = vec3(0.22, 0.8, 0.55);
        look.core = 1u;
        look.core_radius = 0.16;
        look.threads = 2u;
        look.color0 = vec3(0.02, 0.38, 0.36);
        look.color1 = vec3(0.9, 0.96, 0.92);
        look.color2 = vec3(0.1, 0.75, 0.5);
        look.curl = -0.8;
        look.ruffle = 0.3;
        look.ruffle_rate = 5.5;
        look.style = 3u;
        break;
    case 5u: // Rose Window
        look.ribbons = 6u;
        look.twist = 3.1;
        look.thickness = 0.05;
        look.reach = 0.72;
        look.angle = 0.2;
        look.tint = vec3(0.92, 0.27, 0.38);
        look.core = 0u;
        look.core_radius = 0.2;
        look.threads = 3u;
        look.color0 = vec3(0.75, 0.03, 0.16);
        look.color1 = vec3(0.98, 0.75, 0.8);
        look.color2 = vec3(0.95, 0.62, 0.12);
        look.curl = 1.0;
        look.ruffle = 0.38;
        look.ruffle_rate = 6.0;
        look.style = 2u;
        break;
    case 6u: // Deep Current
        look.ribbons = 6u;
        look.twist = -3.5;
        look.thickness = 0.055;
        look.reach = 0.74;
        look.angle = 2.6;
        look.tint = vec3(0.1, 0.32, 0.9);
        look.core = 0u;
        look.core_radius = 0.24;
        look.threads = 4u;
        look.color0 = vec3(0.03, 0.55, 0.85);
        look.color1 = vec3(0.92, 0.97, 1.0);
        look.color2 = vec3(0.02, 0.8, 0.6);
        look.curl = -1.1;
        look.ruffle = 0.48;
        look.ruffle_rate = 6.5;
        look.style = 4u;
        break;
    case 7u: // Nebula
        look.ribbons = 8u;
        look.twist = 4.2;
        look.thickness = 0.05;
        look.reach = 0.76;
        look.angle = 0.9;
        look.tint = vec3(0.4, 0.14, 0.82);
        look.core = 1u;
        look.core_radius = 0.22;
        look.threads = 4u;
        look.color0 = vec3(0.8, 0.1, 0.75);
        look.color1 = vec3(0.98, 0.72, 0.16);
        look.color2 = vec3(0.15, 0.55, 0.98);
        look.curl = 1.3;
        look.ruffle = 0.55;
        look.ruffle_rate = 7.5;
        look.style = 0u;
        break;
    }
}

MarbleLook marble_look(uint seed)
{
    MarbleLook look;
    look.ribbons = 3u + min(uint(hash01(seed, 1u) * 4.0), 3u);
    look.palette = min(uint(hash01(seed, 2u) * float(kPaletteCount)), kPaletteCount - 1u);
    const float wind = hash01(seed, 3u) * 2.0 - 1.0;
    look.twist = (wind < 0.0 ? -1.0 : 1.0) * mix(1.2, 3.8, abs(wind));
    look.thickness = mix(0.025, 0.07, hash01(seed, 4u));
    look.angle = 6.2831853 * hash01(seed, 5u);
    look.tint = kTints[min(uint(hash01(seed, 6u) * float(kTintCount)), kTintCount - 1u)];
    look.core = min(uint(hash01(seed, 7u) * 3.0), 2u);
    look.reach = mix(0.55, 0.74, hash01(seed, 8u));
    look.core_radius = look.core == kCoreRod ? 0.07 : mix(0.14, 0.26, hash01(seed, 9u));
    look.threads = min(uint(hash01(seed, 10u) * 5.0), 4u);
    look.color0 = kPalettes[look.palette * kPaletteColors];
    look.color1 = kPalettes[look.palette * kPaletteColors + 1u];
    look.color2 = kPalettes[look.palette * kPaletteColors + 2u];
    look.seed = seed;
    look.curl = mix(-1.4, 1.4, hash01(seed, 11u));
    look.ruffle = mix(0.1, 0.6, hash01(seed, 12u));
    look.ruffle_rate = mix(4.0, 8.0, hash01(seed, 13u));
    look.style = kStyleMixed;
    if (seed >= kNamedFirst && seed < kNamedFirst + kNamedCount) {
        named_look(seed - kNamedFirst, look);
    }
    look.uneven = vec2(cos(2.0 * look.angle), sin(2.0 * look.angle));
    return look;
}

vec3 ribbon_color(MarbleLook look, uint ribbon)
{
    const uint i = ribbon % kPaletteColors;
    return i == 0u ? look.color0 : (i == 1u ? look.color1 : look.color2);
}

// The marble's interior, shared by glass.frag (what the eye sees) and glass_shadow.frag (what the sun's light passes),
// so the shadow carries the same swirl. It is made of thin sheets of colored glass, and the ray's crossings with them
// are solved for instead of accumulating a density along the ray: edges and stripes stay sharp at any distance, without
// noise. Every part sits on or between spindles (ellipsoids sharing the poles at +-kPole, named by their radius at the
// equator), which gives a fixed front-to-back order: outer threads, ribbons, core, core, ribbons, outer threads.
const float kPole = 0.93;
const float kThreadShell = 0.86;    // spindle of the outer threads
const float kSheetDensity = 45.0;   // opacity per object unit of colored glass
const float kRibbonStep = 0.06;     // spacing of the search for ribbon crossings, object units
const int kRibbonSteps = 34;        // enough for the longest chord
const float kOpaque = 0.01;         // light left at which the rest of the ray no longer shows

// Defined by the shader that includes this: takes what the ray crosses, front to back, as it is found (an array of hits
// would spill to slow memory). `t`: along the ray, object units; `normal`: object space, unit, either side. Returns the
// light left, at most.
float marble_hit(float t, vec3 normal, vec3 color, float alpha);

// Where the ray enters and leaves a spindle; x > y: it misses.
vec2 cross_spindle(vec3 start, vec3 dir, float radius)
{
    const vec3 scale = 1.0 / vec3(radius, kPole, radius);
    const vec3 p = start * scale;
    const vec3 d = dir * scale;
    const float a = dot(d, d);
    const float b = dot(p, d);
    const float disc = b * b - a * (dot(p, p) - 1.0);
    if (disc <= 0.0) {
        return vec2(1.0, 0.0);
    }
    return (vec2(-1.0, 1.0) * sqrt(disc) - b) / a;
}

vec3 spindle_normal(vec3 q, float radius)
{
    return normalize(q / vec3(radius * radius, kPole * kPole, radius * radius));
}

// How much of a pixel `footprint` wide a stripe covers, its edge `inside` away (negative: outside), `width` wide.
// Stripes thinner than a pixel fade instead of breaking up (F-054).
float stripe(float inside, float width, float footprint)
{
    return clamp(inside / footprint + 0.5, 0.0, 1.0) * min(width / footprint, 1.0);
}

// Coverage of `count` threads evenly around the axis, `half_width` object units each; `angle` untwisted.
float around(float angle, float count, float r, float half_width, float footprint)
{
    const float spacing = 6.2831853 / count;
    const float d = abs(fract(angle / spacing) - 0.5) * spacing * r;
    return stripe(half_width - d, 2.0 * half_width, footprint);
}

float sheet_alpha(float thickness, float cosine)
{
    return 1.0 - exp(-thickness * kSheetDensity / max(cosine, 0.08));
}

float hit_threads(MarbleLook look, vec3 start, vec3 dir, float t, float footprint)
{
    const vec3 q = start + dir * t;
    const vec3 n = spindle_normal(q, kThreadShell);
    const float cosine = abs(dot(n, dir));
    const float r = length(q.xz);
    const float fp = footprint / max(cosine, 0.2);
    const float angle = atan(q.z, q.x) - look.angle - 0.8 * look.twist * q.y;
    // Each strand is three threads side by side, the middle one in another color.
    const float spacing = 6.2831853 / float(look.threads);
    const float offset = (fract(angle / spacing) - 0.5) * spacing * r;
    const float middle = stripe(0.012 - abs(offset), 0.024, fp);
    const float sides = stripe(0.007 - abs(abs(offset) - 0.04), 0.014, fp);
    const float fade = 1.0 - smoothstep(0.6, 0.8, abs(q.y));
    const vec3 color = middle > sides ? ribbon_color(look, 1u) : ribbon_color(look, 2u);
    return marble_hit(t, n, color, max(middle, sides) * fade * sheet_alpha(0.05, cosine));
}

float hit_core(MarbleLook look, vec3 start, vec3 dir, float t, float footprint)
{
    const vec3 q = start + dir * t;
    const vec3 n = spindle_normal(q, look.core_radius);
    const float cosine = abs(dot(n, dir));
    const float r = length(q.xz);
    const float fp = footprint / max(cosine, 0.2);
    const float phi = atan(q.z, q.x);
    if (look.core == kCoreNet) {
        const float threads =
            max(around(phi - 3.5 * q.y, 12.0, r, 0.011, fp), around(phi + 3.5 * q.y, 12.0, r, 0.011, fp));
        return marble_hit(t, n, mix(ribbon_color(look, 2u), vec3(0.92), 0.6), threads * sheet_alpha(0.05, cosine));
    } else if (look.core == kCoreStriped) {
        const float stripes = around(phi - 1.6 * look.twist * q.y, 6.0, r, 0.22 * r, fp);
        const vec3 color = mix(ribbon_color(look, 0u), ribbon_color(look, 2u), stripes);
        return marble_hit(t, n, color, sheet_alpha(0.08, cosine));
    } else {
        return marble_hit(t, n, ribbon_color(look, 2u), sheet_alpha(0.06, cosine));
    }
}

// Ribbons lie where this is a whole number, which modulo look.ribbons is the ribbon. The sine spaces them unevenly.
float ribbon_phase(MarbleLook look, vec3 q)
{
    const float r = length(q.xz);
    const float phi = atan(q.z, q.x);
    const float fold = look.curl + look.ruffle * sin(look.ruffle_rate * q.y + look.angle);
    return (phi + 0.22 * dot(q.zx, look.uneven) / max(r, 1e-3) - look.angle - look.twist * q.y - fold * r) *
           (float(look.ribbons) / 6.2831853);
}

vec3 ribbon_normal(MarbleLook look, vec3 q)
{
    const float r = max(length(q.xz), 1e-3);
    const float wave = look.ruffle_rate * q.y + look.angle;
    const float fold = look.curl + look.ruffle * sin(wave);
    const float spacing = 1.0 + 0.22 * dot(q.xz, vec2(look.uneven.x, -look.uneven.y)) / r;
    const vec2 around_axis = vec2(-q.z, q.x) * (spacing / (r * r));
    const vec2 across = around_axis - q.xz * (fold / r);
    return normalize(vec3(across.x, -look.twist - look.ruffle * look.ruffle_rate * cos(wave) * r, across.y));
}

float hit_ribbon(MarbleLook look, vec3 start, vec3 dir, float t, uint ribbon, float footprint)
{
    const vec3 q = start + dir * t;
    const vec3 n = ribbon_normal(look, q);
    const float cosine = abs(dot(n, dir));
    const uint stream = 32u + ribbon * 4u;
    const float taper = sqrt(max(1.0 - q.y * q.y / (kPole * kPole), 1e-4));
    // Every other ribbon is narrower; each has its own width, colors and pattern.
    const float reach = look.reach * mix(ribbon % 2u == 0u ? 0.9 : 0.6, 1.0, hash01(look.seed, stream) * 0.8);
    const float width = max(reach - look.core_radius, 0.05);
    const float across = (length(q.xz) / taper - look.core_radius) / width; // 0 at the core, 1 at the outer edge
    const float fp = footprint / max(cosine, 0.2) / (width * taper);        // in units of `across`
    float cover = clamp((1.0 - across) / fp + 0.5, 0.0, 1.0);
    if (cover <= 0.0) {
        return 1.0;
    }

    const vec3 base = ribbon_color(look, ribbon);
    const vec3 second = ribbon_color(look, ribbon + 1u);
    const vec3 accent = ribbon_color(look, ribbon + 2u);
    const float x = across + 0.025 * sin(9.0 * q.y + float(ribbon) * 2.4); // hand-drawn: lanes wander a little
    // Within a third of the way: split, pinstripe, filigree. Plain matches none.
    const float style = look.style == kStyleMixed       ? hash01(look.seed, stream + 1u)
                        : look.style == kStylePlain     ? -1.0
                        : look.style == kStyleSplit     ? 0.0
                        : look.style == kStylePinstripe ? 0.5
                                                        : 1.0;
    const float split = mix(0.4, 0.65, hash01(look.seed, stream + 2u));
    vec3 color = base;
    if (style < 0.0) {
        color = base;
    } else if (style < 0.35) { // two colors with a bright line between
        color = mix(base, second, clamp((x - split) / fp + 0.5, 0.0, 1.0));
        color = mix(color, accent, stripe(0.035 - abs(x - split), 0.07, fp));
    } else if (style < 0.7) { // one color, edged with a double pinstripe
        const float lines = max(stripe(0.045 - abs(x - 0.88), 0.09, fp), stripe(0.02 - abs(x - 0.73), 0.04, fp));
        color = mix(base, accent, lines);
    } else { // filigree: threads with clear glass between, held by a solid outer edge
        const float cell = 1.0 / 7.0;
        const float d = abs(fract(x / cell) - 0.5) * cell;
        const float resolved = 1.0 - smoothstep(0.3, 1.0, fp / cell);
        const float threads = mix(0.5, stripe(0.25 * cell - d, 0.5 * cell, fp), resolved);
        const float edge = clamp((x - 0.86) / fp + 0.5, 0.0, 1.0);
        color = mix(int(floor(x / cell)) % 2 == 0 ? base : second, accent, edge);
        cover *= max(threads, edge);
    }
    // Fine streaks along the ribbon, as in drawn glass; gone before they are too small to resolve.
    const float streaks = sin(70.0 * x + 3.0 * sin(2.5 * q.y + float(ribbon))) * sin(31.0 * x + float(ribbon));
    color *= 1.0 + 0.16 * streaks * (1.0 - smoothstep(0.008, 0.03, fp));
    return marble_hit(t, n, color, cover * sheet_alpha(look.thickness, cosine));
}

// Ribbon crossings between `from` and `to`: a step over which the phase passes a whole number, refined by one secant.
// The search is a loop of its own, so neighbouring pixels shade their ribbons together.
float hit_ribbons(MarbleLook look, vec3 start, vec3 dir, float from, float to, float footprint)
{
    float left = 1.0;
    if (to <= from) {
        return left;
    }
    const int steps = clamp(int(ceil((to - from) / kRibbonStep)), 1, kRibbonSteps);
    const float step_length = (to - from) / float(steps);
    const float count = float(look.ribbons);
    float phase1 = ribbon_phase(look, start + dir * from);
    int i = 0;
    while (i < steps && left > kOpaque) {
        float phase0;
        float raw;
        float whole;
        bool crossed = false;
        while (i < steps && !crossed) {
            ++i;
            phase0 = phase1;
            phase1 = ribbon_phase(look, start + dir * (from + step_length * float(i)));
            raw = phase1 - count * round((phase1 - phase0) / count); // the angle wraps once around
            whole = floor(max(phase0, raw));
            crossed = whole > min(phase0, raw);
        }
        if (!crossed) {
            break;
        }
        const float t1 = from + step_length * float(i);
        const float t0 = t1 - step_length;
        const float guess = mix(t0, t1, (whole - phase0) / (raw - phase0));
        float phase = ribbon_phase(look, start + dir * guess);
        phase -= count * round((phase - phase0) / count);
        const bool before = (phase - whole) * (phase0 - whole) <= 0.0; // the crossing is in [t0, guess]
        const float ta = before ? t0 : guess;
        const float tb = before ? guess : t1;
        const float pa = before ? phase0 : phase;
        const float pb = before ? phase : raw;
        const float t = abs(pb - pa) > 1e-6 ? mix(ta, tb, clamp((whole - pa) / (pb - pa), 0.0, 1.0)) : guess;
        left = min(left, hit_ribbon(look, start, dir, t, uint(mod(whole, count) + 0.5) % look.ribbons, footprint));
    }
    return left;
}

// Follows the ray (object space, unit direction, starting outside the spindles) through the interior, handing what it
// crosses to marble_hit() until nothing shows any more. `footprint`: a pixel's width in object units.
void trace_marble(MarbleLook look, vec3 start, vec3 dir, float footprint)
{
    const vec2 shell = cross_spindle(start, dir, kThreadShell);
    const bool threads = look.threads > 0u && shell.x < shell.y;
    const vec2 swirl = cross_spindle(start, dir, look.reach + footprint);
    const vec2 core = cross_spindle(start, dir, look.core_radius);
    const bool cored = core.x < core.y;
    float left = 1.0;
    // Front half, then back half: up to the core and on from it.
    for (int side = 0; side < 2 && left > kOpaque; ++side) {
        if (threads && side == 0) {
            left = hit_threads(look, start, dir, shell.x, footprint);
        }
        if (cored && side == 1) {
            left = hit_core(look, start, dir, core.y, footprint);
        }
        if (swirl.x < swirl.y && left > kOpaque && (cored || side == 0)) {
            const float from = side == 0 ? swirl.x : core.y;
            const float to = side == 0 && cored ? core.x : swirl.y;
            left = min(left, hit_ribbons(look, start, dir, from, to, footprint));
        }
        if (cored && side == 0 && left > kOpaque) {
            left = hit_core(look, start, dir, core.x, footprint);
        }
        if (threads && side == 1 && left > kOpaque) {
            left = hit_threads(look, start, dir, shell.y, footprint);
        }
    }
}
