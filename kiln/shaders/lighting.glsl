// Forward lighting of an opaque surface point in linear HDR, shared by lit.frag and custom material shaders (game
// shaders include it too; HANDBOOK A-042). A material shader computes its surface (Material and ClearCoat) and calls
// shade_surface(), so every material gets the same light:
//   - physically based (GGX) direct light from the sun (brdf.glsl), shadowed through the shadow map with PCF
//     (HANDBOOK A-040) and through transparent sun occluders, analytic glass spheres (HANDBOOK A-044);
//   - image-based ambient light from the environment (HANDBOOK A-039): diffuse irradiance and split-sum specular
//     (prefiltered cube times the BRDF LUT's f0 scale and bias), with multiple-scattering energy compensation
//     (Fdez-Aguera 2019), so rough metals don't lose the energy single-scattering GGX drops. Not shadowed unless the
//     material says how much of it reaches the point (AmbientVisibility).
// Conductors (brdf.glsl's Conductor: anisotropic, F82 Fresnel) take the sun through brdf_directional_conductor() and
// sun_light(), and read the environment along conductor_reflection_vector().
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

// The direction a conductor's image-based reflection reads along: reflect(-v, n) with the normal bent for
// anisotropy (McAuley 2019, Filament): the normal leans towards the plane of the smoother direction and v, by up to
// |anisotropy|, so reflections stretch along the rougher direction like the sun's highlight.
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
