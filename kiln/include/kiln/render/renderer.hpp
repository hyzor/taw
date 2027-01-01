#pragma once

// Frame orchestration: frames in flight, swapchain image acquisition and presentation, resize handling,
// the HDR scene target, tonemapping and per-pass GPU timing.
//
//   if (auto frame = renderer.begin_frame()) {
//       renderer.set_frame_data(*frame, make_frame_data(camera, aspect, sun, time, shadow_bounds));
//       renderer.draw_shadows(*frame, draws);          // sun shadow map (when the frame data has shadow bounds)
//       renderer.capture_reflection_probe(*frame, draws, anchor); // optional: reflection cubemap (10.2g)
//       renderer.draw_ambient_occlusion(*frame, draws); // optional: screen-space ambient occlusion (12.2)
//       renderer.begin_scene(*frame, hdr_clear_color); // renders into the HDR color + depth targets
//       renderer.draw_sky(*frame);                     // optional skybox: gradient, sun disk, clouds
//       renderer.draw_meshes(*frame, draws);           // opaque lit pool meshes (depth-tested, back faces culled)
//       renderer.capture_scene_color(*frame);          // optional: copies the scene for transparent materials
//       renderer.draw_meshes(*frame, draws);           // after the capture: the transparent draws
//       renderer.end_scene(*frame);
//       renderer.draw_motion_vectors(*frame, draws);   // TAA: the dynamic draws' own motion (optional)
//       renderer.draw_particles(*frame, sprites);      // optional: sparks and dust (particles.hpp)
//       renderer.end_frame(*frame);                    // TAA resolve, particles, tonemaps → swapchain (AgX), presents
//   }
//
// begin_frame() waits for the frame-in-flight slot as late as possible (right before recording), and returns
// nothing when there is nothing to draw into (minimized window, swapchain being recreated).
// The HDR (RGBA16F, linear Rec.709) and depth (D32, reverse-Z: cleared to 0) targets match the swapchain size and
// are recreated with it. Pipelines are created at startup through a pipeline cache saved to disk at shutdown.
// Per-frame data lives in one small mapped buffer per frame in flight; shaders read it through
// Frame::frame_data, a buffer device address passed in push constants (kiln/shaders/frame_data.glsl).
// The lighting environment (environment.hpp) is generated once at creation; the sun's shadow map (shadow.hpp) is
// one map shared by all frames in flight, like the HDR and depth targets, and so are the scene color and depth
// copies (scene_color.hpp) that transparent materials read.
// Temporal anti-aliasing (temporal_resolve.hpp): with RendererDesc::taa_samples above 1, end_frame()
// blends the HDR image into one of two ping-ponged history images (swapchain size, shared by the frames in flight)
// and tonemaps that. The caller jitters the projection each frame (temporal_jitter() and apply_temporal_jitter()
// in camera.hpp) and calls reset_temporal_history() on camera cuts. Moving objects (MeshDraw::dynamic) reproject by
// their own motion when draw_motion_vectors() draws them (motion_vectors.hpp; two motion images, ping-ponged with the
// history).

#include "kiln/platform/window.hpp"
#include "kiln/render/ambient_occlusion.hpp"
#include "kiln/render/camera.hpp"
#include "kiln/render/environment.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/motion_vectors.hpp"
#include "kiln/render/particles.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/reflection_probe.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/shadow.hpp"
#include "kiln/render/sky_draw.hpp"
#include "kiln/render/swapchain.hpp"
#include "kiln/render/temporal_resolve.hpp"
#include "kiln/render/vulkan.hpp"

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln {

class GpuContext;

struct RendererDesc {
    PresentMode present_mode = PresentMode::Mailbox;
    std::filesystem::path pipeline_cache_path; // empty: the pipeline cache isn't loaded or saved
    MeshPoolDesc mesh_pool{.max_vertices = 256 * 1024, .max_indices = 1024 * 1024}; // 9 MiB + 4 MiB
    EnvironmentDesc environment;
    ShadowMapDesc shadow_map;
    ReflectionProbeDesc reflection_probe;
    // Temporal anti-aliasing: the number of frames accumulated per pixel, 1..kMaxTemporalSamples (clamped);
    // the history keeps 1 - 1/taa_samples of each pixel. 1: off (no resolve pass, the HDR target is tonemapped).
    std::uint32_t taa_samples = 4;
};

struct Frame {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkExtent2D extent{};           // of the HDR target and the swapchain image
    std::uint32_t image_index = 0; // swapchain image, written by end_frame()
    VkDeviceAddress frame_data = 0; // this frame's FrameData (valid in shaders after set_frame_data())
};

// GPU time of one frame, in seconds: the whole frame and each pass (named by Renderer::kGpuPassNames).
struct GpuFrameTimes {
    double total = 0.0;
    std::array<double, 8> passes{};
    // The tag the measured frame was begun with (begin_frame()): the times arrive frames later, so a caller that
    // needs to know which of its frames they describe tags them.
    std::uint64_t tag = 0;
};

// Something drawn over the final image: the player's UI (kiln::Ui), the debug UI. end_frame() calls
// `record` after tonemapping, inside a rendering pass on the swapchain image: its format (8-bit sRGB: write linear
// colour), one colour attachment that keeps what the tonemap wrote, no depth, viewport and scissor covering it. It
// binds its own pipeline and state. Overlays are not tonemapped, anti-aliased or reprojected.
struct OverlayDraw {
    void (*record)(void* user, VkCommandBuffer cmd) noexcept = nullptr;
    void* user = nullptr;
};

// A frame's final image, as presented: tonemapped, 8-bit sRGB, 4 bytes per pixel (B, G, R, A when `bgra`, else
// R, G, B, A), rows top to bottom without padding.
// What Renderer::request_capture() copies: the finished image, or the scene without end_frame()'s overlays.
enum class CaptureStage : std::uint8_t { Final, BeforeOverlays };

struct CapturedImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool bgra = true;
    std::uint64_t tag = 0; // the captured frame's begin_frame() tag, as GpuFrameTimes::tag
    std::vector<std::byte> pixels;
};

class Renderer {
public:
    static constexpr std::uint32_t kFramesInFlight = 2;
    static constexpr VkFormat kHdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    static constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
    // "transparent" is the capture plus the transparent draws (0 without a capture); "overlay" is end_frame()'s
    // overlays (0 without one); "tonemap" includes the temporal resolve; "particles" is 0 without any.
    static constexpr std::array<std::string_view, 8> kGpuPassNames{"shadow", "probe", "occlusion", "scene", "transparent",
                                                                   "particles", "tonemap", "overlay"};

    [[nodiscard]] static std::expected<std::unique_ptr<Renderer>, std::string> create(GpuContext& gpu, Window& window,
                                                                                      const RendererDesc& desc);

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer();

    // `tag` is returned with this frame's GPU times (GpuFrameTimes::tag) when they are read back, frames later.
    [[nodiscard]] std::optional<Frame> begin_frame(std::uint64_t tag = 0);
    // Starts rendering into the HDR and depth targets, cleared to `clear_color` (linear, may exceed 1) and depth 0,
    // with viewport and scissor set to the full target. Call exactly once per frame, then end_scene().
    void begin_scene(const Frame& frame, const glm::vec4& clear_color) noexcept;
    void end_scene(const Frame& frame) noexcept;
    // Writes this frame's camera, sun and time data; call once per frame before recording draws that read it.
    void set_frame_data(const Frame& frame, const FrameData& data) noexcept;
    // Texels per side of the sun's shadow map (NearShadow::map_size).
    [[nodiscard]] std::uint32_t shadow_map_size() const noexcept { return shadow_map_.image().extent().width; }
    // Draws the sun's shadow map from `draws` (usually the same list as draw_meshes()), seen from the sun through
    // the frame data's shadow matrices. Call after set_frame_data() and before begin_scene(), in every frame whose
    // frame data has shadow bounds (otherwise lit.frag reads an older map); without bounds, skip it.
    void draw_shadows(const Frame& frame, std::span<const MeshDraw> draws) noexcept;
    // Captures the reflection probe from `position`: the six cube faces of `draws`, reusing this
    // frame's shadow map and frame data. Call after set_frame_data() (and draw_shadows(), when the frame data
    // has shadow bounds) and before begin_scene(), at most once per frame. Shaders sample the capture on
    // binding 7 when the frame data's probe flag is enabled (draw_meshes() binds it, or the environment
    // specular cube before the first capture); after a successful capture the frame data's probe anchor and
    // enabled flag are rewritten to this capture, so the main view samples it from where it was taken. The
    // capture is timed as the "probe" GPU pass. Returns false when nothing was recorded (the face
    // frame-data upload failed): the caller keeps the capture due and retries next frame.
    bool capture_reflection_probe(const Frame& frame, std::span<const MeshDraw> draws, glm::vec3 position) noexcept;
    // Ambient occlusion (ambient_occlusion.hpp) of the opaque draws of `draws`, for this frame's
    // draw_meshes(): materials lit through image_based_light() dim their ambient light by it. Call after
    // set_frame_data() (and capture_reflection_probe(), which it doesn't affect) and before begin_scene(), at most once
    // per frame; a frame without it is lit unoccluded. Timed as the "occlusion" GPU pass.
    void draw_ambient_occlusion(const Frame& frame, std::span<const MeshDraw> draws) noexcept;
    // Draws the skybox (sky.frag: gradient, sun disk and drifting clouds) over the whole target; call right after
    // begin_scene().
    void draw_sky(const Frame& frame) noexcept;
    // Draws pool meshes with forward lighting (mesh.vert and each draw's material, lit.frag by default): the sun from
    // the frame data, shadowed through the shadow map; image-based ambient light from the environment; reverse-Z depth
    // test, back faces culled (mirrored models too; singular ones are skipped, see mesh_draw.hpp). Call between
    // begin_scene() and end_scene(). Which materials' draws it records follows the capture: opaque before
    // capture_scene_color(), transparent after it, so the same list can be passed each time.
    void draw_meshes(const Frame& frame, std::span<const MeshDraw> draws) noexcept;
    // Copies the scene drawn so far (color and depth) for the transparent materials (scene_color.hpp), which ends the
    // opaque pass and starts the transparent one. At most once per frame, between begin_scene() and end_scene(); skip
    // it when nothing transparent is drawn.
    void capture_scene_color(const Frame& frame) noexcept;
    // Temporal anti-aliasing: draws the dynamic draws of `draws` (MeshDraw::dynamic, with
    // previous_model) into this frame's motion-vector image, so end_frame()'s resolve reprojects their pixels by
    // their own motion. Call after end_scene() and before end_frame(), at most once per frame, every frame the game
    // moves things (a frame without it resolves dynamic pixels by camera motion). Records
    // nothing with TAA off or without dynamic draws. Timed with the "tonemap" pass (kGpuPassNames keeps its shape).
    void draw_motion_vectors(const Frame& frame, std::span<const MeshDraw> draws) noexcept;
    // Particles for this frame, which end_frame() draws over the resolved scene, before tonemapping (particles.hpp). Call
    // between end_scene() and end_frame(), as often as wanted: up to kMaxParticleSprites in all, in order.
    void draw_particles(const Frame& frame, std::span<const ParticleSprite> sprites) noexcept;
    // Tonemaps the HDR target into the swapchain image, draws `overlays` over it in order (OverlayDraw), submits and
    // presents.
    void end_frame(const Frame& frame, std::span<const OverlayDraw> overlays = {});
    // Whether begin_frame() can start a frame without blocking. Under FIFO, begin_frame() would
    // otherwise wait in vkAcquireNextImageKHR until a vblank frees an image (≈ a whole frame at 60 Hz), and the loop
    // could read no input meanwhile. Checks the next slot's fence and tries to acquire an image with a zero timeout;
    // an image it gets is kept for the next begin_frame(). Mailbox and immediate never block there: always true.
    // Also true whenever begin_frame() has other work to do first (minimized, a rebuild due, failed), so it handles
    // those as before. Never blocks.
    [[nodiscard]] bool frame_ready() noexcept;

    // Adds a material (a fragment shader lit through lighting.glsl, see MaterialDesc in mesh_draw.hpp) for
    // draw_meshes(), and returns its index for MeshDraw::material / MeshRenderer::material. Call at load time: it
    // creates pipelines (through the pipeline cache).
    [[nodiscard]] std::expected<std::uint32_t, std::string> add_material(const MaterialDesc& desc)
    {
        return add_lit_material(gpu_, pipeline_cache_, lit_, desc);
    }

    // RendererDesc::taa_samples after clamping; 1 when temporal anti-aliasing is off (don't jitter then).
    [[nodiscard]] std::uint32_t taa_samples() const noexcept { return taa_samples_; }
    // The next end_frame() resolves without history (its output is that frame alone): call on camera cuts
    // (teleports, view changes, level loads), where reprojecting the old image would only ghost. Swapchain
    // recreation resets the history too.
    void reset_temporal_history() noexcept { history_valid_ = false; }

    // Linear multiplier applied to the HDR image before tonemapping.
    void set_exposure(float exposure) noexcept { exposure_ = exposure; }

    // Makes the next end_frame() copy its image (after tonemapping; the copy before the overlays counts in their time) for
    // take_capture(). False, and nothing requested, when the swapchain images can't be copied from (the surface
    // doesn't offer TRANSFER_SRC). Meant for occasional screenshots: each capture allocates a readback buffer.
    bool request_capture(CaptureStage stage = CaptureStage::Final) noexcept;
    // The requested capture once the GPU has finished that frame (read in a later begin_frame(), like the GPU
    // times), then empty again. Empty also when the capture failed (logged).
    [[nodiscard]] std::optional<CapturedImage> take_capture() noexcept { return std::exchange(capture_, std::nullopt); }
    // True once after a begin_frame()/end_frame() did capture work that allocates (creating the readback buffer,
    // copying its pixels out), whether or not the frame went on to render: the caller reports that iteration's
    // heap allocations as one-off (LoopControl::mark_one_off(), HANDBOOK A-088). Read it every iteration.
    [[nodiscard]] bool take_capture_work() noexcept { return std::exchange(capture_work_, false); }

    // GPU times of the most recently completed frame (from timestamp queries). Each measurement is returned once;
    // empty if there is no new one since the last call.
    [[nodiscard]] std::optional<GpuFrameTimes> take_gpu_times() noexcept
    {
        return std::exchange(last_gpu_times_, std::nullopt);
    }

    // Gives back the images frame_ready() acquired but no frame used: waits on each held slot's acquire semaphore in
    // an empty submit, so the semaphore is unsignalled again before the swapchain is rebuilt or destroyed (reusing
    // or destroying it with a pending signal is invalid). The rebuild and the destructor call it before
    // vkDeviceWaitIdle; public so the presentation self test can check its result (failed() stays false). A slot
    // whose submit fails keeps its image (failed() is then true and no frame acquires on it again).
    void drop_held_images() noexcept;
    // Waits until the GPU has finished every submitted frame. Call it before reading failed() for an exit code: a GPU
    // hang in the last frames is only reported by a wait.
    void wait_idle() noexcept;
    // Whether the next frame's slot holds an image frame_ready() acquired early (for the presentation self test).
    [[nodiscard]] bool holds_early_image() const noexcept { return slots_[slot_index_].image_held; }

    // Makes the next begin_frame() rebuild the swapchain, as a resize would (with any image frame_ready() holds given
    // back first). For changes the surface doesn't report itself; the presentation self test uses it.
    void request_swapchain_rebuild() noexcept { swapchain_dirty_ = true; }

    // True after an unrecoverable Vulkan error (device lost, out of memory); no further frames are rendered.
    [[nodiscard]] bool failed() const noexcept { return failed_; }

    [[nodiscard]] const Swapchain& swapchain() const noexcept { return swapchain_; }
    [[nodiscard]] const GpuContext& gpu() const noexcept { return gpu_; }
    // The process's pipeline cache, for subsystems that create their own overlay or helper pipelines (Kiln's ui).
    [[nodiscard]] PipelineCache& pipeline_cache() noexcept { return pipeline_cache_; }
    // Shared vertex and index buffers for all meshes; fill at load time through an UploadBatch (mesh.hpp).
    [[nodiscard]] MeshPool& meshes() noexcept { return meshes_; }
    [[nodiscard]] const Environment& environment() const noexcept { return environment_; }
    [[nodiscard]] const ReflectionProbe& reflection_probe() const noexcept { return reflection_probe_; }

private:
    struct FrameSlot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence in_flight = VK_NULL_HANDLE;           // signalled when the GPU finished this slot's last submit
        VkSemaphore image_acquired = VK_NULL_HANDLE;  // signalled when the acquired image is ready
        VkQueryPool timestamps = VK_NULL_HANDLE;      // kTimestampCount queries: frame start, after each pass
        bool timestamps_written = false;
        std::uint64_t tag = 0;                        // begin_frame()'s tag, for the timestamps and the capture
        Buffer frame_data;                            // FrameData, mapped; written only after in_flight signals
        Buffer particles;                             // kMaxParticleSprites ParticleSprites, mapped, likewise
        Buffer capture;                               // request_capture()'s copy of this slot's frame, if any
        VkExtent2D capture_extent{};
        bool capture_bgra = true;
        // frame_ready()'s early acquire: image_acquired is signalled (or pending) for held_image, which the slot's
        // next begin_frame() uses instead of acquiring.
        bool image_held = false;
        bool held_suboptimal = false; // the early acquire returned VK_SUBOPTIMAL_KHR: rebuild after this frame
        std::uint32_t held_image = 0;
    };

    Renderer(GpuContext& gpu, Window& window, Swapchain swapchain) noexcept;

    [[nodiscard]] std::expected<void, std::string> create_frame_slots();
    [[nodiscard]] std::expected<void, std::string> create_pipelines();
    [[nodiscard]] std::expected<void, std::string> create_sky_pipeline();
    [[nodiscard]] std::expected<void, std::string> create_lit_pipeline();
    [[nodiscard]] std::expected<void, std::string> create_targets();
    void write_timestamp(VkCommandBuffer cmd, std::uint32_t query) noexcept;
    // Draws this frame's particles into the HDR target and returns it. With `resolved` (the temporal resolve's output),
    // onto a copy of that: it is the next frame's history, where they would leave trails.
    const Image& record_particle_pass(const Frame& frame, const Image* resolved) noexcept;
    // Tonemaps `source` (COLOR_ATTACHMENT_OPTIMAL, written by the scene or the resolve) into the swapchain image.
    void record_tonemap(const Frame& frame, const Image& source) noexcept;
    // Draws `overlays` over the tonemapped swapchain image (end_frame()), timed as the "overlay" pass.
    void record_overlays(const Frame& frame, std::span<const OverlayDraw> overlays) noexcept;
    [[nodiscard]] std::expected<void, std::string> create_present_semaphores();
    void destroy_present_semaphores() noexcept;
    void read_timestamps(FrameSlot& slot) noexcept;
    void read_capture(FrameSlot& slot);
    // Creates the slot's capture buffer if a capture was requested; false if not, or if that failed (logged).
    [[nodiscard]] bool create_capture_buffer(const Frame& frame, FrameSlot& slot);
    // Copies the swapchain image (COLOR_ATTACHMENT_OPTIMAL) into the slot's capture buffer and leaves it for the overlays
    // (BeforeOverlays) or for presentation (Final).
    void record_capture(const Frame& frame, const FrameSlot& slot, CaptureStage stage) noexcept;
    void fail(std::string_view what, VkResult result) noexcept;
    bool recreate_swapchain();

    GpuContext& gpu_;
    Window& window_;
    Swapchain swapchain_;
    PipelineCache pipeline_cache_;
    DescriptorSetLayout tonemap_inputs_; // binding 0: the HDR image (sampled, read with texelFetch)
    GraphicsPipeline tonemap_;           // created for tonemap_format_
    SkyPipeline sky_;
    TemporalResolve temporal_; // created only when taa_samples_ > 1
    MotionVectorPipelines motion_; // likewise
    GraphicsPipeline particles_;
    LitPipelines lit_;
    MeshPool meshes_;
    Environment environment_;
    ShadowMap shadow_map_;
    ReflectionProbe reflection_probe_;
    AmbientOcclusion occlusion_;
    FrameData frame_data_{}; // this frame's data as set_frame_data() received it (the probe capture's base)
    VkFormat tonemap_format_ = VK_FORMAT_UNDEFINED;
    // One of each for all frames in flight: frames are serialized on the queue by the barriers in begin_frame().
    Image hdr_;
    Image depth_;
    Image scene_color_; // copy of hdr_ for transparent materials (capture_scene_color())
    Image scene_depth_; // copy of depth_, likewise (the transparent pass tests against depth_ while sampling this)
    AmbientOcclusionImages occlusion_images_;
    SceneSamplers scene_samplers_;
    // Temporal anti-aliasing history (taa_samples_ > 1): end_frame() resolves into history_[history_write_],
    // reading the other one when history_valid_, then flips.
    std::array<Image, 2> history_;
    std::uint32_t history_write_ = 0;
    bool history_valid_ = false;
    // Motion vectors (draw_motion_vectors()): motion_images_[history_write_] is this frame's, the other the
    // previous frame's. Each flag says whether that frame drew any: an image is only read under its own flag, so a
    // stale one (from two or more frames ago, when the frames between drew none) is never consulted.
    std::array<Image, 2> motion_images_;
    bool motion_drawn_ = false;          // this frame
    bool previous_motion_drawn_ = false; // the frame the history was resolved in
    bool motion_recorded_ = false;       // draw_motion_vectors() was called this frame
    std::uint32_t particle_count_ = 0; // draw_particles(), this frame
    std::uint32_t taa_samples_ = 1;
    float exposure_ = 1.0f;
    bool in_scene_ = false;
    // Which material pass draw_meshes() records: opaque, then transparent after the capture.
    MaterialPass scene_pass_ = MaterialPass::Opaque;
    bool scene_recorded_ = false;
    bool shadows_recorded_ = false;
    bool probe_recorded_ = false;
    bool occlusion_recorded_ = false;
    bool frame_data_written_ = false;
    std::array<FrameSlot, kFramesInFlight> slots_{};
    // One per swapchain image: presentation may still be reading a semaphore after its frame slot is reused.
    std::vector<VkSemaphore> render_finished_;
    std::uint32_t slot_index_ = 0;
    bool swapchain_dirty_ = false;
    bool failed_ = false;
    std::optional<GpuFrameTimes> last_gpu_times_;
    bool capture_requested_ = false;
    CaptureStage capture_stage_ = CaptureStage::Final;
    bool capture_work_ = false; // take_capture_work()
    std::optional<CapturedImage> capture_;
    double timestamp_period_ns_ = 0.0;
    std::uint64_t timestamp_mask_ = 0;
};

} // namespace kiln
