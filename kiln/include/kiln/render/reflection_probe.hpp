#pragma once

// Dynamic reflection probe (PLAN 10.2g): the scene rendered into a cubemap from near the action, so polished
// metal mirrors an actual image of its surroundings at every camera angle. Screen-space reflections alone
// cannot do that: at low camera angles most reflection rays from a peg's side leave the screen, and every
// fallback (environment, ground proxy, contents average) read wrong in a different way (HANDBOOK G-037 to
// G-039).
//
// This type owns the cubes and records the six face renders; conductors sample the result through binding 7
// (lighting.glsl's probe_reflection(), slice 2). The game captures from a spring-smoothed anchor offset from
// the marble, at the desc's cadence (slice 3, game/src/probe_anchor.hpp). Two cubes ping-pong per capture, so
// reflective draws inside a capture sample the previous capture (peg-in-peg, one capture old) without a feedback
// loop. Both cubes start cleared to black in SHADER_READ_ONLY_OPTIMAL layout, and a capture leaves the newly
// written cube in that layout too, mips built.
//
// Face views follow the Vulkan cube convention (cube.glsl): layer 0..5 = +X, -X, +Y, -Y, +Z, -Z. Rasterising
// into a face needs a mirrored view basis (the cube's texel axes are left-handed seen from the centre), which
// reverses screen-space winding; record_mesh_draws() takes mirrored_view for exactly this.

#include "kiln/render/camera.hpp"
#include "kiln/render/environment.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/vulkan.hpp"

#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>

namespace kiln {

class GpuContext;
class MeshPool;
class ShadowMap;
struct SkyPipeline;

struct ReflectionProbeDesc {
    std::uint32_t face_size = 256; // texels per face side; a power of two (mips are exact 2x2 averages)
    // Capture cadence in rendered frames (PLAN 10.2g): 1 captures every frame (Kiln's default; Taw uses 3, which
    // meets the 0.5 ms budget where every frame does not, F-052); a larger interval amortises the capture over
    // frames, with forced recaptures (level load, respawn, look change) ignoring it. 0 is treated as 1. It lives
    // here, not in a shader constant, so the playtest can compare cadences without recompiling shaders.
    std::uint32_t capture_interval_frames = 1;
};

class ReflectionProbe {
public:
    static constexpr VkFormat kFormat = Environment::kFormat; // RGBA16F, linear HDR like the scene target
    static constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
    static constexpr std::uint32_t kFaces = 6;
    // Per-face FrameData buffers are double-buffered by this many slots, so the host never rewrites a buffer
    // the GPU may still be reading from the previous frame (the renderer passes its frame-in-flight index).
    static constexpr std::uint32_t kFrameSlots = 2;

    // Creates the cubes (cleared black), depth target, dummy scene inputs and frame-data buffers, and leaves
    // every image in SHADER_READ_ONLY_OPTIMAL layout (the depth target's layout is undefined between faces).
    [[nodiscard]] static std::expected<ReflectionProbe, std::string> create(const GpuContext& gpu,
                                                                            const ReflectionProbeDesc& desc);

    ReflectionProbe() = default;
    ReflectionProbe(ReflectionProbe&&) noexcept = default;
    ReflectionProbe& operator=(ReflectionProbe&&) noexcept = default;
    ReflectionProbe(const ReflectionProbe&) = delete;
    ReflectionProbe& operator=(const ReflectionProbe&) = delete;
    ~ReflectionProbe() = default;

    [[nodiscard]] std::uint32_t face_size() const noexcept { return face_size_; }
    [[nodiscard]] std::uint32_t capture_interval_frames() const noexcept { return capture_interval_frames_; }
    [[nodiscard]] std::uint32_t mip_levels() const noexcept { return cubes_[0].mip_levels(); }
    // The most recently captured cube (black before the first capture), SHADER_READ_ONLY_OPTIMAL outside a
    // capture recording. Usage COLOR_ATTACHMENT | SAMPLED | TRANSFER_SRC | TRANSFER_DST.
    [[nodiscard]] const Image& current() const noexcept { return cubes_[current_]; }
    // The capture before that. Inside a capture the sampled cube is current() as it was before the capture
    // started (the write target is previous()); record_reflection_probe_capture() binds that one.
    [[nodiscard]] const Image& previous() const noexcept { return cubes_[current_ ^ 1u]; }
    [[nodiscard]] VkSampler sampler() const noexcept { return sampler_.handle(); }
    [[nodiscard]] bool captured() const noexcept { return captured_; }
    // The anchor current() was captured from (meaningful only once captured()): the position box projection
    // and sphere-hit lookups must sample it from. Inside a capture, the face frame data carries the previous
    // capture's anchor, since binding 7 holds that cube; the new anchor takes over for the main view.
    [[nodiscard]] glm::vec3 capture_position() const noexcept { return capture_position_; }
    // The marble metadata current() was captured with (meaningful only once captured()): recorded centre and
    // radius, the capture's travel, and whether it was already stale when recorded. They belong to the cube,
    // not the frame: after a recapture the main view must sample the new cube with its own metadata, or
    // freshness (probe_stale()) would keep describing the previous capture and never recover. The renderer
    // writes these into the main-view frame data after a capture, alongside the anchor; inside a capture the
    // face frame data carries the previous capture's, since binding 7 holds that cube.
    [[nodiscard]] glm::vec4 capture_marble() const noexcept { return capture_marble_; }
    [[nodiscard]] float capture_travel() const noexcept { return capture_travel_; }
    [[nodiscard]] bool capture_stale() const noexcept { return capture_stale_; }
    // Binding 7 for the main view: the most recent capture, or null handles before the first one (the caller
    // then binds the environment specular cube, mesh_draw.hpp's ProbeInput).
    [[nodiscard]] ProbeInput input() const noexcept
    {
        return captured_ ? ProbeInput{.cube = current().view(), .sampler = sampler()} : ProbeInput{};
    }

private:
    friend bool record_reflection_probe_capture(VkCommandBuffer, ReflectionProbe&, const LitPipelines&,
                                                const MeshPool&, const Environment&, const ShadowMap&,
                                                const SkyPipeline&, const FrameData&, glm::vec3,
                                                std::span<const MeshDraw>, std::uint32_t) noexcept;

    std::array<Image, 2> cubes_;
    std::array<std::array<ImageView, kFaces>, 2> face_views_; // one 2D view per face of mip 0, for rendering
    Image depth_;                                             // reused per face
    Image dummy_color_;                                       // 1x1 bindings 5-6 during capture (no scene copy)
    Image dummy_depth_;
    SceneSamplers dummy_samplers_;
    Sampler sampler_; // trilinear, clamp; cube sampling is seamless in Vulkan
    std::array<Buffer, kFrameSlots> face_frame_data_; // kFaces FrameData each, mapped
    std::uint32_t face_size_ = 0;
    std::uint32_t capture_interval_frames_ = 1;
    std::uint32_t current_ = 0; // index of the cube current() returns; a capture writes the other one
    glm::vec3 capture_position_{0.0f}; // anchor of the cube current() returns
    glm::vec4 capture_marble_{0.0f};   // marble centre/radius recorded for that capture
    float capture_travel_ = 0.0f;      // that capture's travel (rim guard)
    bool capture_stale_ = false;       // that capture was already stale when recorded
    bool captured_ = false;
};

// Records a capture into `probe` outside any rendering pass: the six faces from `position`, each drawn like
// the main view (sky, then opaque, reflective and transparent draws) minus the scene captures. Reflective and
// transparent draws get the dummy scene inputs and the capturing flag (frame_data.glsl), so their shaders take
// the no-scene path instead of sampling copies that don't exist inside the probe; every pass gets the previous
// capture on binding 7 (the environment specular cube before the first capture), so reflective draws mirror
// each other one capture old. `base` is the frame's data (sun, shadow matrix, occluders, probe box fields,
// and the marble metadata this capture is recorded with: probe_marble, the travel in
// probe_box_half_extents.w, base's stale flag); each face overrides the camera matrices, camera position and
// probe fields with the previous capture's anchor and marble metadata (enabled|capturing flags, plus a
// stale flag recomputed at capture time: the previous capture's own stale state, or the marble -- base's
// recorded centre -- having moved since it was taken, displacement plus its travel past kProbeStaleLimit),
// because binding 7 holds that cube and box projection and the rim guard must sample it as it
// was taken. The new capture's metadata is stored on the probe for the main view;
// before the first capture binding 7 is the environment stand-in, so only capturing is set and conductors
// take the plain environment path instead of box-projecting the stand-in as a local capture. The shadow map
// must already hold this frame's map if base has shadow bounds, as in the main view. `frame_slot` selects the
// per-face frame-data buffer (< ReflectionProbe::kFrameSlots; the renderer passes its frame-in-flight index,
// whose fence it has waited). Slot reuse restriction: the face data is written into the slot's mapped buffer
// at record time, so a second capture with the same frame_slot before the first capture's submission has
// finished reading it overwrites that data and both captures render from the second one's faces. The caller
// must preserve a slot until its capture's GPU reads complete (the renderer does: one capture per frame,
// slot = frame in flight, fence waited); standalone callers recording several captures before submitting
// must give each its own slot or submit and wait between them. Afterwards probe.current() is the new capture,
// in SHADER_READ_ONLY_OPTIMAL with mips built. The caller must not record a second capture into the same
// probe in the same submission without a barrier between them for the cube the first one wrote (the
// ping-pong makes consecutive captures in consecutive frames safe through the renderer's frame
// serialisation). Returns false, recording nothing, when the face frame-data upload fails (or the probe was
// never created); the caller may retry the capture later in the frame.
bool record_reflection_probe_capture(VkCommandBuffer cmd, ReflectionProbe& probe, const LitPipelines& pipelines,
                                     const MeshPool& pool, const Environment& environment,
                                     const ShadowMap& shadow_map, const SkyPipeline& sky, const FrameData& base,
                                     glm::vec3 position, std::span<const MeshDraw> draws,
                                     std::uint32_t frame_slot) noexcept;

} // namespace kiln
