#pragma once

// Taw's game state and per-tick logic. Driven by kiln::run_game_loop().

#include <kiln/core/action_map.hpp>
#include <kiln/core/game_loop.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/scene/scene.hpp>

#include <glm/vec3.hpp>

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

    void tick(const kiln::TickContext& ctx);
    void render(const kiln::FrameContext& ctx);

private:
    kiln::Renderer& renderer_;
    kiln::ActionMap<Action> actions_;
    kiln::Scene scene_;
    kiln::Entity marble_;
    glm::vec3 spawn_position_{0.0f};
};

} // namespace taw
