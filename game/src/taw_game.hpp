#pragma once

// Taw's game state and per-tick logic. Driven by kiln::run_game_loop().

#include <kiln/core/action_map.hpp>
#include <kiln/core/game_loop.hpp>
#include <kiln/render/camera.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/scene/scene.hpp>

#include <glm/vec3.hpp>

#include <cstdint>
#include <expected>
#include <string>

namespace taw {

enum class Action {
    RollForward,
    RollBack,
    RollLeft,
    RollRight,
    Reset,
    NextMarble,
    Quit,
    Count,
};

class TawGame {
public:
    // `marble_seed` picks the marble's look (marble_look.hpp); N steps to the next seed.
    TawGame(kiln::Renderer& renderer, std::uint32_t marble_seed);

    // Generates and uploads the game's meshes and builds the lighting test scene. Call once before the loop starts.
    [[nodiscard]] std::expected<void, std::string> load();

    void tick(const kiln::TickContext& ctx);
    bool render(const kiln::FrameContext& ctx); // false when no frame was drawn

private:
    // Sets the marble's glass params from marble_seed_ and logs its look.
    void apply_marble_seed();

    kiln::Renderer& renderer_;
    kiln::ActionMap<Action> actions_;
    kiln::Scene scene_;
    kiln::Entity marble_;
    kiln::MeshRenderer marble_renderer_; // set at load; its params carry the seed
    std::uint32_t marble_seed_ = 1;
    glm::vec3 marble_tint_{1.0f}; // the look's glass transmittance, for its sun occluder
    glm::vec3 spawn_position_{0.0f};
    double time_ = 0.0; // seconds of rendered time, for shaders
};

} // namespace taw
