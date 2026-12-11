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
// absorption), w = 1: write the decoded look instead (self tests).

#include "lighting.glsl"
#include "scene_inputs.glsl"
#include "hash.glsl"
#include "marble_look.glsl"

layout(location = 0) in vec3 in_world_position;

layout(location = 0) out vec4 out_color;

// Steps across the interior: the longest chord (2 units) is ~0.04 per step, close to a vane's thickness, so vanes
// don't break up into the jitter's noise.
const int kSteps = 48;
// Vane opacity per object unit of path inside a ribbon: crossing a vane (~0.1 thick) square on leaves ~8%, so face-on
// ribbons stay slightly translucent.
const float kRibbonDensity = 25.0;
const float kCoreDensity = 6.0;

vec3 environment(vec3 direction)
{
    return textureLod(specular_cube, direction, 0.0).rgb;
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
// `start` along the ray; its projection's scene depth corrects the ray length, three times. The copy is used only if
// the ray then really lies at the scene's depth there (within 10%); otherwise, off screen, at the sky, or where the
// answer is hidden behind nearer geometry, the environment stands in. Reflections use it too, so the rim mirrors the
// floor rather than the environment's ground.
vec3 trace_scene(vec3 origin, vec3 direction, float start)
{
    const vec3 forward = -vec3(pc.frame.view[0][2], pc.frame.view[1][2], pc.frame.view[2][2]);
    const float along = dot(direction, forward);
    const float origin_distance = view_axis_distance(origin);
    float ray_length = start;
    vec4 screen = project_to_screen(origin + direction * ray_length);
    for (int i = 0; i < 3 && on_screen(screen); ++i) {
        const float scene_distance = view_depth(scene_depth_at(screen.xy));
        // The sky, or a depth this ray can't reach: aim far along it; the next lookup decides.
        float next = 100.0;
        if (scene_distance < 1e29 && abs(along) > 1e-3) {
            const float to_depth = (scene_distance - origin_distance) / along;
            next = to_depth > 0.0 ? to_depth : next;
        }
        ray_length = next;
        screen = project_to_screen(origin + direction * ray_length);
    }
    if (!on_screen(screen)) {
        return environment(direction);
    }
    const float scene_distance = view_depth(scene_depth_at(screen.xy));
    const float ray_distance = origin_distance + along * ray_length;
    if (scene_distance >= 1e29 || abs(scene_distance - ray_distance) > 0.1 * ray_distance) {
        return environment(direction);
    }
    return textureLod(scene_color, screen.xy, 0.0).rgb;
}

// Exact Fresnel reflectance of unpolarized light from air into a dielectric of index `ior` (Walter et al. 2007), at
// incidence cosine `cos_i`. Unlike Schlick's approximation it vanishes for ior 1 at every angle; 0.04 at normal
// incidence for ior 1.5.
float fresnel_dielectric(float cos_i, float ior)
{
    const float g2 = ior * ior - 1.0 + cos_i * cos_i;
    if (g2 < 0.0) {
        return 1.0; // total internal reflection (only for ior < 1)
    }
    const float g = sqrt(g2);
    const float a = (g - cos_i) / (g + cos_i);
    const float b = (cos_i * (g + cos_i) - 1.0) / (cos_i * (g - cos_i) + 1.0);
    return 0.5 * a * a * (1.0 + b * b);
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
            const float r = length(q.xz);
            const float phi = atan(q.z, q.x);
            const float fade = 1.0 - smoothstep(0.75, 0.92, length(q)); // vanes and core stay inside the glass
            const float width = look.thickness * (1.0 - 0.5 * r / look.reach);
            // Narrow twisted vanes with crisp edges: they end at `reach` from the axis and short of the poles.
            const float extent = (1.0 - smoothstep(look.reach - 0.03, look.reach, r)) *
                                 (1.0 - smoothstep(0.72, 0.8, abs(q.y))) * fade;
            // Ribbon light: the colored glass lit by the environment around it and by the sun (wrapped, through the
            // ball), from the direction of this point.
            const vec3 outward = normalize(mat3(pc.model) * q + 1e-6);
            const vec3 light = textureLod(irradiance_cube, outward, 0.0).rgb +
                               sun * ((0.5 + 0.5 * dot(outward, l)) / kPi);
            // Only where vanes reach: outside, `width` turns negative and smoothstep's edges would be reversed
            // (undefined in GLSL).
            for (uint ribbon = 0u; extent > 0.0 && ribbon < look.ribbons; ++ribbon) {
                const float sheet = look.angle + float(ribbon) * kPi / float(look.ribbons) + look.twist * q.y;
                const float distance_to_sheet = r * abs(sin(phi - sheet));
                const float vane = (1.0 - smoothstep(0.5 * width, width, distance_to_sheet)) * extent;
                const float alpha = 1.0 - exp(-vane * kRibbonDensity * step_length * strength);
                gathered += transmittance * alpha * ribbon_color(look, ribbon) * light;
                transmittance *= 1.0 - alpha;
            }
            const float core = look.core * exp(-r * r / 0.02) * fade;
            const float core_alpha = 1.0 - exp(-core * kCoreDensity * step_length * strength);
            gathered += transmittance * core_alpha * vec3(0.9) * light;
            transmittance *= (1.0 - core_alpha) * exp(-absorption * step_length);
        }
    }

    // Out through the far side: inward normal there, glass to air.
    const vec3 exit_point = hit + inside_dir * chord;
    const vec3 exit_normal = normalize(centre - exit_point);
    const vec3 out_dir = refract(inside_dir, exit_normal, ior);
    const vec3 behind = dot(out_dir, out_dir) > 0.0 ? trace_scene(exit_point, out_dir, 0.0)
                                                     : environment(reflect(inside_dir, exit_normal));
    // The far side's Fresnel equals the near side's on a sphere, so the background is weighted by (1 - F)².
    const vec3 refracted = (1.0 - fresnel) * (gathered + transmittance * (1.0 - fresnel) * behind);
    out_color = vec4(reflected + refracted, 1.0);
}
