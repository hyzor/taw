// Per-draw push constants of the motion-vector pass (motion.vert, motion.frag). Mirrors kiln::MotionPush
// (motion_vectors.cpp): keep both in sync.

layout(push_constant, std430) uniform MotionPush {
    mat4 model;           // this frame's model, the full matrix as mesh.vert gets it (same clip position)
    mat3x4 previous_rows; // rows 0-2 of the previous frame's model (affine): world = vec4(p, 1) * previous_rows
    FrameData frame;      // per-frame data (frame_data.glsl)
    uint identity;        // low 16 bits: the object's identity, written to alpha (kiln::motion_identity()); high 16:
                          // its ripple (unpack_ripple(), ripple.glsl)
    uint packed_size;     // target width | height << 16, in pixels
} pc;
