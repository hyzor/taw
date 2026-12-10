#pragma once

// Taw's game state and per-tick logic. Driven by kiln::run_game_loop().

#include <kiln/core/action_map.hpp>
#include <kiln/core/game_loop.hpp>
#include <kiln/render/camera.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/scene/scene.hpp>

#include <glm/vec3.hpp>

#include <expected>
#include <string>

namespace taw {

enum class Action {
    RollForward,
    RollBack,
    RollLeft,
    RollRight,
    Reset,
    Quit,
    Count,
};

class TawGame {
public:
    explicit TawGame(kiln::Renderer& renderer);

    // Generates and uploads the game's meshes. Call once before the loop starts.
    [[nodiscard]] std::expected<void, std::string> load();

    void tick(const kiln::TickContext& ctx);
    bool render(const kiln::FrameContext& ctx); // false when no frame was drawn

private:
    kiln::Renderer& renderer_;
    kiln::ActionMap<Action> actions_;
    kiln::Scene scene_;
    kiln::Entity marble_;
    kiln::MeshRange cube_mesh_; // placeholder geometry, drawn from Step 4.7
    glm::vec3 spawn_position_{0.0f};
    double time_ = 0.0; // seconds of rendered time, for shaders
};

} // namespace taw
