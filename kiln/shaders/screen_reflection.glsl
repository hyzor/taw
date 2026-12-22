// Screen-space reflections for the reflective pass (MaterialPass::Reflective, HANDBOOK A-062): march a reflection
// ray through the copied scene depth and sample the copied scene color where it lands, so polished metal mirrors
// the floor and blocks actually around it instead of a flat-colour proxy or the sky's dark ground (G-034).
// Include after lighting.glsl (for ScreenReflection and pc.frame) and scene_inputs.glsl (the copies and their
// helpers).
//
// The march is in view space (the camera at the origin looking along -Z, so a point's view depth is -z, matching
// view_depth()): steps grow with distance, a crossing is refined by bisection, and a hit must land within a
// thickness of the sampled surface, so rays don't report hits far behind thin objects they jumped over. The
// reflective draws themselves are not in the copy (they are drawn after it), so metal doesn't reflect metal, and
// the glass marble isn't either: lighting.glsl's analytic sphere proxy covers it, nearer hits winning.
//
// Confidence says how much to trust the sample over the proxies and the environment: it fades out near the screen
// edges (the reflected scene ends there), for rays heading back towards the camera (what they would hit is mostly
// off screen or behind the reflecting surface), with distance, and with roughness (fully off above 0.35: the copy
// has no blur chain, so a rough reflection sampled sharp would sparkle). A miss has confidence 0. Downward rays
// are exempt from the towards-camera fade: a peg's camera-facing side mirrors the floor in front of it, which is
// in the copy (or just below its bottom edge), and fading there left the probe alone in a pale band down the
// peg's centre -- from the anchor behind the peg that direction is occluded by the peg's own cap and side in
// the capture, while the sides of the peg got validated floor hits (G-044).

const int kScreenReflectionSteps = 24;

// Interleaved gradient noise (Jimenez 2014), as in glass.frag: a per-pixel offset of the march, so neighbouring
// pixels sample at different distances and the hit/miss boundary dithers instead of staircasing in step-sized
// blocks (G-037). Deterministic, no temporal accumulation to lean on.
float screen_reflection_jitter()
{
    return fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
}
const int kScreenReflectionRefinements = 6;
const float kScreenReflectionMaxDistance = 12.0; // metres; confidence fades out over the last half

// Screen position (uv, view depth) of a view-space point, or uv outside 0..1 behind the camera.
vec3 screen_view_project(vec3 view_position)
{
    const vec4 clip = pc.frame.projection * vec4(view_position, 1.0);
    return vec3(clip.xy / clip.w * 0.5 + 0.5, -view_position.z);
}

// How far the ray at view-space `point` is behind the copied scene's surface there (negative: still in front of
// it), and the surface's view depth. The sky is infinitely far, so the ray is always in front of it.
vec2 screen_depth_gap(vec3 point, vec2 uv)
{
    const float surface = view_depth(scene_depth_at(uv));
    return vec2(-point.z - surface, surface);
}

// The reflection of the unit ray `direction` from the world-space surface point `origin` with unit normal `n`, at
// perceptual `roughness`: the copied scene's radiance where the ray lands, how far along the ray that is, and the
// confidence to blend it with (lighting.glsl's ScreenReflection).
ScreenReflection screen_reflection(vec3 origin, vec3 n, vec3 direction, float roughness)
{
    if (probe_capturing()) {
        // Inside a probe capture the copies are dummies (scene_inputs.glsl): no march. The caller shades from
        // the previous probe capture on binding 7 (lighting.glsl), the environment before the first capture.
        return ScreenReflection(vec3(0.0), 0.0, 1e30, false, false);
    }
    // Steep upward rays mostly see the sky, which the probe has: the march, most of a metal pixel's cost, is left out.
    const float rough_fade =
        (1.0 - smoothstep(0.15, 0.35, roughness)) * (1.0 - smoothstep(0.35, 0.6, direction.y));
    const vec3 to_camera = normalize(pc.frame.camera_position.xyz - origin);
    const float towards_camera = max(1.0 - smoothstep(-0.2, 0.35, dot(direction, to_camera)),
                                     1.0 - smoothstep(-0.12, -0.02, direction.y));
    if (rough_fade <= 0.0 || towards_camera <= 0.0) {
        return ScreenReflection(vec3(0.0), 0.0, 1e30, false, false);
    }

    // Bias off the surface along the normal and the ray, so the first samples don't land on the surface's own
    // neighbourhood in the copy (the reflecting draw isn't in the copy, but the floor it stands on is).
    const vec3 start = origin + n * 0.01 + direction * 0.01;
    const vec3 view_origin = (pc.frame.view * vec4(start, 1.0)).xyz;
    const vec3 view_direction = mat3(pc.frame.view) * direction;

    // The ray in clip space, so a step costs a multiply-add instead of a matrix product.
    const vec4 clip_origin = pc.frame.projection * vec4(view_origin, 1.0);
    const vec4 clip_direction = pc.frame.projection * vec4(view_direction, 0.0);

    const float jitter = screen_reflection_jitter();
    float travelled = 0.0;
    float previous = 0.0;
    float previous_gap = -1.0; // in front of the scene until a sample says otherwise
    for (int i = 0; i < kScreenReflectionSteps; ++i) {
        // Growing steps: fine near the surface, coarse far away, scaled per pixel by the jitter (0.9..1.1) so
        // the sample distances decorrelate across pixels. The growth is sized so even the smallest scale reaches
        // the distance fade's endpoint (24 steps of (0.025 + 0.25 * travelled) * 0.9 cover over 12 m), and the
        // clamp lands the last sample exactly at kScreenReflectionMaxDistance, where the fade is 0: a surface
        // just beyond the march then fades out instead of popping from a strong reflection to the fallback.
        const float step = (0.025 + travelled * 0.25) * (0.9 + 0.2 * jitter);
        previous = travelled;
        travelled = min(travelled + step, kScreenReflectionMaxDistance);
        const vec3 point = view_origin + view_direction * travelled;
        if (point.z >= -pc.frame.projection[3][2]) {
            // At or behind the near plane: nothing more can be sampled. A downward ray here is the close-peg
            // case (camera near the peg, reflection heading down towards it): it never reaches a floor
            // crossing or the frame's bottom, and a plain miss left the probe's pale self-occluded image as
            // a silver wedge (G-045). Report a floor exit; lighting.glsl substitutes the ground proxy.
            if (direction.y < -0.05) {
                // No march-distance fade on a floor exit (as at the full distance below): the ground proxy's
                // reach fade is the guard, and fading here would jump against the full-distance exit.
                return ScreenReflection(vec3(0.0), 0.9 * rough_fade * towards_camera, travelled, false, true);
            }
            break;
        }
        const vec4 clip = clip_origin + clip_direction * travelled;
        const vec2 screen = clip.xy / clip.w * 0.5 + 0.5;
        if (any(lessThan(screen, vec2(0.0))) || any(greaterThan(screen, vec2(1.0)))) {
            // Leaving through the bottom edge (uv.y > 1: uv's origin is top left) on a downward ray is the
            // near-peg case (G-037): the floor it mirrors is just below the frame, and the copy's bottom row is
            // that same floor near the camera. Sample it clamped, at slightly reduced confidence, so the peg
            // mirrors real plank colour instead of falling back to a flat proxy or pale sky. Only where the
            // bottom row actually has scene (depth > 0, not sky), and only near the bottom edge, so a ray
            // leaving sideways doesn't smear the frame's edge across the metal.
            if (direction.y < -0.05 && screen.y > 1.0 && screen.x > -0.05 && screen.x < 1.05) {
                const vec2 clamped_uv = clamp(screen.xy, vec2(0.001), vec2(0.999));
                const float distance_fade = 1.0 - smoothstep(0.5 * kScreenReflectionMaxDistance,
                                                             kScreenReflectionMaxDistance, travelled);
                // The left/right fade is the ordinary hit's (below), so the bottom corners don't jump from
                // ~0 confidence on one side of the corner branch to full on the other as the camera moves;
                // screen.x outside the frame makes it exactly 0. The bottom edge itself stays unfaded, as
                // below. distance is only the screen exit, not a surface hit (validated_hit false), so a
                // glass sphere along the ray wins over this sample however far away it is.
                const float edge_fade = smoothstep(0.0, 0.08, min(screen.x, 1.0 - screen.x));
                if (scene_depth_at(clamped_uv) > 0.0) {
                    // A real scene sample: it keeps the march-distance fade, like a validated hit.
                    const float confidence = 0.9 * rough_fade * towards_camera * distance_fade * edge_fade;
                    return ScreenReflection(textureLod(scene_color, clamped_uv, 0.0).rgb, confidence, travelled,
                                            false, false);
                }
                // The bottom row there is sky -- the cloud sea below a platform edge fills the frame's
                // bottom when the camera looks down at a peg near the edge (G-045) -- so clamping would
                // mirror cloud colour where the floor should be, and returning a miss left the probe's own
                // cloud sea there as a blue wedge on the peg's side. Report a floor exit instead: no
                // radiance, and lighting.glsl substitutes the material's ground proxy at the analytic
                // plane crossing (reach-faded, so a floor far past the edge keeps the cloud sea). No
                // march-distance fade: a floor exit's confidence is the same however far the march got
                // before leaving the frame, or it would jump against the full-distance exit below.
                return ScreenReflection(vec3(0.0), 0.9 * rough_fade * towards_camera * edge_fade, travelled,
                                        false, true);
            }
            // The ray left the screen other than through the bottom (above): what it would hit isn't in the
            // copy. Downward, it is still the floor the probe can't see (G-045), at the edge fade of where
            // it left, so side exits contribute ~nothing and bottom-adjacent ones continue the floor.
            if (direction.y < -0.05) {
                const float edge_fade = smoothstep(0.0, 0.08, min(screen.x, 1.0 - screen.x));
                return ScreenReflection(vec3(0.0), 0.9 * rough_fade * towards_camera * edge_fade, travelled,
                                        false, true);
            }
            break;
        }
        const vec2 gap = screen_depth_gap(point, screen.xy);
        if (gap.x > 0.0 && previous_gap <= 0.0) {
            // Crossed a surface between the previous sample and this one: bisect for the crossing, so a coarse
            // step doesn't report a hit metres behind a thin object (or miss the floor at a grazing angle).
            float near_t = previous;
            float far_t = travelled;
            vec2 hit_uv = screen.xy;
            float hit_gap = gap.x;
            float hit_surface = gap.y;
            for (int j = 0; j < kScreenReflectionRefinements; ++j) {
                const float mid_t = 0.5 * (near_t + far_t);
                const vec3 mid = view_origin + view_direction * mid_t;
                const vec3 mid_screen = screen_view_project(mid);
                const vec2 mid_gap = screen_depth_gap(mid, mid_screen.xy);
                if (mid_gap.x > 0.0) {
                    far_t = mid_t;
                    hit_uv = mid_screen.xy;
                    hit_gap = mid_gap.x;
                    hit_surface = mid_gap.y;
                } else {
                    near_t = mid_t;
                }
            }
            // Passed behind something thin: no trustworthy hit. Soft, not a hard reject: the gap grows
            // continuously across the boundary, and a hard switch there staircased against the fallback (G-037).
            const float thickness = max(0.05, 0.03 * hit_surface);
            const float thickness_fade = 1.0 - smoothstep(thickness, 3.0 * thickness, hit_gap);
            if (thickness_fade <= 0.0) {
                return ScreenReflection(vec3(0.0), 0.0, 1e30, false, false);
            }
            // The bottom edge doesn't fade a downward ray's hit: past it the clamped sample above continues
            // the same floor, so fading here would dip to the fallback between the two (G-037).
            const float edge_y = direction.y < -0.05 ? hit_uv.y : min(hit_uv.y, 1.0 - hit_uv.y);
            const float edge = min(min(hit_uv.x, 1.0 - hit_uv.x), edge_y);
            const float edge_fade = smoothstep(0.0, 0.08, edge);
            const float distance_fade = 1.0 - smoothstep(0.5 * kScreenReflectionMaxDistance,
                                                         kScreenReflectionMaxDistance, far_t);
            const float confidence = rough_fade * towards_camera * edge_fade * distance_fade * thickness_fade;
            return ScreenReflection(textureLod(scene_color, hit_uv, 0.0).rgb, confidence, far_t, true, false);
        }
        previous_gap = gap.x;
        if (travelled >= kScreenReflectionMaxDistance) {
            break; // sampled the fade endpoint without a crossing; nothing beyond it can contribute
        }
    }
    // Marched the full distance without a crossing: downward, a floor exit whose confidence does not carry
    // the march-distance fade -- at the full distance that fade is 0, which would zero the ground proxy
    // lighting.glsl substitutes, and the proxy's own reach fade there is the real guard (a floor crossing
    // metres past the edge keeps the probe's cloud sea). Otherwise a plain miss.
    if (direction.y < -0.05) {
        return ScreenReflection(vec3(0.0), 0.9 * rough_fade * towards_camera, kScreenReflectionMaxDistance,
                                false, true);
    }
    return ScreenReflection(vec3(0.0), 0.0, 1e30, false, false);
}
