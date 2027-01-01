#pragma once

// The whole game under test: created on the real window with its files in a temporary directory, never the user's.

#include "taw_game.hpp"
#include "tests/support.hpp"

#include <kiln/platform/keyboard.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace taw::tests {

// A friend of TawGame, so its steps can read and set up the game's state.
struct GameTests {
    Checker& c;
    kiln::Renderer& renderer;
    kiln::Window& window;
    TawGame& game; // on course 1 at first
    std::filesystem::path root; // its progress, ghosts and courses
    kiln::LoopControl control{};
    kiln::Keyboard keyboard{};
    std::uint64_t now = 0;

    void run_ticks(int count); // without pumping events
    void place_on(const CourseLine& line);
    void cross_finish();
    [[nodiscard]] std::size_t ghost_samples() const;

    void test_switching();
    void test_splits();
    void test_view_after_fall();
    void test_pickups();
    void test_found_stars();
    void test_ghosts();
    void test_generated_courses();
    void test_collapse();   // collapse.cpp
    void test_controller(); // controller.cpp
};

// Creates the game, calls run(tests) and removes its files again.
void with_game(kiln::GpuContext& gpu, kiln::Window& window, Checker& c, void (*run)(GameTests&));

} // namespace taw::tests
