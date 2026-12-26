// Self tests: the game played on a (virtual) controller, the keyboard and the mouse (PLAN 14.3).

#include "tests/game_tests.hpp"

#include "camera_turn.hpp"
#include "courses.hpp"
#include "marble.hpp"
#include "marble_look.hpp"
#include "menu.hpp"
#include "progress.hpp"
#include "rumble.hpp"
#include "settings.hpp"
#include "run.hpp"
#include "taw_game.hpp"
#include "tests/support.hpp"

#include <kiln/core/game_loop.hpp>
#include <kiln/core/log.hpp>
#include <kiln/platform/events.hpp>
#include <kiln/platform/gamepad.hpp>
#include <kiln/platform/keyboard.hpp>
#include <kiln/platform/virtual_gamepad.hpp>
#include <kiln/platform/window.hpp>
#include <kiln/physics/physics.hpp>
#include <kiln/render/environment.hpp>
#include <kiln/render/fly_camera.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/gpu_memory.hpp>
#include <kiln/render/mesh.hpp>
#include <kiln/render/mesh_draw.hpp>
#include <kiln/render/pipeline.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/render/scene_color.hpp>
#include <kiln/render/shadow.hpp>
#include <kiln/render/upload.hpp>

#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

namespace taw::tests {

// Each step pumps the events and runs one tick, as the loop does.
void GameTests::test_controller()
{
    kiln::log::info("Taw self test: the game's controls");
    using kiln::PadButton;
    auto gamepad = kiln::Gamepad::create();
    if (c.expect(gamepad, "controller support starts") == nullptr || !game.change_course(0, control)) {
        c.check(false, "the controller test starts on course 1");
        return;
    }
    kiln::Gamepad& pad = **gamepad;
    // On a desktop the test's window may have lost the focus, and the controller is let go without it.
    kiln::pump_events(window, keyboard, &pad);
    kiln::testing::push_focus(window, true);
    const auto step = [&] {
        kiln::pump_events(window, keyboard, &pad);
        game.tick(kiln::TickContext{
            .keyboard = keyboard, .dt = 1.0 / 240.0, .tick = now++, .control = control, .gamepad = &pad});
    };
    std::optional<kiln::testing::VirtualGamepad> ps5{std::in_place, kiln::testing::VirtualGamepad::Kind::PlayStation5};
    if (!ps5->connected()) {
        c.check(false, "a virtual controller connects");
        return;
    }
    step();
    const auto press = [&](PadButton button) {
        bool sent = ps5->set_button(button, true);
        step();
        sent = ps5->set_button(button, false) && sent;
        step();
        return sent;
    };
    const auto tilt = [&](const glm::vec2& stick, int ticks) {
        const bool sent = ps5->set_stick(stick);
        for (int i = 0; i < ticks; ++i) {
            step();
        }
        return sent;
    };

    // How far the marble is pushed from the start in half a second, by whatever `hold` keeps down.
    const auto speed_after = [&](const auto& hold, const auto& let_go) {
        game.restart_run();
        hold();
        for (int i = 0; i < 120; ++i) {
            step();
        }
        const glm::vec3 velocity = game.physics().linear_velocity(game.marble_body_);
        let_go();
        step();
        return velocity;
    };
    const auto set_key = [&](kiln::Key key, bool down) { keyboard.set_key(static_cast<std::uint16_t>(key), down); };
    const auto w_key = [&](bool down) { set_key(kiln::Key::W, down); };
    const glm::vec3 by_key = speed_after([&] { w_key(true); }, [&] { w_key(false); });
    bool sent = true;
    const auto stick_up = [&](float y) { sent = ps5->set_stick({0.0f, y}) && sent; };
    const glm::vec3 by_stick = speed_after([&] { stick_up(1.0f); }, [&] { stick_up(0.0f); });
    const glm::vec3 by_half = speed_after([&] { stick_up(0.55f); }, [&] { stick_up(0.0f); });
    const glm::vec3 by_both = speed_after([&] { w_key(true); stick_up(1.0f); }, [&] { w_key(false); stick_up(0.0f); });
    const float full = glm::length(by_key);
    c.check(sent && full > 0.1f && glm::distance(by_key, by_stick) < 0.01f * full &&
                glm::distance(by_key, by_both) < 0.01f * full && glm::length(by_half) > 0.3f * full &&
                glm::length(by_half) < 0.7f * full,
            "a full stick pushes as a key does, half a stick about half, and both together no harder");

    // D pushes as hard as W, to the right. The arrows don't push. In the fly camera WASD moves and only the arrows turn.
    const glm::vec3 by_d = speed_after([&] { set_key(kiln::Key::D, true); }, [&] { set_key(kiln::Key::D, false); });
    const float yaw = game.follow_camera_.settings().yaw;
    const glm::vec2 right = camera_relative({1.0f, 0.0f}, yaw) * glm::length(glm::vec2{by_key.x, by_key.z});
    const glm::vec3 by_up = speed_after([&] { set_key(kiln::Key::Up, true); }, [&] { set_key(kiln::Key::Up, false); });
    c.check(glm::distance(glm::vec2{by_d.x, by_d.z}, right) < 0.02f * full && glm::length(by_up) < 0.01f * full &&
                game.run_.state() == RunState::Ready,
            "D pushes to the right as hard as W ahead, and the up arrow not at all");
    game.restart_run();
    game.flying_ = true;
    const auto fly_with = [&](kiln::Key key) {
        set_key(key, true);
        for (int i = 0; i < 60; ++i) {
            step();
        }
        set_key(key, false);
        step();
        return game.fly_camera_;
    };
    const kiln::FlyCamera parked = game.fly_camera_;
    const kiln::FlyCamera moved = fly_with(kiln::Key::W);
    const kiln::FlyCamera looked = fly_with(kiln::Key::Up);
    game.flying_ = false;
    c.check(glm::distance(moved.position(), parked.position()) > 0.1f && moved.yaw() == parked.yaw() &&
                moved.pitch() == parked.pitch() && looked.pitch() > moved.pitch() + 0.05f &&
                game.run_.state() == RunState::Ready,
            "in the fly camera W moves without turning, the up arrow looks up, and neither rolls the marble");

    // The right stick and the side arrows turn the camera while held, and Q and E don't. The push then goes where the
    // camera looks. A fall keeps the heading, a click swings back to the course's, and a restart is there at once.
    game.restart_run();
    const float heading = game.follow_camera_.settings().yaw;
    const auto turned = [&] { return game.follow_camera_.settings().yaw - heading; };
    const auto steps = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) {
            step();
        }
    };
    sent = ps5->set_right_stick({1.0f, 0.0f});
    steps(120);
    sent = ps5->set_right_stick({0.0f, 0.0f}) && sent;
    steps(120);
    const float by_right_stick = turned();
    const bool clock_waits = game.run_.state() == RunState::Ready;
    sent = tilt({0.0f, 1.0f}, 60) && sent;
    const glm::vec3 rolled = game.physics().linear_velocity(game.marble_body_);
    sent = tilt({0.0f, 0.0f}, 1) && sent;
    const glm::vec2 ahead = camera_relative({0.0f, 1.0f}, game.follow_camera_.settings().yaw);
    const float along = glm::dot(glm::normalize(glm::vec2{rolled.x, rolled.z}), ahead);
    game.respawn(game.respawn_position());
    step();
    const bool kept = std::abs(turned() - by_right_stick) < 0.01f; // it may still be easing out
    sent = press(PadButton::RightStick) && sent;
    steps(360);
    const bool back = std::abs(turned()) < 0.01f;
    const auto turned_by = [&](kiln::Key key) {
        game.restart_run();
        set_key(key, true);
        steps(120);
        set_key(key, false);
        steps(120);
        return turned();
    };
    const float by_right_arrow = turned_by(kiln::Key::Right);
    const float by_left_arrow = turned_by(kiln::Key::Left);
    const bool by_q_or_e = turned_by(kiln::Key::Q) != 0.0f || turned_by(kiln::Key::E) != 0.0f;
    game.restart_run();
    c.check(sent && std::abs(by_right_stick + (0.5f * kCameraTurnSpeed)) < 0.05f &&
                std::abs(by_right_arrow - by_right_stick) < 0.02f && std::abs(by_left_arrow + by_right_stick) < 0.02f &&
                !by_q_or_e && clock_waits && along > 0.99f && kept && back && turned() == 0.0f,
            std::format("the right stick and the side arrows turn the camera ({:.2f}, {:.2f} and {:.2f} rad) and the push "
                        "with it; a fall keeps the heading, a click and a restart don't",
                        by_right_stick, by_right_arrow, by_left_arrow));

    // The right stick and the up and down arrows tilt it, and so does the mouse, which turns it too; not under the menu.
    const auto tilted_by = [&](const auto& hold, const auto& let_go) {
        game.restart_run();
        hold();
        steps(60);
        let_go();
        steps(60);
        return game.follow_camera_.settings().tilt;
    };
    sent = true;
    const float stick_tilt = tilted_by([&] { sent = ps5->set_right_stick({0.0f, 1.0f}) && sent; },
                                       [&] { sent = ps5->set_right_stick({0.0f, 0.0f}) && sent; });
    const float up_tilt = tilted_by([&] { set_key(kiln::Key::Up, true); }, [&] { set_key(kiln::Key::Up, false); });
    const float down_tilt = tilted_by([&] { set_key(kiln::Key::Down, true); }, [&] { set_key(kiln::Key::Down, false); });
    const auto by_mouse = [&] {
        game.restart_run();
        sent = kiln::testing::push_mouse_motion(window, 100.0f, -40.0f) && sent;
        step();
        return glm::vec2{turned(), game.follow_camera_.settings().tilt};
    };
    const glm::vec2 mouse_off = by_mouse();
    game.options_.mouse_camera = true;
    const glm::vec2 mouse_on = by_mouse();
    game.menu_.open_menu();
    const glm::vec2 under_menu = by_mouse();
    const bool pointer_free = !window.pointer_captured();
    game.menu_.close();
    game.options_.mouse_camera = false;
    step();
    game.restart_run();
    c.check(sent && stick_tilt > 0.1f && std::abs(up_tilt - stick_tilt) < 0.02f && std::abs(down_tilt + up_tilt) < 0.02f,
            std::format("the right stick and the up and down arrows tilt the camera ({:.2f}, {:.2f} and {:.2f} rad)",
                        stick_tilt, up_tilt, down_tilt));
    c.check(sent && mouse_off == glm::vec2{0.0f} &&
                glm::distance(mouse_on, glm::vec2{-100.0f, 40.0f} * kMouseTurn) < 1e-4f &&
                under_menu == glm::vec2{0.0f} && pointer_free && !window.pointer_captured(),
            "the mouse turns and tilts the camera in play, and is let go under the menu");

    // The jump: it lifts the marble by its height from the ground, and not again in the air. A run with it counts (G-120).
    const auto highest = [&](float height, bool twice) {
        game.marble_tuning_.jump_height = height;
        game.restart_run();
        steps(60);
        const float from = game.physics().position(game.marble_body_).y;
        sent = press(PadButton::South) && sent;
        float most = 0.0f;
        for (int i = 0; i < 100; ++i) {
            if (twice && i == 8) { // sooner than a late jump's time
                sent = press(PadButton::South) && sent;
            }
            step();
            most = std::max(most, game.physics().position(game.marble_body_).y - from);
        }
        return most;
    };
    sent = true;
    const bool on_by_default = game.marble_tuning_.jump_height == kJumpHeight;
    const float no_jump = highest(0.0f, false);
    const bool untouched = game.run_.state() == RunState::Ready;
    // Pressed while off, or in the air before flying: forgotten, not kept for later.
    sent = press(PadButton::South) && sent;
    game.marble_tuning_.jump_height = kJumpHeight;
    step();
    const bool forgotten = game.run_.state() == RunState::Ready;
    game.restart_run();
    game.respawn(game.spawn_position_ + glm::vec3{0.0f, 0.3f, 0.0f});
    sent = press(PadButton::South) && sent;
    const bool waiting = game.jump_wanted_ > 0.0f;
    game.flying_ = true;
    step();
    const bool dropped = waiting && game.jump_wanted_ == 0.0f;
    game.flying_ = false;
    const float once = highest(kJumpHeight, false);
    const bool counts = game.run_.state() == RunState::Running && !game.run_tuned_;
    const float again = highest(kJumpHeight, true);
    // Pressed just before it lands: it jumps again on touching down.
    game.restart_run();
    game.respawn(game.spawn_position_ + glm::vec3{0.0f, 0.3f, 0.0f}); // 0.25 s of falling
    steps(48);
    sent = press(PadButton::South) && sent;
    steps(24);
    const float buffered = game.physics().linear_velocity(game.marble_body_).y;
    // Pressed shortly before a landing, or at any moment of its rebound: it jumps, at once or on touching down again, and as high as ever.
    int presses = 0;
    int answered = 0;
    float highest_rebound_jump = 0.0f;
    for (const float drop : {0.5f, 1.5f, 2.5f}) {
        for (int after = -32; after < 84; after += 4) { // ticks after it lands, about
            game.restart_run();
            game.respawn(game.spawn_position_ + glm::vec3{0.0f, drop, 0.0f});
            const float rest = game.spawn_position_.y;
            steps(static_cast<int>(std::sqrt(2.0f * drop / 9.81f) * 240.0f) + after);
            sent = press(PadButton::South) && sent;
            float most = 0.0f;
            for (int i = 0; i < 120; ++i) {
                step();
                if (game.jump_wanted_ == 0.0f) {
                    most = std::max(most, game.physics().position(game.marble_body_).y - rest);
                }
            }
            ++presses;
            answered += most > kJumpHeight - 0.05f ? 1 : 0;
            highest_rebound_jump = std::max(highest_rebound_jump, most);
        }
    }
    c.check(sent && answered == presses && highest_rebound_jump < kJumpHeight + 0.05f,
            std::format("a jump pressed around a landing is never lost ({} of {}, up to {:.2f} m)", answered, presses,
                        highest_rebound_jump));
    // Pressed `ticks` after the ground went from under it, as past an edge.
    const auto after_leaving = [&](int ticks) {
        game.restart_run();
        steps(60);
        game.physics().reset(game.marble_body_, game.physics().position(game.marble_body_) + glm::vec3{0.0f, 0.6f, 0.0f},
                             glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
        steps(ticks);
        sent = press(PadButton::South) && sent;
        return game.physics().linear_velocity(game.marble_body_).y;
    };
    const float late = after_leaving(8);
    const float too_late = after_leaving(24);
    game.marble_tuning_ = MarbleTuning{};
    game.restart_run();
    c.check(sent && late > 2.5f && too_late < 0.0f,
            std::format("the marble still jumps just after leaving the ground ({:.2f} m/s), not later ({:.2f} m/s)", late,
                        too_late));
    c.check(sent && on_by_default && no_jump < 0.01f && untouched && forgotten && dropped && std::abs(once - kJumpHeight) < 0.03f && counts &&
                std::abs(again - once) < 0.01f && buffered > 1.5f,
            std::format("the jump lifts the marble {:.2f} m, no more when pressed in the air ({:.2f} m), and again if "
                        "pressed just before landing ({:.2f} m/s); off, nothing ({:.2f} m)",
                        once, again, buffered, no_jump));

    // The first push started the clock and the hints; restart, then the menu.
    sent = tilt({0.0f, 1.0f}, 5);
    const bool started = game.run_.state() == RunState::Running && game.input_hints_.next == "Cross" &&
                         game.input_hints_.menu == "Options" && game.input_hints_.jump == "Cross";
    sent = tilt({0.0f, 0.0f}, 1) && press(PadButton::North) && sent;
    const bool restarted = game.run_.state() == RunState::Ready;
    c.check(sent && started && restarted, "the stick starts the run, and the top button restarts it");

    sent = press(PadButton::Start);
    const bool opened = game.menu_.open();
    while (game.menu_.selected() != 0) {
        game.menu_.move(-1, kCourses.size());
    }
    sent = tilt({0.0f, -1.0f}, 60) && sent;
    const bool moved_once = game.menu_.selected() == 1;
    sent = tilt({0.0f, 0.0f}, 1) && tilt({0.0f, 1.0f}, 60) && tilt({0.0f, 0.0f}, 1) && sent;
    const bool moved_back = game.menu_.selected() == 0;
    sent = press(PadButton::DpadDown) && sent;
    const bool dpad_down = game.menu_.selected() == 1;
    sent = press(PadButton::DpadUp) && sent;
    const bool dpad = dpad_down && game.menu_.selected() == 0;
    // Into the courses and back a screen at a time; Start closes from anywhere.
    for (int i = 0; i < 2; ++i) {
        sent = press(PadButton::DpadDown) && sent;
    }
    sent = press(PadButton::South) && sent;
    const bool in_courses = game.menu_.open() && game.menu_.screen() == Menu::Screen::Courses && game.menu_.selected() == game.course_index_.value_or(99) + 1;
    sent = press(PadButton::East) && sent;
    const bool in_main = game.menu_.open() && game.menu_.screen() == Menu::Screen::Main;
    sent = press(PadButton::South) && press(PadButton::Start) && sent;
    const bool start_closes = !game.menu_.open();
    // Esc: open, into the courses, back, out.
    const auto escape = [&] {
        keyboard.set_key(static_cast<std::uint16_t>(kiln::Key::Escape), true);
        game.tick(kiln::TickContext{
            .keyboard = keyboard, .dt = 1.0 / 240.0, .tick = now++, .control = control, .gamepad = &pad});
        keyboard.release_all();
        step();
    };
    escape();
    const bool escape_opens = game.menu_.open();
    game.menu_.enter_courses(game.course_index_);
    escape();
    const bool escape_backs = game.menu_.open() && game.menu_.screen() == Menu::Screen::Main;
    escape();
    c.check(sent && in_courses && in_main && start_closes && escape_opens && escape_backs && !game.menu_.open(),
            "the right button and Esc go back one screen, then out of the menu; Start closes it from any screen");
    sent = press(PadButton::Start) && press(PadButton::East) && sent;
    const bool backed = !game.menu_.open();
    sent = press(PadButton::Start) && press(PadButton::South) && sent; // Resume
    c.check(sent && opened && moved_once && moved_back && dpad && backed && !game.menu_.open() &&
                game.run_.state() == RunState::Ready,
            "in the menu a tilt moves one entry; the right button goes back and the bottom one selects");

    // A landing is felt on the controller in use; the menu quiets it, and one lying unused stays quiet.
    const auto drop = [&](float height, int jump_at = -1) {
        game.restart_run();
        game.respawn(game.spawn_position_ + glm::vec3{0.0f, height, 0.0f});
        float strongest = 0.0f;
        for (int i = 0; i < 240 && strongest == 0.0f; ++i) {
            if (i == jump_at) {
                sent = press(PadButton::South) && sent;
            }
            step();
            strongest = std::max(strongest, ps5->rumble_low());
        }
        return strongest;
    };
    const float small = drop(0.12f); // too gentle to be heard
    (void)tilt({0.0f, 0.0f}, 60);
    float rolling = 0.0f; // rolling along the flat start is never felt
    game.restart_run();
    sent = ps5->set_stick({0.0f, 1.0f});
    for (int i = 0; i < 240; ++i) {
        step();
        rolling = std::max({rolling, ps5->rumble_low(), ps5->rumble_high()});
    }
    const float speed = glm::length(game.physics().linear_velocity(game.marble_body_));
    sent = tilt({0.0f, 0.0f}, 1) && sent;
    const float felt = drop(1.5f);
    // Jumping straight off the landing (it falls for 133 ticks) doesn't skip its impact (user playtest: no knock).
    float least_with_jump = 1.0f;
    for (int jump_at = 100; jump_at < 134; ++jump_at) {
        (void)tilt({0.0f, 0.0f}, 60);
        least_with_jump = std::min(least_with_jump, drop(1.5f, jump_at));
    }
    c.check(sent && least_with_jump > 0.95f * felt,
            std::format("a landing is as hard with a jump pressed just before it ({:.2f}, without {:.2f})", least_with_jump, felt));
    sent = press(PadButton::Start) && sent;
    const bool quiet_menu = game.menu_.open() && ps5->rumble_low() == 0.0f && ps5->rumble_high() == 0.0f;
    sent = press(PadButton::East) && sent;
    game.pad_used_last_ = false; // as after a key press
    const float unused = drop(1.5f);
    c.check(sent && small >= 0.9f * kRumbleSoftestHit && small < felt && rolling == 0.0f && speed > 1.0f,
            std::format("a small landing is felt ({:.2f}), a big one more ({:.2f}), and rolling at {:.1f} m/s not at all ({:.2f})",
                        small, felt, speed, rolling));
    c.check(sent && felt >= kRumbleSoftestHit && quiet_menu && unused == 0.0f,
            "a landing rumbles the controller in use; the menu stops it, and playing on the keyboard keeps it still");

    // The menu's Rumble entry: off, a landing isn't felt; on again, a thump shows it at once.
    sent = press(PadButton::Start);
    game.menu_.enter(Menu::Screen::Settings);
    while (game.menu_.activate(kCourses.size(), game.progress_).kind != Menu::Kind::Rumble) {
        game.menu_.move(1, kCourses.size());
    }
    sent = press(PadButton::South) && sent;
    const auto saved_off = load_settings_file(game.settings_path_.value_or(std::filesystem::path{}));
    const bool off = !game.settings_.rumble && saved_off && !saved_off->rumble && ps5->rumble_low() == 0.0f;
    sent = press(PadButton::Start) && sent;
    const float off_felt = drop(1.5f);
    sent = press(PadButton::Start) && sent;
    const bool silent = ps5->rumble_low() == 0.0f;
    game.menu_.enter(Menu::Screen::Settings); // still on Rumble
    sent = press(PadButton::South) && sent;
    const bool sample = game.settings_.rumble && game.menu_.open() && ps5->rumble_low() > 0.5f;
    sent = press(PadButton::Start) && sent;
    c.check(sent && off && off_felt == 0.0f && silent && sample,
            "the menu turns rumble off and on, saved; turning it on gives a thump");
    // The Marbles screen, from Main: it opens on the marble in play, and the bottom button picks the one moved to.
    sent = press(PadButton::Start);
    while (game.menu_.activate(kCourses.size(), game.progress_).kind != Menu::Kind::Marbles) {
        game.menu_.move(1, kCourses.size());
    }
    sent = press(PadButton::South) && sent;
    const bool on_current = game.menu_.screen() == Menu::Screen::Marbles && game.menu_.selected() == game.settings_.marble;
    game.menu_.select(4);
    sent = press(PadButton::South) && sent;
    const bool stays = game.menu_.open() && game.menu_.screen() == Menu::Screen::Marbles;
    sent = press(PadButton::Start) && sent;
    const auto saved_marble = load_settings_file(game.settings_path_.value_or(std::filesystem::path{}));
    c.check(sent && on_current && stays && saved_marble && saved_marble->marble == 4 && game.marble_seed_ == kNamedMarbleFirst + 4U &&
                game.marble_tint_ == kNamedMarbles[4].tint,
            "a marble picked in the menu is in play at once, and saved");

    // Finished: the bottom button goes on to the next course, open once course 1 was finished.
    (void)game.progress_.record_finish(0, 20.0, 0);
    game.restart_run();
    game.run_.pushed();
    (void)game.run_.finish();
    const bool next_open = game.next_course_open();
    sent = press(PadButton::South);
    c.check(sent && next_open && game.course_index_ == std::size_t{1} && game.run_.state() == RunState::Ready,
            "after the finish, the bottom button loads the next course");

    // The tutorial (PLAN 17.4): each control used ticks its line, a restart starts over, nothing is saved, and the bottom
    // button goes on to the first course.
    sent = true;
    const auto directory = levels_directory();
    const bool tutorial = directory && game.load_course_file(*directory / kTutorialFile, control) && game.on_tutorial() &&
                          !game.course_index_;
    steps(60);
    const LessonsDone before = game.lessons_;
    sent = press(PadButton::South) && sent;
    const bool only_jumped = game.lessons_.jumped && !game.lessons_.rolled && !game.lessons_.turned;
    game.restart_run();
    c.check(sent && tutorial && !before.jumped && only_jumped && !game.lessons_.jumped,
            "the tutorial ticks a control off once it is used, and a restart starts over");
    game.run_.pushed();
    (void)game.run_.finish();
    step();
    sent = press(PadButton::South) && sent;
    c.check(sent && game.course_index_ == std::size_t{0} && game.run_.state() == RunState::Ready,
            "after the tutorial, the bottom button loads the first course");

    // Unplugged while the keyboard is in use: play goes on. While it is itself in use: the menu pauses the run.
    sent = tilt({0.0f, 1.0f}, 2) && tilt({0.0f, 0.0f}, 1);
    keyboard.set_key(static_cast<std::uint16_t>(kiln::Key::LeftShift), true); // a key with nothing to do here; begin_tick() clears the press: tick directly
    game.tick(kiln::TickContext{
        .keyboard = keyboard, .dt = 1.0 / 240.0, .tick = now++, .control = control, .gamepad = &pad});
    keyboard.release_all();
    const bool keys_named = game.input_hints_.next == "Enter" && game.run_.state() == RunState::Running;
    ps5.reset();
    step();
    const bool plays_on = !game.menu_.open();
    ps5.emplace(kiln::testing::VirtualGamepad::Kind::PlayStation5);
    step();
    sent = ps5->connected() && tilt({0.0f, 1.0f}, 2) && sent;
    const bool pad_named = game.input_hints_.next == "Cross";
    sent = ps5->set_button(PadButton::Start, true) && sent; // in the same tick: it doesn't undo the pause
    ps5.reset();
    step();
    c.check(sent && keys_named && plays_on && pad_named && game.menu_.open() && game.input_hints_.next == "Enter",
            "unplugging the controller in use pauses the run under the menu; one lying unused doesn't");
    game.menu_.close();
}

void controller_tests(kiln::GpuContext& gpu, kiln::Window& window, Checker& c)
{
    with_game(gpu, window, c, [](GameTests& t) { t.test_controller(); });
}

} // namespace taw::tests
