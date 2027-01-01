#pragma once

// Particles: bursts and trails of small soft sprites, glowing (sparks) or covering (dust).
//
//   kiln::ParticleSystem particles{1024};                     // at load time: nothing allocates after this
//   particles.emit(kSparks, position, velocity);              // a ParticleEffect, plain data of the game's
//   particles.update(dt);
//   renderer.draw_particles(*frame, particles.sprites());     // between end_scene() and end_frame()
//
// Simulated on the CPU, as the counts are small: the same seed and the same calls repeat exactly. Particles don't collide, aren't lit and cast no shadow.
// Drawn over the resolved image, before tonemapping: temporal anti-aliasing would average a spark a few pixels wide away.
// They are tested against the opaque scene's depth, so a transparent material neither hides nor refracts them.

#include "kiln/render/pipeline.hpp"
#include "kiln/render/vulkan.hpp"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kiln {

class GpuContext;

// What one emit() makes. Each particle draws its own value between a pair's `min` and `max`, and goes from `start` to `end`
// over its life. Lengths in metres, times in seconds, colours linear (may exceed 1).
struct ParticleEffect {
    std::uint32_t count = 16;
    float radius = 0.0f; // born anywhere within this distance of the given position
    float speed_min = 1.0f; // in a random direction, added to the given velocity
    float speed_max = 2.0f;
    float life_min = 0.4f; // more than 0
    float life_max = 0.8f;
    float size_start = 0.03f; // from the middle to the edge
    float size_end = 0.0f;
    float scale_min = 1.0f; // each one's size, times this
    float scale_max = 1.0f;
    glm::vec3 color_start{1.0f}; // the light it adds
    glm::vec3 color_end{1.0f};
    float cover = 0.0f;   // the share of the light behind it that it blocks: 0 for sparks, towards 1 for dust
    float fade_in = 0.0f; // the share of its life it takes to appear; it fades out over the rest
    float gravity = 0.0f; // m/s² downwards
    float drag = 0.0f;    // the share of its speed lost per second, as a rate (1/s)
    float stretch = 0.0f; // drawn as a streak this many seconds of its motion long
    float twinkle = 0.0f; // its shape: 0 a soft dot, 1 a small light with four thin rays, upright unless it is a streak
};

// One particle as particle.vert reads it (std430).
struct ParticleSprite {
    glm::vec3 position{0.0f};
    float size = 0.0f;
    glm::vec3 streak{0.0f}; // world space, from one end of the streak to the other; 0: round
    float twinkle = 0.0f; // ParticleEffect::twinkle
    glm::vec4 color{0.0f}; // rgb: the light it adds, a: the share of the light behind it that it blocks
};
static_assert(sizeof(ParticleSprite) == 48, "ParticleSprite must match particle.vert");

class ParticleSystem {
public:
    explicit ParticleSystem(std::size_t capacity, std::uint64_t seed = 1);

    // Adds effect.count particles, or as many as still fit.
    void emit(const ParticleEffect& effect, const glm::vec3& position, const glm::vec3& velocity = glm::vec3{0.0f}) noexcept;
    // Ages and moves them all by `dt` seconds and drops those past their life.
    void update(float dt) noexcept;
    // Empty, and back at its seed: the same calls after it look the same again.
    void clear() noexcept;

    [[nodiscard]] std::size_t size() const noexcept { return particles_.size(); }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    // The particles as they look now, oldest first (they aren't sorted by distance); valid until the next call.
    [[nodiscard]] std::span<const ParticleSprite> sprites() noexcept;

private:
    struct Particle {
        glm::vec3 position;
        glm::vec3 velocity;
        float age;
        float life;
        float size_start;
        float size_end;
        glm::vec3 color_start;
        glm::vec3 color_end;
        float cover;
        float fade_in;
        float gravity;
        float drag;
        float stretch;
        float twinkle;
    };

    [[nodiscard]] float random(float from, float to) noexcept;
    [[nodiscard]] glm::vec3 random_direction() noexcept;

    std::size_t capacity_;
    std::uint64_t seed_;
    std::uint64_t random_state_;
    std::vector<Particle> particles_;     // reserved once
    std::vector<ParticleSprite> sprites_; // likewise
};

// The most sprites drawn in one frame; more are left out.
inline constexpr std::uint32_t kMaxParticleSprites = 4096;

// Blends over `color_format` and tests against `depth_format` (reverse-Z) without writing it.
[[nodiscard]] std::expected<GraphicsPipeline, std::string> create_particle_pipeline(const GpuContext& gpu,
                                                                                    const PipelineCache& cache,
                                                                                    VkFormat color_format,
                                                                                    VkFormat depth_format,
                                                                                    std::string_view debug_name);

// Draws `count` ParticleSprites at the address `sprites` inside an active rendering pass `height` pixels high. Without the
// frame data's jitter: the resolved image under them has none.
void record_particles(VkCommandBuffer cmd, const GraphicsPipeline& pipeline, VkDeviceAddress frame_data,
                      VkDeviceAddress sprites, std::uint32_t count, std::uint32_t height) noexcept;

} // namespace kiln
