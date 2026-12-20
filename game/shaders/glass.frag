#version 460
#extension GL_GOOGLE_include_directive : require

// Glass marble (HANDBOOK G-007), a transparent material (MaterialPass::Transparent) drawn on a unit icosphere after
// the scene color copy. The view ray is intersected with the analytic sphere (centre and uniform scale from the model
// matrix), so the silhouette and the refraction don't show the mesh's facets. At the hit point, Schlick Fresnel splits
//   - reflection: the environment (mirror sharp) plus the sun's highlight (exact dielectric Fresnel), from
//   - refraction: the ray bends in, crosses the interior in kSteps steps in object space (so the swirl rolls with the
//     ball), gathering swirl ribbons, the milky core and Beer-Lambert absorption, bends out on the far side and fetches
//     what lies behind from the scene color copy (or the environment where the copy can't show it).
// A sphere can't trap light by total internal reflection (the exit angle equals the refracted entry angle), so the
// exit refraction always succeeds; rounding is caught by falling back to the environment.
// pc.params: x = seed (taw::glass_params()), y = index of refraction, z = look strength (0: clear glass, no swirl or
// absorption), w = 1: write the decoded look instead (self tests). pc.color: rgb tints the glass (white: none), a is
// its opacity: below 1 the glass fades into the scene behind its pixel, unrefracted (the race ghost, PLAN 10.7).

#include "lighting.glsl"
#include "scene_inputs.glsl"
#include "hash.glsl"
#include "marble_look.glsl"

layout(location = 0) in vec3 in_world_position;

layout(location = 0) out vec4 out_color;

// Steps across the interior: the longest chord (2 units) is ~0.04 per step, close to a vane's thickness, so vanes
// don't break up into the jitter's noise.
const int kSteps = 48;

vec3 environment(vec3 direction)
{
    return textureLod(specular_cube, direction, 0.0).rgb;
}

// What a ray sees where the scene copy can't tell (off screen, or hidden behind nearer geometry): the
// reflection probe's captured scene where one is bound -- it holds the visible sky and cloud deck the
// lighting environment deliberately doesn't (its below-horizon hemisphere is near-black ground, G-046) --
// else that environment.
vec3 fallback(vec3 origin, vec3 direction)
{
    return probe_enabled() ? probe_reflection(origin, direction, 0.0) : environment(direction);
}

// Distance of `p` in front of the camera along its view axis (what scene depth encodes).
float view_axis_distance(vec3 p)
{
    const vec3 forward = -vec3(pc.frame.view[0][2], pc.frame.view[1][2], pc.frame.view[2][2]);
    return dot(p - pc.frame.camera_position.xyz, forward);
}

bool on_screen(vec4 screen)
{
    return screen.w > 0.0 && all(greaterThanEqual(screen.xy, vec2(0.0))) && all(lessThanEqual(screen.xy, vec2(1.0)));
}

// What the ray from `origin` along `direction` sees, read from the scene copy where it can tell. The ray point starts
// `start` along the ray; its projection's scene depth corrects the ray length, three times, seeking the fixed point
// where the ray lies at the scene's depth. Where that fixed point exists the copy's colour there is the answer. At a
// depth discontinuity -- a platform edge against the sky, the marble's usual backdrop -- it may not: the iteration
// straddles the edge, alternating between the platform's depth and sky, and a hard validation switch then flips
// neighbouring pixels between the copy's wood and the fallback's pale sky along a straight seam through the ball
// (G-048). So every geometry sample along the iteration is kept as a candidate weighted by its depth mismatch
// (full weight within 3%, none past 25%), and the result blends the best candidate with the sky or the fallback:
// edge pixels cross-fade instead of switching. A sky-depth pixel is the visible sky itself (drawn before the
// capture, writing no depth): the copy's colour there is what the ray sees, cloud deck below the horizon included
// -- substituting the lighting environment there made the marble's upper half, whose rays refract down past the
// platform edge into the cloud sea, read dark grey against the bright sky (G-046). Reflections use it too, so the
// rim mirrors the floor rather than the environment's ground.
vec3 trace_scene(vec3 origin, vec3 direction, float start)
{
    if (probe_capturing()) {
        // Inside a reflection-probe capture there is no scene copy to refract through (PLAN 10.2g): the
        // previous capture stands in behind the ball (the environment specular cube before the first capture,
        // bound in its place), and the swirl still gathers over it.
        return textureLod(probe_cube, direction, 0.0).rgb;
    }
    const vec3 forward = -vec3(pc.frame.view[0][2], pc.frame.view[1][2], pc.frame.view[2][2]);
    const float along = dot(direction, forward);
    const float origin_distance = view_axis_distance(origin);
    float ray_length = start;
    vec4 screen = project_to_screen(origin + direction * ray_length);
    vec3 best_colour = vec3(0.0);
    float best_weight = 0.0;
    for (int i = 0; i < 4 && on_screen(screen); ++i) {
        const float scene_distance = view_depth(scene_depth_at(screen.xy));
        // The sky, or a depth this ray can't reach: aim far along it; the next lookup decides.
        float next = 100.0;
        if (scene_distance < 1e29) {
            const float ray_distance = origin_distance + along * ray_length;
            const float mismatch = abs(scene_distance - ray_distance) / max(abs(ray_distance), 0.1);
            const float weight = 1.0 - smoothstep(0.03, 0.25, mismatch);
            if (weight > best_weight) {
                best_weight = weight;
                best_colour = textureLod(scene_color, screen.xy, 0.0).rgb;
            }
            if (abs(along) > 1e-3) {
                const float to_depth = (scene_distance - origin_distance) / along;
                next = to_depth > 0.0 ? to_depth : next;
            }
        }
        if (i == 3) {
            break;
        }
        ray_length = next;
        screen = project_to_screen(origin + direction * ray_length);
    }
    if (on_screen(screen) && view_depth(scene_depth_at(screen.xy)) >= 1e29) {
        // The visible sky along this ray, cross-faded with any platform edge the iteration straddled.
        return mix(textureLod(scene_color, screen.xy, 0.0).rgb, best_colour, best_weight);
    }
    return mix(fallback(origin, direction), best_colour, best_weight);
}

// Interleaved gradient noise (Jimenez 2014): a per-pixel offset of the march, so the steps don't band.
float step_jitter()
{
    return fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
}

void main()
{
    const uint seed = uint(max(pc.params.x, 0.0));
    const MarbleLook look = marble_look(seed);
    if (pc.params.w > 0.5) {
        out_color = vec4(float(look.ribbons), look.twist, look.thickness, float(look.palette));
        return;
    }

    // The analytic sphere: centre and radius from the model matrix (uniform scale of a unit icosphere).
    const vec3 centre = pc.model[3].xyz;
    const float radius = length(pc.model[0].xyz);
    const vec3 eye = pc.frame.camera_position.xyz;
    const vec3 view_dir = normalize(in_world_position - eye);
    const vec3 to_eye = eye - centre;
    const float b = dot(to_eye, view_dir);
    const float discriminant = b * b - (dot(to_eye, to_eye) - radius * radius);
    // The icosphere is inscribed, so every fragment's ray meets the sphere; this guards against rounding.
    const float t_hit = -b - sqrt(max(discriminant, 0.0));
    const vec3 hit = eye + view_dir * t_hit;
    const vec3 n = normalize(hit - centre);

    const float ior = max(pc.params.y, 1.0);
    const float strength = clamp(pc.params.z, 0.0, 1.0);
    const float n_dot_v = clamp(dot(n, -view_dir), 0.0, 1.0);
    const float fresnel = fresnel_dielectric(n_dot_v, ior);

    // Reflection: mirror sharp (the scene where the copy shows it, else the environment), and the sun's highlight
    // (GGX at the sun disk's width).
    vec3 reflected = trace_scene(hit, reflect(view_dir, n), radius) * fresnel;
    const vec3 l = pc.frame.sun_direction.xyz;
    const float n_dot_l = dot(n, l);
    if (n_dot_l > 0.0) {
        const vec3 h = normalize(l - view_dir);
        const float alpha = kSunSinRadius;
        const float specular = d_ggx(max(dot(n, h), 0.0), alpha) *
                               v_smith_ggx_correlated(max(n_dot_v, 1e-4), n_dot_l, alpha) *
                               fresnel_dielectric(max(dot(-view_dir, h), 0.0), ior);
        reflected += specular * n_dot_l * pc.frame.sun_color.rgb * sun_visibility(hit, n, l);
    }

    // Refraction in, then the march through the interior in object space (unit sphere).
    const vec3 inside_dir = refract(view_dir, n, 1.0 / ior);
    const float chord = max(-2.0 * dot(hit - centre, inside_dir), 0.0); // world length to the far side
    const mat3 to_object = transpose(mat3(pc.model)) / (radius * radius); // inverse of rotation × uniform scale
    const vec3 start = to_object * (hit - centre);
    const vec3 step_object = to_object * (inside_dir * (chord / float(kSteps)));
    const float step_length = chord / (float(kSteps) * radius); // object units
    const vec3 absorption = -log(look.tint) * 0.5 * strength;    // per object unit (tint is over a diameter of 2)
    const vec3 sun = pc.frame.sun_color.rgb;

    vec3 transmittance = vec3(1.0);
    vec3 gathered = vec3(0.0);
    if (strength > 0.0) {
        const float jitter = step_jitter();
        for (int i = 0; i < kSteps; ++i) {
            const vec3 q = start + step_object * (float(i) + jitter);
            const MarbleInterior s = marble_interior(look, q);
            // Ribbon light: the colored glass lit by the environment around it and by the sun (wrapped, through the
            // ball), from the direction of this point.
            const vec3 outward = normalize(mat3(pc.model) * q + 1e-6);
            const vec3 light = textureLod(irradiance_cube, outward, 0.0).rgb +
                               sun * ((0.5 + 0.5 * dot(outward, l)) / kPi);
            for (uint ribbon = 0u; s.extent > 0.0 && ribbon < look.ribbons; ++ribbon) {
                const float alpha = 1.0 - exp(-vane_density(look, s, q, ribbon) * step_length * strength);
                gathered += transmittance * alpha * ribbon_color(look, ribbon) * light;
                transmittance *= 1.0 - alpha;
            }
            const float core_alpha = 1.0 - exp(-core_density(look, s) * step_length * strength);
            gathered += transmittance * core_alpha * vec3(0.9) * light;
            transmittance *= (1.0 - core_alpha) * exp(-absorption * step_length);
        }
    }

    // Out through the far side: inward normal there, glass to air.
    const vec3 exit_point = hit + inside_dir * chord;
    const vec3 exit_normal = normalize(centre - exit_point);
    const vec3 out_dir = refract(inside_dir, exit_normal, ior);
    const vec3 behind = dot(out_dir, out_dir) > 0.0 ? trace_scene(exit_point, out_dir, 0.0)
                                                     : fallback(exit_point, reflect(inside_dir, exit_normal));
    // The far side's Fresnel equals the near side's on a sphere, so the background is weighted by (1 - F)².
    const vec3 refracted = (1.0 - fresnel) * (gathered + transmittance * (1.0 - fresnel) * behind);
    vec3 color = (reflected + refracted) * pc.color.rgb;
    const float opacity = clamp(pc.color.a, 0.0, 1.0);
    if (opacity < 1.0) {
        const vec3 straight = texelFetch(scene_color, ivec2(gl_FragCoord.xy), 0).rgb;
        color = mix(straight, color, opacity);
    }
    out_color = vec4(color, 1.0);
}
