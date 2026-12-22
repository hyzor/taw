// Forward lighting of an opaque surface point in linear HDR, shared by lit.frag and custom material shaders (game
// shaders include it too; HANDBOOK A-042). A material shader computes its surface (Material and ClearCoat) and calls
// shade_surface(), so every material gets the same light:
//   - physically based (GGX) direct light from the sun (brdf.glsl), shadowed through the shadow map with PCF
//     (HANDBOOK A-040) and through transparent sun occluders, analytic glass spheres (HANDBOOK A-044);
//   - image-based ambient light from the environment (HANDBOOK A-039): diffuse irradiance and split-sum specular
//     (prefiltered cube times the BRDF LUT's f0 scale and bias), with multiple-scattering energy compensation
//     (Fdez-Aguera 2019), so rough metals don't lose the energy single-scattering GGX drops. Not shadowed unless the
//     material says how much of it reaches the point (AmbientVisibility).
// Conductors (brdf.glsl's Conductor: anisotropic, F82 Fresnel) get the same light through shade_conductor(); a
// reflective material also passes a ScreenReflection (screen_reflection.glsl) for the scene around it.
// Mirrored on the CPU by the self tests (lit_reference()).
//
// Declares the lit pipelines' descriptor set (set 0, pushed by record_mesh_draws()) and uses the per-draw push
// constants (mesh_push.glsl), so a shader including it must use the lit pipeline layout.

#include "frame_data.glsl"
#include "mesh_push.glsl"
#include "brdf.glsl"
#include "sky.glsl"

layout(set = 0, binding = 0) uniform samplerCube irradiance_cube; // E / pi per normal
layout(set = 0, binding = 1) uniform samplerCube specular_cube;   // mip m: roughness m / (mips - 1)
layout(set = 0, binding = 2) uniform sampler2D brdf_lut;          // (A, B) per (n·v, roughness)
layout(set = 0, binding = 3) uniform sampler2DArrayShadow shadow_map; // reverse-Z sun depth; compare ref >= texel: lit.
                                                                      // Layer 0: the shadow bounds; 1: the near view
// The sun occluders' contents in the shadow map's near view (white: clear).
layout(set = 0, binding = 4) uniform sampler2D sun_transmittance;
// The dynamic reflection probe (PLAN 10.2g): the scene captured into a cube near the action, mip m the
// box-averaged reflection at roughness m / (mips - 1). Bound to the environment specular cube when the probe is
// disabled or not yet captured, so it is always a valid descriptor; probe_enabled() says whether to sample it.
layout(set = 0, binding = 7) uniform samplerCube probe_cube;
// Share of the sky each pixel's opaque surface sees (ambient_occlusion.hpp); only while pc.frame.shadow.z is set.
layout(set = 0, binding = 8) uniform sampler2D screen_occlusion;

// probe_position.w flags (camera.hpp's kProbeFlag*): enabled (a usable capture is bound), capturing (recording
// into the probe: bindings 5-6 are dummies, scene_inputs.glsl), stale (the marble moved past the trust limit
// since the capture, so sphere hits fall back to the analytic contents proxy).
bool probe_enabled()
{
    return (uint(pc.frame.probe_position.w) & 1u) != 0u;
}

bool probe_capturing()
{
    return (uint(pc.frame.probe_position.w) & 2u) != 0u;
}

bool probe_stale()
{
    return (uint(pc.frame.probe_position.w) & 4u) != 0u;
}

// The unit direction from the capture anchor to what the ray `r` from `position` meets on the parallax box; `r` itself
// without a box.
vec3 probe_direction(vec3 position, vec3 r)
{
    vec3 direction = r;
    const vec3 half_extents = pc.frame.probe_box_half_extents.xyz;
    if (all(greaterThan(half_extents, vec3(0.0)))) {
        const vec3 box_min = pc.frame.probe_box_centre.xyz - half_extents;
        const vec3 box_max = pc.frame.probe_box_centre.xyz + half_extents;
        const vec3 planes = mix(box_max, box_min, lessThan(r, vec3(0.0)));
        // Per axis, the distance to the box face the ray heads for; axes it runs parallel to never bind.
        const vec3 distances = mix(vec3(1e30), (planes - position) / r, greaterThan(abs(r), vec3(1e-6)));
        const float distance = min(distances.x, min(distances.y, distances.z));
        if (distance > 0.0 && distance < 1e29) {
            direction = (position + r * distance) - pc.frame.probe_position.xyz;
        }
    }
    return normalize(direction);
}

// Radiance the reflection probe holds along the unit ray `r` from the surface point `position`, at perceptual
// `roughness`: box-projected parallax correction against the frame's fixed probe box (centre + half extents;
// the ray is intersected with the box and the sample direction taken from the capture anchor to that point, so
// reflections sit where the box's surfaces are instead of at infinity), then the cube at the roughness LOD
// (probe_box_centre.w, the mip count - 1 the caller captured with; 0 reads it from the cube). A zero half
// extent on any axis means no box: the direction is sampled plain, as from the anchor.
float probe_lod_scale()
{
    return pc.frame.probe_box_centre.w > 0.0 ? pc.frame.probe_box_centre.w
                                             : float(textureQueryLevels(probe_cube) - 1);
}

// Mip level for a probe sample at perceptual `roughness`. The probe's mips are box averages of the captured
// image, not a GGX prefilter like the environment specular cube's, and a 256² face's texel spans ~0.35°: at
// polished steel's roughness 0.06 the plain mapping reads mip 0.48, so a big peg's cap magnifies single texels
// over tens of pixels and a cloud cell's edge reads as a hard white box, while a close peg's side streaks
// (G-043). Flooring the roughness the LOD is taken at keeps the image recognisable and contrasty -- the direct
// sun glint and any SSR hit stay sharp -- without the texel-scale shapes.
const float kProbeMinRoughness = 0.15;

float probe_lod(float roughness)
{
    return max(roughness, kProbeMinRoughness) * probe_lod_scale();
}

vec3 probe_reflection(vec3 position, vec3 r, float roughness)
{
    const vec3 dir = probe_direction(position, r);
    const float lod = probe_lod(roughness);
    if (roughness <= 0.0) {
        return textureLod(probe_cube, dir, lod).rgb; // glass: sharp, as before (its footprint is the swirl's)
    }
    // Footprint sampling (G-047): a pixel's reflection direction sweeps an ellipse of the probe image, and on
    // a peg's side it is long and thin -- the direction rotates fast around the circumference (minified:
    // several probe texels per pixel) and slowly along the height (magnified). The isotropic roughness LOD
    // above blurs both axes by the same mip, so texel-scale shapes streak vertically down the side and the
    // horizon transition stays hard at close camera. Averaging along the footprint's long axis at the
    // roughness mip softens the streaks while the image keeps its contrast. The average is four explicit
    // taps along the major gradient, not textureGrad with the anisotropic sampler: CI's lavapipe returned
    // the footprint self test's fast sweep identical to its slow one -- no gradient averaging at all, despite
    // samplerAnisotropy being a required feature -- so the hardware path cannot be relied on to average, and
    // an availability check would not have caught it (F-046). Explicit taps average the same on every driver
    // (and where anisotropy is unavailable or low, this is the fallback). The footprint is scaled up so the
    // long axis covers at least the roughness blur (2^lod texels): footprint alone would sharpen polished
    // steel back to the texel-scale shapes the roughness floor exists to hide (G-043). Where the footprint
    // magnifies on both axes (a flat cap close up, a constant test ray) there is no ellipse to average along
    // and the plain roughness LOD stands.
    const vec3 grad_x = dFdx(dir);
    const vec3 grad_y = dFdy(dir);
    const float texel_angle = (0.5 * kPi) / max(float(textureSize(probe_cube, 0).x), 1.0);
    const float major = max(length(grad_x), length(grad_y)) / texel_angle; // probe texels per pixel, long axis
    if (major <= 1.0) {
        return textureLod(probe_cube, dir, lod).rgb;
    }
    const vec3 major_grad = length(grad_x) >= length(grad_y) ? grad_x : grad_y;
    const vec3 step = major_grad * max(1.0, exp2(lod) / major);
    // Taps at +-3/8 and +-9/8 of the footprint step: a kernel a little over two pixels wide along the major
    // axis, matching the span the anisotropic hardware average covered where it worked (the footprint self
    // test's box subtends more than the +-3/8 taps alone reach, and they read it saturated).
    vec3 sum = textureLod(probe_cube, dir - 1.125 * step, lod).rgb;
    sum += textureLod(probe_cube, dir - 0.375 * step, lod).rgb;
    sum += textureLod(probe_cube, dir + 0.375 * step, lod).rgb;
    sum += textureLod(probe_cube, dir + 1.125 * step, lod).rgb;
    return sum * 0.25;
}

// Normal offset in shadow map texels, scaled up as the surface turns away from the sun: moves the lookup off the
// surface so it doesn't shadow itself (acne), without the large depth bias that detaches shadows (peter-panning).
const float kShadowNormalOffset = 1.5;

// Share of the near view's radius over which its shadows give way to the whole map's, at its edge.
const float kShadowNearBlend = 0.1;

// Fraction of the sun visible from `position` in one layer of the shadow map (`view`, half side `radius`): 4×4 taps one
// texel apart, each a hardware 2×2 comparison, so edges blur over ~5 texels.
float layer_visibility(float layer, mat4 view, float radius, vec3 position, vec3 n, vec3 l)
{
    const vec2 size = vec2(textureSize(shadow_map, 0).xy);
    const float texel = 2.0 * radius / size.x; // world size of one texel
    const float offset = kShadowNormalOffset * texel * (1.0 - 0.5 * clamp(dot(n, l), 0.0, 1.0));
    const vec4 clip = view * vec4(position + n * offset, 1.0); // orthographic: w = 1
    const vec2 uv = clip.xy * 0.5 + 0.5;
    const float reference = clamp(clip.z, 0.0, 1.0); // keeps points just past the depth range comparable
    float lit = 0.0;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            lit += texture(shadow_map, vec4(uv + (vec2(x, y) - 1.5) / size, layer, reference));
        }
    }
    return lit / 16.0;
}

// How much of the near view's shadow `position` gets: 1 inside, 0 outside and where its taps could leave the layer.
float near_shadow_share(vec3 position)
{
    if (pc.frame.shadow_near.x <= 0.0) {
        return 0.0;
    }
    const vec2 across = abs((pc.frame.sun_near_view_projection * vec4(position, 1.0)).xy);
    const float edge = 1.0 - 8.0 / float(textureSize(shadow_map, 0).x); // 4 texels in: the taps' reach and the offset
    return clamp((edge - max(across.x, across.y)) / kShadowNearBlend, 0.0, 1.0);
}

// Fraction of the sun visible from `position` (1 = fully lit): from the near view where it reaches, else the whole map.
float sun_visibility(vec3 position, vec3 n, vec3 l)
{
    if (pc.frame.shadow.x <= 0.0) {
        return 1.0;
    }
    const float near = near_shadow_share(position);
    float lit = 0.0;
    if (near > 0.0) {
        lit = near * layer_visibility(1.0, pc.frame.sun_near_view_projection, pc.frame.shadow_near.x, position, n, l);
    }
    if (near < 1.0) {
        lit += (1.0 - near) * layer_visibility(0.0, pc.frame.sun_view_projection, pc.frame.shadow.x, position, n, l);
    }
    return lit;
}

// Sunlight reaching `position` past the frame's sun occluders (transparent spheres, HANDBOOK A-044), per channel; 1
// where none is in the way. For each sphere (radius R, index n, centre at distance d towards the sun and ρ off the sun
// ray through `position`):
//   - direct light passes outside its disc (ρ > R), its edge blurred by the sun disc at distance d (or the occluder's
//     softness) exactly as the refracted rings are;
//   - refracted light is traced exactly, not paraxially: kLensSamples rings of sunlight across the disc (impact
//     parameter b) are followed in, across and out of the sphere to where they cross the receiver's plane, and each
//     ring's light (transmitted (1 - F)² with exact Fresnel, times the tint over its chord and the sun transmittance
//     map where it entered: the occluder's contents, e.g. a marble's ribbons) is spread over its landing ring,
//     blurred by the sun disc (or the occluder's softness, or the rings' spacing where wider). A real sphere has
//     strong spherical aberration (rim rays focus far nearer than central ones), so this gives the caustic a real
//     ball casts: a bright core fading into a halo, inside a darker shadow, with the contents' colors carried along
//     each ray (mixed where rays cross near the focus, as a pattern where they don't).
// With n = 1 the light passes straight: the tint alone inside the disc. Light reflected off the ball isn't added. The
// map is shared: where occluders overlap as seen from the sun, each one's light is filtered by all their contents.
const int kLensSamples = 48;
const float kTraceExtent = 3.0; // receivers traced out to this many radii off the axis,
const float kTraceFade = 2.5;   // the occluder's effect fading out from here

// Sun transmittance map at the world point `p` (the shadow map's near view, or the bounds' without one).
vec3 sun_transmittance_at(vec3 p)
{
    const vec2 uv = (pc.frame.sun_near_view_projection * vec4(p, 1.0)).xy * 0.5 + 0.5;
    return textureLod(sun_transmittance, uv, 0.0).rgb;
}

// The sun transmittance map seen by a blurred ring of light that entered the sphere (centre `centre`) at distance
// `entry` off the sun axis. The receiver gets the ring's light from around it weighted exp(spread cos φ) (φ from
// `toward`, its direction): from one direction where the spread is large (the pattern stays sharp), from all of the
// ring as it shrinks (near the axis), so the tint is continuous across the axis.
const float kRingSpreadDirectional = 32.0; // beyond, the neighbouring directions' weights are below 1e-4
vec3 ring_transmittance(vec3 centre, vec3 toward, vec3 l, float entry, float spread)
{
    if (spread >= kRingSpreadDirectional) {
        return sun_transmittance_at(centre + toward * entry);
    }
    const vec3 across = cross(l, toward);
    vec3 sum = vec3(0.0);
    float weights = 0.0;
    for (int j = 0; j < 8; ++j) {
        const float phi = float(j) * (kPi / 4.0);
        const float weight = exp(spread * (cos(phi) - 1.0));
        sum += weight * sun_transmittance_at(centre + (cos(phi) * toward + sin(phi) * across) * entry);
        weights += weight;
    }
    return sum / weights;
}

// Exponentially scaled modified Bessel function of order 0, I0(x) e^-x for x >= 0 (Abramowitz and Stegun 9.8.1,
// 9.8.2): a ring of radius r0 blurred by a 2D Gaussian of width w has density exp(-(r - r0)² / 2w²) × this at
// x = r r0 / w², over 2π w² (exact; the scaling keeps it finite for thin, large rings).
float bessel_i0_scaled(float x)
{
    if (x < 3.75) {
        const float t = (x / 3.75) * (x / 3.75);
        return exp(-x) *
               (1.0 + t * (3.5156229 + t * (3.0899424 + t * (1.2067492 + t * (0.2659732 + t * (0.0360768 +
                                                                                                  t * 0.0045813))))));
    }
    const float t = 3.75 / x;
    return (0.39894228 +
            t * (0.01328592 +
                 t * (0.00225319 +
                      t * (-0.00157565 +
                           t * (0.00916281 +
                                t * (-0.02057706 + t * (0.02635537 + t * (-0.01647633 + t * 0.00392377)))))))) /
           sqrt(x);
}

// Where the sunlight entering a sphere (radius 1, index `ior`) at impact parameter b crosses the plane at distance
// `d` (in radii) behind its centre: the signed offset from the axis (negative: on the other side, past the crossing),
// or a large value if it leaves too steeply to reach it. Entry at polar angle θi from the sun's direction, refracted
// by θi - θt, out through the point at θi + π - 2θt, deviated 2(θi - θt) in all. Where the plane cuts the sphere before
// the exit (a receiver beside the ball), the ring is where it is inside the glass at that plane: it moves on
// continuously into its landing once it has left (placing it unbent instead jumped at its exit plane, a straight edge
// across the shadow beside the ball). With n = 1 that is b, so the rings still give back the disc's coverage.
float sphere_landing(float b, float ior, float d)
{
    const float theta_i = asin(b);
    const float theta_t = asin(b / ior);
    const float deviation = 2.0 * (theta_i - theta_t);
    const float exit_angle = theta_i + kPi - 2.0 * theta_t;
    const float to_plane = cos(exit_angle) + d; // along the axis, from the exit point to the plane
    if (to_plane <= 0.0) {
        return b - tan(theta_i - theta_t) * (cos(theta_i) + d); // inside the glass: from the entry point at height cos θi
    }
    if (cos(deviation) <= 0.05) {
        return 1e6;
    }
    return sin(exit_angle) - tan(deviation) * to_plane;
}

// The rings land on the plane through `position` facing the sun: exact for a floor, but on a vertical receiver
// (a peg's side beside the marble) the planar projection paints a solid dark blob where a real glass ball would
// throw a soft, spread-out dimming. Fade the whole effect out as the receiver turns away from horizontal, so
// vertical surfaces keep their direct sun and floors keep the caustic (HANDBOOK A-066).
vec3 sun_occlusion(vec3 position, vec3 n, vec3 l)
{
    const float receiver = smoothstep(0.0, 0.6, n.y);
    if (receiver <= 0.0) {
        return vec3(1.0);
    }
    vec3 light = vec3(1.0);
    const int count = min(int(pc.frame.shadow.y), kMaxSunOccluders);
    for (int i = 0; i < count; ++i) {
        const vec4 sphere = pc.frame.occluder_spheres[i];
        const vec4 glass = pc.frame.occluder_glass[i];
        const float radius = sphere.w;
        const vec3 to_centre = sphere.xyz - position;
        const float d = dot(to_centre, l);
        if (radius <= 0.0 || d <= 0.0 || dot(to_centre, to_centre) <= radius * radius) {
            continue; // empty, on the sun's side of the receiver, or around it
        }
        const vec3 lateral = d * l - to_centre; // from the sun axis through the centre to the receiver
        const float rho = length(lateral);
        const float blur = max(kSunSinRadius * d, pc.frame.occluder_lens[i].x * radius); // edges' half width
        // Direct light: 1 minus the disc's coverage, blurred like the refracted rings (the same rings, unbent), so with
        // n = 1 and clear glass the two add up to exactly 1 across the rim.
        float covered = 0.0;
        vec3 refracted = vec3(0.0);
        if (rho < kTraceExtent * radius) { // the disc's blur and refracted light further out are faded out below
            const vec3 axis = abs(l.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0); // not parallel to l
            const vec3 outward = rho > 1e-6 * radius ? lateral / rho : normalize(cross(l, axis));
            const float rho_r = rho / radius; // in radii from here on
            // Gaussian width of a disc of radius `blur` seen across its edge: half its radius.
            const float blur_r = 0.5 * blur / radius;
            const float d_r = d / radius;
            const float step_b = 1.0 / float(kLensSamples);
            float previous = 0.0; // landing of the previous valid ring (the axis for the first)
            bool has_previous = true;
            const float straight_width = max(blur_r, 0.75 * step_b);
            for (int k = 0; k < kLensSamples; ++k) {
                const float b = (float(k) + 0.5) * step_b;
                const float straight_offset = rho_r - b;
                if (abs(straight_offset) <= 4.0 * straight_width) {
                    covered += b * step_b / (straight_width * straight_width) *
                               exp(-straight_offset * straight_offset / (2.0 * straight_width * straight_width)) *
                               bessel_i0_scaled(rho_r * b / (straight_width * straight_width));
                }
                const float landing = sphere_landing(b, glass.a, d_r);
                if (landing > 1e5) {
                    has_previous = false; // the next valid ring gets the blur floor alone
                    continue;
                }
                const float spacing = has_previous ? abs(landing - previous) : 0.0;
                previous = landing;
                has_previous = true;
                const float ring = abs(landing);
                const float width = max(blur_r, 0.75 * spacing); // wide enough that the rings blend
                const float offset = rho_r - ring;
                if (abs(offset) > 4.0 * width) {
                    continue;
                }
                const float fresnel = fresnel_dielectric(sqrt(1.0 - b * b), glass.a);
                const float sin_t = b / glass.a;
                vec3 transmitted = (1.0 - fresnel) * (1.0 - fresnel) * pow(glass.rgb, vec3(sqrt(1.0 - sin_t * sin_t)));
                const float spread = rho_r * ring / (width * width); // von Mises concentration of the ring's light
                if (pc.frame.shadow.x > 0.0) { // the map covers the shadow bounds
                    const float side = landing < 0.0 ? -1.0 : 1.0; // past the crossing, light comes from the far side
                    transmitted *= ring_transmittance(sphere.xyz, outward * side, l, b * radius, spread);
                }
                // The ring's sunlight (area 2π b db, irradiance 1) blurred over its landing ring.
                const float density = b * step_b / (width * width) * exp(-offset * offset / (2.0 * width * width)) *
                                      bessel_i0_scaled(spread);
                refracted += transmitted * density;
            }
        }
        // Near the axis the rings' sum overshoots the disc's coverage of 1 (sampling); dividing both by it keeps clear
        // glass at exactly 1.
        const float overshoot = max(covered, 1.0);
        // Far receivers can get rim light out to the trace's extent: fade the effect out before it, not a hard edge.
        const float fade = 1.0 - smoothstep(kTraceFade * radius, kTraceExtent * radius, rho);
        light *= mix(vec3(1.0), (1.0 - covered / overshoot) + refracted / overshoot, fade);
    }
    return mix(vec3(1.0), light, receiver);
}

vec3 sun_occlusion(vec3 position, vec3 l)
{
    return sun_occlusion(position, vec3(0.0, 1.0, 0.0), l);
}

// How much of the environment's light reaches a surface point past what surrounds it. The sun isn't included.
struct AmbientVisibility {
    vec3 diffuse;   // share of the irradiance, per channel
    vec3 direction; // unit direction the irradiance is read along: the mean unblocked one (the normal in the open)
    float specular; // share of the reflected environment
};

// The screen-space ambient occlusion at this pixel: 1 without it, as in the reflection probe's own views. For opaque
// surfaces: a transparent one would read what lies behind it.
float screen_ambient()
{
    return pc.frame.shadow.z > 0.0 && !probe_capturing()
               ? texelFetch(screen_occlusion, ivec2(gl_FragCoord.xy), 0).r
               : 1.0;
}

AmbientVisibility open_ambient(vec3 n)
{
    return AmbientVisibility(vec3(1.0), n, 1.0);
}

// Ambient light left at `position` (unit normal `n`) beside the frame's sun occluders, glass balls: a contact shadow.
// A ball (radius R, centre at distance d) fills cos(angle to its centre) (R / d)^2 of the cosine-weighted hemisphere,
// exact while it is above the point's horizon, as for a ball on a floor. It passes light, filtered by its tint and, on
// about half of the paths, its contents, less the reflection at its two surfaces (~8% each, averaged over angles).
const float kBallContentsShare = 0.5;
const float kBallSurfacesPass = 0.85;
vec3 ball_ambient(vec3 position, vec3 n)
{
    vec3 light = vec3(1.0);
    const int count = min(int(pc.frame.shadow.y), kMaxSunOccluders);
    for (int i = 0; i < count; ++i) {
        const vec4 sphere = pc.frame.occluder_spheres[i];
        const vec4 glass = pc.frame.occluder_glass[i];
        const vec3 to_centre = sphere.xyz - position;
        const float d2 = max(dot(to_centre, to_centre), 1e-8);
        if (sphere.w <= 0.0 || glass.a <= 1.0) {
            continue; // empty, or optically neutral
        }
        const float filled = clamp(dot(n, to_centre) * inversesqrt(d2) * sphere.w * sphere.w / d2, 0.0, 1.0);
        const vec3 contents = pc.frame.occluder_lens[i].yzw; // black: none
        const float share = any(greaterThan(contents, vec3(0.0))) ? kBallContentsShare : 0.0;
        const vec3 passed = kBallSurfacesPass * glass.rgb * mix(vec3(1.0), contents, share);
        light *= 1.0 - filled * (1.0 - passed);
    }
    return light;
}

// Ambient light reflected towards v: diffuse and specular image-based lighting, under the clear coat if any. The coat
// reflects its directional albedo strength * (0.04 A + B) (from the BRDF LUT at its own roughness) of the environment
// and passes the rest to the base layer.
vec3 image_based_light(Material m, ClearCoat coat, vec3 n, vec3 v, AmbientVisibility visibility)
{
    const float n_dot_v = clamp(dot(n, v), 1e-4, 1.0);
    const float roughness = clamp(m.roughness, kMinRoughness, 1.0);
    const vec3 f0 = mix(vec3(kDielectricF0), m.albedo, m.metallic);
    const vec3 r = reflect(-v, n);

    const vec2 ab = textureLod(brdf_lut, vec2(n_dot_v, roughness), 0.0).rg;
    const float mips = float(textureQueryLevels(specular_cube));
    // Diffuse: light bouncing between the surfaces brings some back in their colour (Jimenez et al. 2016). Specular: the
    // part of the lobe left open, from the visibility, the angle and the roughness (Lagarde and de Rousiers 2014).
    // At least the image's smallest step: at 0 a pure white surface would divide 0 by 0.
    const float open = max(screen_ambient(), 1.0 / 255.0);
    const vec3 bounced = open / (1.0 - m.albedo * (1.0 - open));
    const float coat_roughness = clamp(coat.roughness, kMinRoughness, 1.0);
    const vec2 mirrored = visibility.specular *
                          clamp(pow(vec2(n_dot_v + open), exp2(-16.0 * vec2(roughness, coat_roughness) - 1.0)) - 1.0 + open,
                                0.0, 1.0);
    const vec3 radiance = textureLod(specular_cube, r, roughness * (mips - 1.0)).rgb * mirrored.x;
    const vec3 irradiance = textureLod(irradiance_cube, visibility.direction, 0.0).rgb * visibility.diffuse * bounced;

    // Single scattering f0 * A + B; the energy it misses (1 - A - B) comes back as multiple scattering, tinted by
    // the average Fresnel, and diffuse gets what neither reflects.
    const vec3 single = f0 * ab.x + ab.y;
    const float missing = 1.0 - (ab.x + ab.y);
    const vec3 f_average = f0 + (1.0 - f0) / 21.0;
    const vec3 multiple = single * f_average / (1.0 - missing * f_average) * missing;
    const vec3 diffuse = m.albedo * (1.0 - m.metallic) * (1.0 - single - multiple);
    const vec3 base = single * radiance + (multiple + diffuse) * irradiance;
    if (coat.strength <= 0.0) {
        return base;
    }
    const vec2 coat_ab = textureLod(brdf_lut, vec2(n_dot_v, coat_roughness), 0.0).rg;
    const float coat_reflectance = coat.strength * (kDielectricF0 * coat_ab.x + coat_ab.y);
    const vec3 coat_radiance =
        textureLod(specular_cube, r, coat_roughness * (mips - 1.0)).rgb * mirrored.y;
    return base * (1.0 - coat_reflectance) + coat_reflectance * coat_radiance;
}

vec3 image_based_light(Material m, ClearCoat coat, vec3 n, vec3 v)
{
    return image_based_light(m, coat, n, v, open_ambient(n));
}

// Sunlight reaching the surface point `position` (unit normal `n`) along l: its color past the shadow map and the sun
// occluders.
vec3 sun_light(vec3 position, vec3 n, vec3 l)
{
    return pc.frame.sun_color.rgb * sun_visibility(position, n, l) * sun_occlusion(position, n, l);
}

// Light leaving the surface point `position` (world space, unit normal `n`) towards the camera: the sun, shadowed by
// the shadow map and the sun occluders, plus image-based ambient light.
vec3 shade_surface(Material m, ClearCoat coat, vec3 position, vec3 n, AmbientVisibility visibility)
{
    const vec3 l = pc.frame.sun_direction.xyz;
    const vec3 v = normalize(pc.frame.camera_position.xyz - position);
    const vec3 direct = brdf_directional_coated(m, coat, n, v, l, kSunSinRadius) * sun_light(position, n, l);
    return direct + image_based_light(m, coat, n, v, visibility);
}

vec3 shade_surface(Material m, ClearCoat coat, vec3 position, vec3 n)
{
    return shade_surface(m, coat, position, n, open_ambient(n));
}

// ---- Local reflections ---------------------------------------------------------------------------------------------
// The environment cube holds the sky, not the scene, so a mirror-like surface would reflect a dark, empty ground where
// it should see the floor it stands on and the marble beside it (HANDBOOK A-054). With the reflection probe
// enabled (PLAN 10.2g) the probe image is that reflection: box-projected for the scene at large, and for a glass
// sphere the ray meets, sampled along the direction the capture saw it from, so the marble shows its swirl
// instead of a flat contents average. The analytic proxies below are the probe-disabled path (and, for sphere
// hits, the stale-marble fallback): sharp reflections trace their ray against them, nearest first:
//   - the frame's glass spheres (the sun occluders): a smooth dielectric ball, reflecting the environment with exact
//     Fresnel and a glint of the sun, and passing the rest, tinted over its chord, from behind it (straight through:
//     the ball's lens inversion isn't traced);
//   - a horizontal ground plane given by the material (height, Lambertian albedo, reach): lit by the sun through the
//     shadow map and the sun occluders (so shadows and the marble's caustic show in the reflection) and by the
//     ambient irradiance, fading back to the environment towards `reach`. The proxy is a flat colour with none of the
//     floor's detail, so keep the reach short: it reads as a reflection only near the contact. Seen through or in a
//     sphere, the reach counts from where the ray leaves it (a marble rests on the floor), not from the reflecting
//     surface. Optically neutral spheres (index 1, untinted) are invisible and skipped.
// Rays that hit neither see the environment as before.

struct GroundProxy {
    float height; // world Y of the plane
    vec3 albedo;  // linear, Lambertian
    float reach;  // metres from the reflecting point the plane is trusted to; <= 0: no ground
};

const GroundProxy kNoGround = GroundProxy(0.0, vec3(0.0), 0.0);

// Distance along the unit ray origin + t r to the ground plane, or a negative value if it doesn't reach it.
float ground_distance(GroundProxy g, vec3 origin, vec3 r)
{
    if (g.reach <= 0.0 || r.y > -1e-4 || origin.y < g.height) {
        return -1.0;
    }
    return (g.height - origin.y) / r.y;
}

// Radiance leaving the ground plane at `p` (diffuse, towards any direction).
vec3 ground_radiance(GroundProxy g, vec3 p)
{
    const vec3 up = vec3(0.0, 1.0, 0.0);
    const vec3 l = pc.frame.sun_direction.xyz;
    const vec3 sun = sun_light(p, up, l) * max(l.y, 0.0) / kPi;
    return g.albedo * (sun + textureLod(irradiance_cube, up, 0.0).rgb);
}

// What the ray origin + t r sees past the spheres: the ground (faded towards its reach) or `environment`.
// A downward ray with no ground proxy sees the cube's dark lower hemisphere: materials whose reflections
// should mirror a floor pass a ground proxy for it (metal does, as the march's miss fallback, A-066), rather
// than the environment being brightened for everyone -- extending the horizon downwards made pegs pale
// matte grey-blue, reflecting sky where the wooden floor should be (G-037 re-look).
vec3 ground_or_environment(GroundProxy g, vec3 origin, vec3 r, float travelled, vec3 environment)
{
    const float t = ground_distance(g, origin, r);
    if (t < 0.0) {
        return environment;
    }
    const float fade = 1.0 - smoothstep(0.5 * g.reach, g.reach, travelled + t);
    return mix(environment, ground_radiance(g, origin + t * r), fade);
}

// Radiance a glass sphere (centre `centre`, radius `radius`, transmittance per diameter `tint`, index `ior`) sends
// back along -r from the point `p` where the ray origin + t r meets it.
vec3 glass_sphere_radiance(vec3 centre, float radius, vec3 tint, float ior, vec3 contents, vec3 p, vec3 r,
                           GroundProxy g)
{
    const vec3 ns = normalize(p - centre);
    const float cos_i = clamp(-dot(r, ns), 0.0, 1.0);
    const float fresnel = fresnel_dielectric(cos_i, ior);
    const vec3 reflected = reflect(r, ns);
    const vec3 l = pc.frame.sun_direction.xyz;
    // Smooth glass: the sun's glint (GGX at the minimum roughness, widened to the sun's disk, with the sphere's own
    // exact Fresnel, so a clear ior-1 sphere stays invisible), the environment mirrored.
    vec3 glint = vec3(0.0);
    const float n_dot_l = dot(ns, l);
    if (n_dot_l > 0.0) {
        const vec3 h = normalize(l - r);
        const float alpha = max(kMinRoughness * kMinRoughness, kSunSinRadius);
        glint = d_ggx(max(dot(ns, h), 0.0), alpha) * v_smith_ggx_correlated(max(cos_i, 1e-4), n_dot_l, alpha) *
                fresnel_dielectric(max(dot(-r, h), 0.0), ior) * n_dot_l * pc.frame.sun_color.rgb *
                sun_visibility(p, ns, l);
    }
    const vec3 mirrored =
        fresnel * ground_or_environment(g, p, reflected, 0.0, textureLod(specular_cube, reflected, 0.0).rgb);
    // Through the ball: two surfaces, the tint over the refracted chord (2 R cos θt; tint is per diameter), and what
    // lies behind it along the unbent ray.
    const float sin_t = sqrt(1.0 - cos_i * cos_i) / ior;
    const float cos_t = sqrt(max(1.0 - sin_t * sin_t, 0.0));
    const float straight = 2.0 * max(dot(centre - p, r), 0.0);
    const vec3 behind =
        ground_or_environment(g, p + r * straight, r, 0.0, textureLod(specular_cube, r, 0.0).rgb);
    // The ball's contents (a marble's swirl ribbons, as their average colour; black: none): seen through the
    // glass they cover much of the disc, lit by the sun and ambient like a diffuse surface. Without them the
    // proxy is clear glass over whatever is behind, and a green marble reflected in a peg read as a pale grey
    // oval (G-037 re-look). A fixed coverage, not the ribbons themselves: the proxy has no orientation.
    const float coverage = 0.6 * step(0.001, max(contents.r, max(contents.g, contents.b)));
    const vec3 contents_radiance =
        contents * (textureLod(irradiance_cube, vec3(0.0, 1.0, 0.0), 0.0).rgb +
                    pc.frame.sun_color.rgb * max(l.y, 0.0) / kPi);
    const vec3 through = mix(pow(tint, vec3(cos_t)) * behind, contents_radiance, coverage);
    return glint + mirrored + (1.0 - fresnel) * (1.0 - fresnel) * through;
}

// What a screen-space reflection march found (screen_reflection.glsl): the copied scene's radiance where the ray
// landed, the confidence to blend it in with (0: no hit, or nothing trustworthy), and how far along the ray the hit
// is, so a nearer glass sphere still wins over it. Materials that don't march pass kNoScreenReflection.
// validated_hit is false for screen_reflection.glsl's bottom-exit fallback: its radiance is the copy's bottom row
// clamped, a stand-in for the floor just below the frame, and its distance is only where the ray left the screen,
// not a surface distance — so it fills in where no sphere was hit but never wins over one. floor_exit is the
// other bottom exit: the copy's bottom row there is sky (the cloud sea below a platform edge, G-045), so the
// march found no floor sample at all and radiance is meaningless; the conductor path below substitutes the
// material's ground proxy at the ray's analytic plane crossing, over the probe only (probe-disabled, the local
// reflection already is that ground proxy, so nothing changes there).
struct ScreenReflection {
    vec3 radiance;
    float confidence;
    float distance;
    bool validated_hit;
    bool floor_exit;
};

const ScreenReflection kNoScreenReflection = ScreenReflection(vec3(0.0), 0.0, 1e30, false, false);

// A local reflection and how far along the ray its glass sphere is (1e30: none), for comparing with a
// screen-space hit's distance.
struct LocalReflection {
    vec3 radiance;
    float sphere_distance;
};

// The probe is one image, captured beside the marble: it holds for surfaces near its anchor only. From far away the
// parallax box points rays at the marble's surroundings, and at the marble itself, which is huge in the image: every
// distant peg mirrored it and flickered as it rolled. Metres from the anchor over which a surface's
// reflection goes from the probe to calm_reflection().
const float kProbeNear = 3.5;
const float kProbeFar = 8.0;

// What a ray sees without the probe: the environment, and below the horizon the material's floor wherever it meets it.
// Doesn't change as the marble moves.
vec3 calm_reflection(GroundProxy g, vec3 r, vec3 environment)
{
    if (g.reach <= 0.0) {
        return environment;
    }
    const vec3 floor_light = pc.frame.sun_color.rgb * max(pc.frame.sun_direction.y, 0.0) / kPi +
                             textureLod(irradiance_cube, vec3(0.0, 1.0, 0.0), 0.0).rgb;
    // The floor's own sheen: varnished, it mirrors the sky at the shallow angles a peg's side sees it at.
    const float sheen = fresnel_dielectric(clamp(-r.y, 0.0, 1.0), 1.5);
    const vec3 sky = textureLod(specular_cube, vec3(r.x, abs(r.y), r.z), 3.0).rgb;
    return mix(mix(g.albedo * floor_light, sky, sheen), environment, smoothstep(-0.08, 0.04, r.y));
}

// How much of the probe's image in the unit direction `dir` from its anchor is the marble (1) or its surroundings (0),
// with a soft rim about as wide as the image's blur.
float probe_marble_cover(vec3 dir)
{
    const vec3 to_marble = pc.frame.probe_marble.xyz - pc.frame.probe_position.xyz;
    const float distance = length(to_marble);
    const float radius = pc.frame.probe_marble.w;
    if (radius <= 0.0 || distance <= radius) {
        return 0.0;
    }
    const float disc = asin(radius / distance);
    const float angle = acos(clamp(dot(dir, to_marble / distance), -1.0, 1.0));
    return 1.0 - smoothstep(disc, disc + 0.12, angle);
}

// Radiance reaching `origin` along the unit reflection ray r. Probe enabled: the probe image (probe_reflection()),
// fading to calm_reflection() away from its anchor and where the image shows the marble but the ray misses it, except
// where the ray meets a glass sphere nearer than the ground plane: that hit keeps the probe radiance
// sampled from the capture anchor towards the hit point -- the direction the capture saw the marble along, with
// its swirl -- while the capture is fresh, and the analytic contents proxy once it is stale (probe_stale()) or
// the hit falls outside the recorded disc shrunk by the capture's travel (the rim guard: a moved marble's far
// rim would otherwise sample the background behind where it was, and still outrank a screen-space hit). The
// sphere distance is reported either way, so a screen-space floor hit behind the marble never wins over it (the
// marble is not in the scene copy). Probe disabled: the nearest glass sphere or the ground, else `environment`
// (the prefiltered cube's value for r at the surface's perceptual `roughness`), exactly as before the probe.
// The spheres' sharp image fades out from roughness 0.25 to 0.6, where a blurred ball would barely show; the
// ground is smooth enough already.
LocalReflection local_reflection_detail(vec3 origin, vec3 r, float roughness, GroundProxy g, vec3 environment)
{
    float nearest = 1e30;
    int hit = -1;
    const int count = min(int(pc.frame.shadow.y), kMaxSunOccluders);
    for (int i = 0; i < count; ++i) {
        const vec4 sphere = pc.frame.occluder_spheres[i];
        const vec3 to_centre = sphere.xyz - origin;
        const float along = dot(to_centre, r);
        const float miss2 = dot(to_centre, to_centre) - along * along;
        const float r2 = sphere.w * sphere.w;
        const vec4 glass = pc.frame.occluder_glass[i];
        const vec3 contents = pc.frame.occluder_lens[i].yzw;
        const bool neutral = abs(glass.a - 1.0) < 1e-4 && all(greaterThan(glass.rgb, vec3(1.0 - 1e-4))) &&
                             all(lessThanEqual(contents, vec3(0.001)));
        if (sphere.w <= 0.0 || neutral || along <= 0.0 || miss2 >= r2 || dot(to_centre, to_centre) <= r2) {
            continue; // empty, optically neutral (invisible), behind, missed, or around the origin
        }
        const float t = along - sqrt(r2 - miss2);
        if (t < nearest) {
            nearest = t;
            hit = i;
        }
    }
    const float ground = ground_distance(g, origin, r);
    const float sharpness = 1.0 - smoothstep(0.25, 0.6, roughness);
    const bool sphere_hit = hit >= 0 && (ground < 0.0 || nearest < ground) && sharpness > 0.0;
    if (probe_enabled()) {
        const float far = smoothstep(kProbeNear, kProbeFar, distance(origin, pc.frame.probe_position.xyz));
        // The marble shows only where the ray really meets it (sphere_hit, below).
        const float trust = (1.0 - far) * (1.0 - probe_marble_cover(probe_direction(origin, r)));
        const vec3 calm = calm_reflection(g, r, environment);
        // Sampled for every pixel: its derivatives must not depend on a branch.
        const vec3 base = mix(calm, probe_reflection(origin, r, roughness), trust);
        if (!sphere_hit) {
            return LocalReflection(base, 1e30);
        }
        const vec3 hit_point = origin + nearest * r;
        const vec3 anchor = pc.frame.probe_position.xyz;
        const vec3 recorded = pc.frame.probe_marble.xyz;
        const float radius = pc.frame.probe_marble.w;
        const float travel = pc.frame.probe_box_half_extents.w;
        const vec3 to_recorded = recorded - anchor;
        const float centre_distance = length(to_recorded);
        // Trusted only inside the recorded disc shrunk by the capture's travel: every face's marble disc is
        // displaced by at most the travel from the recorded centre, so a direction inside the shrunk disc is
        // inside every face's captured disc. No recorded marble (radius 0) trusts nothing.
        bool trusted = !probe_stale() && radius > 0.0 && centre_distance > 0.0;
        if (trusted) {
            const float disc = asin(clamp(max(radius - travel, 0.0) / centre_distance, 0.0, 1.0));
            const float angle = acos(clamp(dot(normalize(hit_point - anchor), to_recorded / centre_distance),
                                           -1.0, 1.0));
            trusted = angle <= disc;
        }
        vec3 ball;
        if (trusted) {
            ball = textureLod(probe_cube, hit_point - anchor, probe_lod(roughness)).rgb;
        } else {
            const vec4 sphere = pc.frame.occluder_spheres[hit];
            const vec4 glass = pc.frame.occluder_glass[hit];
            ball = glass_sphere_radiance(sphere.xyz, sphere.w, glass.rgb, glass.a,
                                         pc.frame.occluder_lens[hit].yzw, hit_point, r, g);
        }
        return LocalReflection(mix(base, ball, sharpness), nearest);
    }
    const vec3 past_spheres = ground_or_environment(g, origin, r, 0.0, environment);
    if (sphere_hit) {
        const vec4 sphere = pc.frame.occluder_spheres[hit];
        const vec4 glass = pc.frame.occluder_glass[hit];
        const vec3 ball = glass_sphere_radiance(sphere.xyz, sphere.w, glass.rgb, glass.a,
                                                pc.frame.occluder_lens[hit].yzw, origin + nearest * r, r, g);
        return LocalReflection(mix(past_spheres, ball, sharpness), nearest);
    }
    return LocalReflection(past_spheres, 1e30);
}

vec3 local_reflection(vec3 origin, vec3 r, float roughness, GroundProxy g, vec3 environment)
{
    return local_reflection_detail(origin, r, roughness, g, environment).radiance;
}

// The direction a conductor's image-based reflection reads along: reflect(-v, n) with the normal bent for
// anisotropy (McAuley 2019, Filament, in image_based_light_conductor() below). A reflective material marches its
// screen-space reflection along the same direction, so the two agree about where the reflection comes from.
vec3 conductor_reflection_vector(Conductor m, vec3 n, vec3 t, vec3 v)
{
    const float roughness = clamp(m.roughness, kMinRoughness, 1.0);
    const float anisotropy = clamp(m.anisotropy, -1.0, 1.0);
    const vec3 smooth_direction = anisotropy >= 0.0 ? cross(n, t) : t;
    const vec3 across = cross(smooth_direction, v);
    const vec3 anisotropic_normal = cross(across, smooth_direction);
    const float bend = abs(anisotropy) * clamp(5.0 * roughness, 0.0, 1.0);
    const vec3 bent = length(anisotropic_normal) > 1e-4 ? normalize(mix(n, normalize(anisotropic_normal), bend)) : n;
    return reflect(-v, bent);
}

// Ambient light a conductor reflects towards v (brdf.glsl's Conductor, tangent `t`). The split sum with F82: the
// single-scattering integral is f0 A + B - a C (the BRDF LUT's third channel), the multiple scattering compensation
// uses its hemispherical average f0 + (1 - f0) / 21 - a / 126. Anisotropy reads the prefiltered (isotropic)
// environment along a bent reflection vector (McAuley 2019, Filament): the normal leans towards the plane of the
// smoother direction and v, by up to |anisotropy|, so reflections stretch along the rougher direction like the sun's
// highlight. The LUT and the mip use the base roughness. The reflection ray then meets the local proxies (above).
vec3 image_based_light_conductor(Conductor m, vec3 position, vec3 n, vec3 t, vec3 v, GroundProxy ground,
                                 ScreenReflection screen)
{
    const float n_dot_v = clamp(dot(n, v), 1e-4, 1.0);
    const float roughness = clamp(m.roughness, kMinRoughness, 1.0);
    const vec3 r = conductor_reflection_vector(m, n, t, v);

    const vec3 abc = textureLod(brdf_lut, vec2(n_dot_v, roughness), 0.0).rgb;
    const float mips = float(textureQueryLevels(specular_cube));
    const LocalReflection local = local_reflection_detail(
        position, r, roughness, ground, textureLod(specular_cube, r, roughness * (mips - 1.0)).rgb);
    // The screen-space hit fills in where it is confident, over the probe image (or, probe disabled, the
    // proxies and environment), unless a glass sphere is nearer along the ray: the marble isn't in the scene
    // copy, so the march would otherwise reflect the floor through it. A bottom-exit fallback (not
    // validated_hit) has no surface distance to compare, so any sphere hit wins over it. With the probe
    // enabled it blends only on downward rays, where it is the floor below the frame: the probe's own image
    // of that floor is occluded by the reflecting peg itself when the anchor sits behind it, which read as a
    // pale band down the peg's camera-facing side (G-044), while the copy's bottom row is that floor for
    // real. Any other unvalidated sample stays gated off over the probe. Probe disabled, the fallback keeps
    // its pre-probe role over the proxies and environment.
    const bool sphere_wins = local.sphere_distance < 1e30 &&
                             (!screen.validated_hit || local.sphere_distance < screen.distance);
    const bool unvalidated_over_probe = probe_enabled() && !screen.validated_hit && r.y >= -0.05;
    // A floor exit (above) carries no radiance: over the probe, on a downward ray, it is the ground proxy at
    // the analytic plane crossing, faded by the proxy's reach as ground_or_environment() fades it, so a ray
    // whose floor would be metres past the platform edge keeps the probe's cloud sea. Anywhere else (probe
    // disabled, no proxy, plane out of reach) it contributes nothing, exactly the miss it replaces.
    vec3 screen_radiance = screen.radiance;
    float screen_confidence = screen.confidence;
    if (screen.floor_exit) {
        const float t = ground_distance(ground, position, r);
        if (probe_enabled() && r.y < -0.05 && t >= 0.0) {
            screen_radiance = ground_radiance(ground, position + t * r);
            screen_confidence *= 1.0 - smoothstep(0.5 * ground.reach, ground.reach, t);
        } else {
            screen_confidence = 0.0;
        }
    }
    const float screen_weight =
        sphere_wins || unvalidated_over_probe ? 0.0 : clamp(screen_confidence, 0.0, 1.0);
    const vec3 radiance = mix(local.radiance, screen_radiance, screen_weight);
    const vec3 irradiance = textureLod(irradiance_cube, n, 0.0).rgb;
    const vec3 a = f82_factor(m.f0, m.f82_tint);
    const vec3 single = m.f0 * abc.x + abc.y - a * abc.z;
    const float missing = 1.0 - (abc.x + abc.y);
    const vec3 f_average = m.f0 + (1.0 - m.f0) / 21.0 - a / 126.0;
    const vec3 multiple = single * f_average / (1.0 - missing * f_average) * missing;
    return single * radiance + multiple * irradiance;
}

// shade_surface() for a conductor with unit tangent `t` perpendicular to `n`. Its reflections see the frame's glass
// spheres and `ground` (kNoGround for none) as local proxies, and `screen` where a screen-space march found the
// scene around it (kNoScreenReflection for materials that don't march).
vec3 shade_conductor(Conductor m, vec3 position, vec3 n, vec3 t, GroundProxy ground, ScreenReflection screen)
{
    const vec3 l = pc.frame.sun_direction.xyz;
    const vec3 v = normalize(pc.frame.camera_position.xyz - position);
    const vec3 direct = brdf_directional_conductor(m, n, t, v, l, kSunSinRadius) * sun_light(position, n, l);
    return direct + image_based_light_conductor(m, position, n, t, v, ground, screen);
}

vec3 shade_conductor(Conductor m, vec3 position, vec3 n, vec3 t, GroundProxy ground)
{
    return shade_conductor(m, position, n, t, ground, kNoScreenReflection);
}
