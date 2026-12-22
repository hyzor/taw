#version 460
#extension GL_GOOGLE_include_directive : require

// Glass marble (HANDBOOK G-007), a transparent material (MaterialPass::Transparent) drawn on a unit icosphere after
// the scene color copy. The view ray is intersected with the analytic sphere (centre and uniform scale from the model
// matrix), so the silhouette and the refraction don't show the mesh's facets. At the hit point, Schlick Fresnel splits
//   - reflection: the environment (mirror sharp) plus the sun's highlight (exact dielectric Fresnel), from
//   - refraction: the ray bends in, crosses the interior in object space (so the swirl rolls with the ball), gathering
//     the ribbons, core and threads it meets (marble_look.glsl) and Beer-Lambert absorption, bends out on the far side
//     and fetches what lies behind from the scene color copy (or the environment where the copy can't show it).
// A sphere can't trap light by total internal reflection (the exit angle equals the refracted entry angle), so the
// exit refraction always succeeds; rounding is caught by falling back to the environment. What the far side reflects
// back inside is followed once.
// pc.params: x = seed (taw::glass_params()), y = index of refraction, z = look strength (0: clear glass, no swirl or
// absorption), w = 1: write the decoded look instead (self tests). pc.color: rgb tints the glass (white: none), a is
// its opacity: below 1 the glass fades into the scene behind its pixel, unrefracted (the race ghost, PLAN 10.7).

#include "lighting.glsl"
#include "scene_inputs.glsl"
#include "hash.glsl"
#include "marble_look.glsl"

layout(location = 0) in vec3 in_world_position;

layout(location = 0) out vec4 out_color;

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
// `seen_length`: where along the ray the copy's share of the answer lies, `seen`: how large that share is (0: all
// fallback), for disperse().
vec3 trace_scene(vec3 origin, vec3 direction, float start, out float seen_length, out float seen)
{
    float ray_length = start;
    seen_length = start;
    seen = 0.0;
    if (probe_capturing()) {
        // Inside a reflection-probe capture there is no scene copy to refract through (PLAN 10.2g): the
        // previous capture stands in behind the ball (the environment specular cube before the first capture,
        // bound in its place), and the swirl still gathers over it.
        return textureLod(probe_cube, direction, 0.0).rgb;
    }
    const vec3 forward = -vec3(pc.frame.view[0][2], pc.frame.view[1][2], pc.frame.view[2][2]);
    const float along = dot(direction, forward);
    const float origin_distance = view_axis_distance(origin);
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
                seen_length = ray_length;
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
        seen_length = best_weight > 0.5 ? seen_length : ray_length;
        seen = 1.0;
        // The visible sky along this ray, cross-faded with any platform edge the iteration straddled.
        return mix(textureLod(scene_color, screen.xy, 0.0).rgb, best_colour, best_weight);
    }
    seen = best_weight;
    return mix(fallback(origin, direction), best_colour, best_weight);
}

// Where light of one colour leaves the ball and which way, for the view ray `view_dir` entering at `hit` with normal `n`.
struct Exit {
    vec3 point;
    vec3 direction; // zero: it doesn't get out (rounding)
};

Exit leave_ball(vec3 hit, vec3 n, vec3 view_dir, vec3 centre, float ior)
{
    const vec3 inside = refract(view_dir, n, 1.0 / ior);
    const vec3 point = hit + inside * max(-2.0 * dot(hit - centre, inside), 0.0);
    return Exit(point, refract(inside, normalize(centre - point), ior));
}

// Glass bends blue more than red (soda-lime: Abbe number 60). `color` is what green light sees `seen_length` along its
// ray, `seen` of it from the scene copy; red and blue come from the copy where their own rays end, as the difference
// from green's pixel, so what the copy can't show keeps its colour.
const float kAbbe = 60.0;

vec3 disperse(vec3 color, Exit green, Exit red, Exit blue, float seen_length, float seen)
{
    if (probe_capturing() || seen <= 0.0 || dot(red.direction, red.direction) <= 0.0 ||
        dot(blue.direction, blue.direction) <= 0.0) {
        return color;
    }
    const vec4 at_green = project_to_screen(green.point + green.direction * seen_length);
    const vec4 at_red = project_to_screen(red.point + red.direction * seen_length);
    const vec4 at_blue = project_to_screen(blue.point + blue.direction * seen_length);
    if (!on_screen(at_green) || !on_screen(at_red) || !on_screen(at_blue)) {
        return color;
    }
    const vec3 here = textureLod(scene_color, at_green.xy, 0.0).rgb;
    color.r += seen * (textureLod(scene_color, at_red.xy, 0.0).r - here.r);
    color.b += seen * (textureLod(scene_color, at_blue.xy, 0.0).b - here.b);
    return max(color, vec3(0.0));
}

// Sunlight inside the ball at `p` (from the centre, in radii): the ball is a lens, so the light narrows towards a focus
// n / (n - 1) radii behind the side facing the sun (paraxial) and brightens as it does, and leaves the rest of the far
// side dark. xyz: the direction the light comes from, w: brightness relative to the sunlight outside.
vec4 focused_sun(vec3 p, vec3 l, float ior)
{
    const float focus = ior / max(ior - 1.0, 1e-3);
    const float depth = 1.0 - dot(p, l);
    const float narrowing = max(1.0 - depth / focus, 0.1);
    const float entered = length(p - dot(p, l) * l) / narrowing; // distance from the axis where it came in
    const float lit = 1.0 - smoothstep(0.85, 1.05, entered);
    return vec4(normalize(p - l * (1.0 - focus)), lit / (narrowing * narrowing));
}

// What marble_hit() needs of the ray inside the ball, and what it has gathered so far.
struct Inside {
    vec3 start; // object space
    vec3 dir;
    vec3 world_dir;
    vec3 sun;
    vec3 absorption; // per object unit
    float radius;
    float ior;
    float strength;
};
Inside g_inside;
vec3 g_transmittance;
vec3 g_gathered;

// Thin colored glass: lit on the side facing the viewer, and through it from the other.
float marble_hit(float t, vec3 normal, vec3 color, float alpha)
{
    if (alpha > 0.002) {
        const vec3 l = pc.frame.sun_direction.xyz;
        vec3 side = normalize(mat3(pc.model) * normal);
        side = dot(side, g_inside.world_dir) > 0.0 ? -side : side;
        const vec3 p = mat3(pc.model) * (g_inside.start + g_inside.dir * t) / g_inside.radius;
        const vec4 focused = focused_sun(p, l, g_inside.ior);
        const float facing = dot(side, focused.xyz);
        const vec3 light = 0.6 * textureLod(irradiance_cube, side, 0.0).rgb +
                           0.4 * textureLod(irradiance_cube, -side, 0.0).rgb +
                           g_inside.sun *
                               ((0.1 + focused.w * (0.7 * max(facing, 0.0) + 0.45 * max(-facing, 0.0))) / kPi);
        const float covered = alpha * g_inside.strength;
        g_gathered += g_transmittance * exp(-g_inside.absorption * t) * covered * color * light;
        g_transmittance *= 1.0 - covered;
    }
    return g_transmittance.g; // the same in every channel until the glass's tint is applied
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
    float seen_length;
    float seen;
    vec3 reflected = trace_scene(hit, reflect(view_dir, n), radius, seen_length, seen) * fresnel;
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

    // Refraction in, then what the ray crosses inside, in object space (unit sphere).
    const vec3 inside_dir = refract(view_dir, n, 1.0 / ior);
    const float chord = max(-2.0 * dot(hit - centre, inside_dir), 0.0); // world length to the far side
    const mat3 to_object = transpose(mat3(pc.model)) / (radius * radius); // inverse of rotation × uniform scale
    const vec3 start = to_object * (hit - centre);
    const vec3 dir_object = normalize(to_object * inside_dir);
    const vec3 absorption = -log(look.tint) * 0.5 * strength; // per object unit (tint is over a diameter of 2)
    // The sun reaches the inside where it reaches the side of the ball facing it.
    const vec3 sun = pc.frame.sun_color.rgb * sun_visibility(centre + l * radius, l, l);
    // A pixel's width at the marble, in object units (derivatives outside the branch below).
    const float footprint = max(t_hit * max(length(dFdx(view_dir)), length(dFdy(view_dir))) / radius, 1e-4);

    vec3 transmittance = vec3(1.0);
    vec3 gathered = vec3(0.0);
    if (strength > 0.0) {
        g_inside = Inside(start, dir_object, inside_dir, sun, absorption, radius, ior, strength);
        g_transmittance = vec3(1.0);
        g_gathered = vec3(0.0);
        trace_marble(look, start, dir_object, footprint);
        transmittance = g_transmittance;
        gathered = g_gathered;
        transmittance *= exp(-absorption * (chord / radius));
    }

    // Out through the far side: inward normal there, glass to air.
    const vec3 exit_point = hit + inside_dir * chord;
    const vec3 exit_normal = normalize(centre - exit_point);
    const vec3 out_dir = refract(inside_dir, exit_normal, ior);
    vec3 behind;
    if (dot(out_dir, out_dir) > 0.0) {
        behind = trace_scene(exit_point, out_dir, 0.0, seen_length, seen);
        const float spread = 0.5 * (ior - 1.0) / kAbbe;
        const Exit red = leave_ball(hit, n, view_dir, centre, ior - spread);
        const Exit blue = leave_ball(hit, n, view_dir, centre, ior + spread);
        behind = disperse(behind, Exit(exit_point, out_dir), red, blue, seen_length, seen);
    } else {
        behind = fallback(exit_point, reflect(inside_dir, exit_normal));
    }
    // The far side's Fresnel equals the near side's on a sphere, so the background is weighted by (1 - F)².
    vec3 refracted = (1.0 - fresnel) * (gathered + transmittance * (1.0 - fresnel) * behind);
    // The rest reflects inside the far side, crosses the ball again and leaves: a faint inverted second image, and the
    // sun's second glint. What it crosses on the way back is left out except for the glass tint.
    const vec3 back_dir = reflect(inside_dir, exit_normal);
    const vec3 back_exit = exit_point + back_dir * chord;
    const vec3 back_out = refract(back_dir, normalize(centre - back_exit), ior);
    if (dot(back_out, back_out) > 0.0) {
        const float half_angle_cos = sqrt(0.5 + 0.5 * clamp(dot(back_out, l), -1.0, 1.0));
        const vec3 glint = sun * (0.25 * d_ggx(half_angle_cos, kSunSinRadius));
        refracted += (1.0 - fresnel) * fresnel * (1.0 - fresnel) * transmittance * exp(-absorption * (chord / radius)) *
                     (fallback(back_exit, back_out) + glint);
    }
    vec3 color = (reflected + refracted) * pc.color.rgb;
    const float opacity = clamp(pc.color.a, 0.0, 1.0);
    if (opacity < 1.0) {
        const vec3 straight = texelFetch(scene_color, ivec2(gl_FragCoord.xy), 0).rgb;
        color = mix(straight, color, opacity);
    }
    out_color = vec4(color, 1.0);
}
