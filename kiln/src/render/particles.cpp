#include "kiln/render/particles.hpp"

#include "kiln/core/assert.hpp"

#include <glm/common.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace kiln {
namespace {

struct ParticlePush {
    VkDeviceAddress frame_data = 0;
    VkDeviceAddress sprites = 0;
    float height = 0.0f;
    float reserved = 0.0f;
};
static_assert(sizeof(ParticlePush) == 24, "ParticlePush must match particle.vert's push constants");

} // namespace

ParticleSystem::ParticleSystem(std::size_t capacity, std::uint64_t seed)
    : capacity_{capacity}, seed_{seed}, random_state_{seed}
{
    particles_.reserve(capacity);
    sprites_.reserve(capacity);
}

void ParticleSystem::clear() noexcept
{
    particles_.clear();
    random_state_ = seed_;
}

// SplitMix64. Not <random>: its distributions differ between standard libraries.
float ParticleSystem::random(float from, float to) noexcept
{
    random_state_ += 0x9e3779b97f4a7c15u;
    std::uint64_t bits = random_state_;
    bits = (bits ^ (bits >> 30u)) * 0xbf58476d1ce4e5b9u;
    bits = (bits ^ (bits >> 27u)) * 0x94d049bb133111ebu;
    bits ^= bits >> 31u;
    const float unit = static_cast<float>(bits >> 40u) * (1.0f / 16777216.0f); // 24 bits: 0 to just under 1
    return from + ((to - from) * unit);
}

glm::vec3 ParticleSystem::random_direction() noexcept
{
    const float y = random(-1.0f, 1.0f); // even over the sphere, as its slices of equal height have equal areas
    const float turn = random(0.0f, 2.0f * std::numbers::pi_v<float>);
    const float level = std::sqrt(std::max(1.0f - (y * y), 0.0f));
    return {level * std::cos(turn), y, level * std::sin(turn)};
}

void ParticleSystem::emit(const ParticleEffect& effect, const glm::vec3& position, const glm::vec3& velocity) noexcept
{
    KILN_ASSERT(effect.life_min > 0.0f, "a particle needs a life");
    const std::size_t count = std::min<std::size_t>(effect.count, capacity_ - particles_.size());
    for (std::size_t i = 0; i < count; ++i) {
        // One draw per statement: the order of evaluation inside an initializer's calls must not decide the numbers.
        const glm::vec3 way = random_direction();
        const float speed = random(effect.speed_min, effect.speed_max);
        const float life = random(effect.life_min, effect.life_max);
        const float scale = random(effect.scale_min, effect.scale_max);
        glm::vec3 offset{0.0f};
        if (effect.radius > 0.0f) {
            offset = random_direction();
            offset *= effect.radius * std::cbrt(random(0.0f, 1.0f)); // even over the ball
        }
        particles_.push_back({.position = position + offset,
                              .velocity = velocity + (way * speed),
                              .age = 0.0f,
                              .life = life,
                              .size_start = effect.size_start * scale,
                              .size_end = effect.size_end * scale,
                              .color_start = effect.color_start,
                              .color_end = effect.color_end,
                              .cover = effect.cover,
                              .fade_in = effect.fade_in,
                              .gravity = effect.gravity,
                              .drag = effect.drag,
                              .stretch = effect.stretch,
                              .twinkle = effect.twinkle}); // within the reserved capacity: doesn't allocate
    }
}

void ParticleSystem::update(float dt) noexcept
{
    for (Particle& p : particles_) {
        p.age += dt;
        p.velocity *= std::exp(-p.drag * dt);
        p.velocity.y -= p.gravity * dt;
        p.position += p.velocity * dt;
    }
    std::erase_if(particles_, [](const Particle& p) { return !(p.age < p.life); }); // keeps the order
}

std::span<const ParticleSprite> ParticleSystem::sprites() noexcept
{
    sprites_.clear();
    for (const Particle& p : particles_) {
        const float t = p.age / p.life;
        const float fade = t < p.fade_in ? t / p.fade_in : (1.0f - t) / (1.0f - p.fade_in);
        sprites_.push_back({.position = p.position,
                            .size = glm::mix(p.size_start, p.size_end, t),
                            .streak = p.velocity * p.stretch,
                            .twinkle = p.twinkle,
                            .color = glm::vec4{glm::mix(p.color_start, p.color_end, t), p.cover} * fade});
    }
    return sprites_;
}

std::expected<GraphicsPipeline, std::string> create_particle_pipeline(const GpuContext& gpu, const PipelineCache& cache,
                                                                      VkFormat color_format, VkFormat depth_format,
                                                                      std::string_view debug_name)
{
    auto vertex = ShaderModule::load(gpu, "particle.vert");
    if (!vertex) {
        return std::unexpected(std::move(vertex.error()));
    }
    auto fragment = ShaderModule::load(gpu, "particle.frag");
    if (!fragment) {
        return std::unexpected(std::move(fragment.error()));
    }
    return GraphicsPipeline::create(gpu, cache,
                                    {.vertex = vertex->handle(),
                                     .fragment = fragment->handle(),
                                     .cull_mode = VK_CULL_MODE_NONE,
                                     .depth_format = depth_format,
                                     .depth_write = false,
                                     .color_formats = std::span{&color_format, 1},
                                     .blend = BlendMode::PremultipliedAlpha,
                                     .push_constant_size = sizeof(ParticlePush),
                                     .debug_name = debug_name});
}

void record_particles(VkCommandBuffer cmd, const GraphicsPipeline& pipeline, VkDeviceAddress frame_data,
                      VkDeviceAddress sprites, std::uint32_t count, std::uint32_t height) noexcept
{
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    const ParticlePush push{.frame_data = frame_data, .sprites = sprites, .height = static_cast<float>(height)};
    vkCmdPushConstants(cmd, pipeline.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push),
                       &push);
    vkCmdDraw(cmd, 6, count, 0, 0);
}

} // namespace kiln
