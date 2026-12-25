// Platform self test (PLAN 14.1): the controller's state per tick, from SDL's virtual controllers.

#include "kiln/platform/self_test.hpp"

#include "kiln/core/action_map.hpp"
#include "kiln/core/log.hpp"
#include "kiln/platform/events.hpp"
#include "kiln/platform/gamepad.hpp"
#include "kiln/platform/keyboard.hpp"
#include "kiln/platform/virtual_gamepad.hpp"
#include "kiln/platform/window.hpp"
#include "kiln/render/test_support.hpp"

#include <glm/geometric.hpp>

#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <string_view>

namespace kiln {
namespace {

using testing::Checker;
using testing::push_focus;
using testing::push_mouse_motion;
using testing::VirtualGamepad;

void check_dead_zone(Checker& c)
{
    const auto near = [](float a, float b) { return std::abs(a - b) < 1e-4f; };
    const glm::vec2 none{0.0f};
    const float middle = (kStickDeadZone + kStickFull) * 0.5f;
    const glm::vec2 diagonal = apply_dead_zone({0.71f, 0.71f});
    const glm::vec2 corner = apply_dead_zone({1.0f, -1.0f});
    c.check(apply_dead_zone(none) == none && apply_dead_zone({kStickDeadZone, 0.0f}) == none &&
                apply_dead_zone({0.1f, 0.1f}) == none && apply_dead_zone({0.12f, 0.12f}) != none,
            "the stick's dead zone is round: nothing inside it, on an axis or between two");
    c.check(glm::length(apply_dead_zone({0.0f, kStickDeadZone + 0.001f})) < 0.01f &&
                near(apply_dead_zone({middle, 0.0f}).x, 0.5f) && near(apply_dead_zone({0.0f, -kStickFull}).y, -1.0f) &&
                near(apply_dead_zone({-1.0f, 0.0f}).x, -1.0f),
            "the push rises from 0 at the dead zone's edge to 1 just before the stick's end");
    c.check(near(glm::length(diagonal), 1.0f) && near(diagonal.x, diagonal.y) && near(glm::length(corner), 1.0f) &&
                corner.x > 0.0f && corner.y < 0.0f,
            "a full diagonal tilt pushes as hard as a straight one, and keeps its direction");
}

} // namespace

bool run_platform_self_test(Window& window)
{
    Checker c;
    log::info("Self test: platform (controllers)");
    check_dead_zone(c);

    auto created = Gamepad::create();
    std::unique_ptr<Gamepad>* created_ptr = c.expect(created, "controller support starts");
    if (created_ptr == nullptr) {
        return false;
    }
    Gamepad& pad = **created_ptr;
    Keyboard keyboard;
    const auto pump = [&] { pump_events(window, keyboard, &pad); };
    const glm::vec2 centred{0.0f};
    pump();
    // A test started from a terminal may leave the window without the focus: begin with it.
    bool sent = push_focus(window, true);

    // The mouse's motion adds up over a pump, is gone after it, and doesn't count without the focus. By thousands: in a
    // real window the user's own mouse may move a little meanwhile.
    constexpr float kOwnMotion = 500.0f;
    sent = push_mouse_motion(window, 3000.0f, -9000.0f) && push_mouse_motion(window, 4000.0f, 1000.0f) && sent;
    pump();
    const glm::vec2 motion{window.pointer().dx, window.pointer().dy};
    pump();
    const glm::vec2 after{window.pointer().dx, window.pointer().dy};
    sent = push_focus(window, false) && push_mouse_motion(window, 5.0f, 5.0f) && sent;
    pump();
    const glm::vec2 motion_unfocused{window.pointer().dx, window.pointer().dy};
    sent = push_focus(window, true) && sent;
    pump();
    c.check(sent && glm::distance(motion, glm::vec2{7000.0f, -8000.0f}) < kOwnMotion &&
                glm::length(after) < kOwnMotion && motion_unfocused == centred,
            "the mouse's motion adds up between two ticks, and only counts with the focus");

    std::optional<VirtualGamepad> ps5{std::in_place, VirtualGamepad::Kind::PlayStation5};
    if (!ps5->connected()) {
        c.check(false, "a virtual controller connects");
        return false;
    }
    pump();
    c.check(!pad.used() && pad.stick() == centred, "a controller plugged in and left alone does nothing");

    sent = ps5->set_button(PadButton::South, true) && ps5->set_button(PadButton::South, false) && sent;
    pump();
    const bool tapped = pad.pressed(PadButton::South) && pad.released(PadButton::South) && !pad.held(PadButton::South);
    pump();
    c.check(sent && tapped && !pad.pressed(PadButton::South) && !pad.released(PadButton::South),
            "a tap between two ticks counts, for one tick");

    sent = ps5->set_button(PadButton::DpadLeft, true);
    pump();
    const bool down = pad.pressed(PadButton::DpadLeft) && pad.held(PadButton::DpadLeft);
    pump();
    const bool still_down = !pad.pressed(PadButton::DpadLeft) && pad.held(PadButton::DpadLeft);
    sent = ps5->set_button(PadButton::DpadLeft, false) && sent;
    pump();
    c.check(sent && down && still_down && pad.released(PadButton::DpadLeft) && !pad.held(PadButton::DpadLeft),
            "a button is pressed once, held until let go, then released");

    c.check(pad.button_name(PadButton::South) == "Cross" && pad.button_name(PadButton::North) == "Triangle" &&
                pad.button_name(PadButton::Start) == "Options",
            "a PS5 controller's buttons have their own names");

    // One tilt is one press, a wobble round the threshold and a longer hold included; sideways doesn't press up or down.
    int presses = 0;
    const auto tilt = [&](const glm::vec2& stick) {
        sent = ps5->set_stick(stick) && sent;
        pump();
        presses += pad.pressed(PadButton::StickUp) ? 1 : 0;
    };
    sent = true;
    for (const float y : {0.3f, 0.7f, 1.0f, 1.0f, 0.55f, 0.6f, 0.5f, 1.0f}) {
        tilt({0.0f, y});
    }
    const bool one = presses == 1 && pad.stick().y == 1.0f;
    tilt(centred);
    tilt({0.0f, 1.0f});
    const bool two = presses == 2;
    tilt(centred);
    tilt({0.9f, 0.4f});
    const bool sideways = presses == 2 && pad.stick().x > 0.8f;
    tilt({0.0f, -1.0f});
    c.check(sent && one && two && sideways && pad.pressed(PadButton::StickDown),
            "the stick as a button: one press for each tilt up or down, none for one sideways");
    tilt(centred);

    tilt({-1.0f, 0.0f});
    const bool left = pad.pressed(PadButton::StickLeft) && !pad.pressed(PadButton::StickRight);
    tilt({-1.0f, 0.0f});
    const bool left_once = pad.held(PadButton::StickLeft) && !pad.pressed(PadButton::StickLeft);
    tilt(centred);
    const bool left_let_go = !pad.held(PadButton::StickLeft);
    tilt({0.9f, 0.4f});
    const bool right = pad.pressed(PadButton::StickRight) && !pad.pressed(PadButton::StickLeft);
    tilt(centred);
    tilt({0.4f, 0.9f});
    c.check(sent && left && left_once && left_let_go && right && !pad.pressed(PadButton::StickRight),
            "the stick as a button sideways: one press for each tilt left or right, none for one mostly up");
    tilt(centred);

    sent = ps5->set_stick({0.0f, 1.0f}) && ps5->set_stick(centred) && sent;
    pump();
    const bool flick = pad.pressed(PadButton::StickUp) && !pad.held(PadButton::StickUp) && pad.stick() == centred;
    tilt({0.8f, 0.6f});
    sent = ps5->set_stick(centred) && sent;
    pump();
    c.check(sent && flick && !pad.pressed(PadButton::StickUp),
            "a flick of the stick between two ticks counts; a sideways one springing back doesn't");

    tilt({0.0f, 1.0f});
    sent = push_focus(window, false) && push_focus(window, true) && sent;
    pump();
    c.check(sent && pad.held(PadButton::StickUp) && !pad.pressed(PadButton::StickUp),
            "a stick held through a focus loss is held again, not pressed anew");
    tilt(centred);

    // The right stick: its own place, no buttons; let go with the focus, and it alone counts as use.
    sent = ps5->set_right_stick({1.0f, 0.0f}) && sent;
    pump();
    const bool right_only = pad.right_stick().x == 1.0f && pad.stick() == centred && pad.used() &&
                            !pad.held(PadButton::StickRight);
    sent = push_focus(window, false) && sent;
    pump();
    const bool right_let_go = pad.right_stick() == centred;
    sent = push_focus(window, true) && sent;
    pump();
    const bool right_again = pad.right_stick().x == 1.0f;
    sent = ps5->set_right_stick(centred) && sent;
    pump();
    c.check(sent && right_only && right_let_go && right_again && !pad.used(),
            "the right stick is read apart from the left one, and let go without the focus");

    // Actions take either device; the stick and the keys never mix up which was let go.
    enum class Action { Go, Count };
    ActionMap<Action> actions;
    actions.bind(Action::Go, Key::Return);
    actions.bind(Action::Go, PadButton::South);
    const Input input{.keyboard = keyboard, .gamepad = &pad};
    keyboard.set_key(static_cast<std::uint16_t>(Key::Return), true);
    const bool by_key = actions.pressed(input, Action::Go) && actions.held(input, Action::Go);
    sent = ps5->set_button(PadButton::South, true) && sent;
    pump();
    const bool by_pad = actions.pressed(input, Action::Go);
    const bool ignored = !actions.pressed(Input{.keyboard = keyboard}, Action::Go);
    keyboard.set_key(static_cast<std::uint16_t>(Key::Return), false);
    const bool still_held = actions.held(input, Action::Go) && !actions.released(input, Action::Go);
    sent = ps5->set_button(PadButton::South, false) && sent;
    pump();
    c.check(sent && by_key && by_pad && ignored && still_held && actions.released(input, Action::Go) &&
                !actions.held(input, Action::Go),
            "an action bound to a key and a button takes either, and ends when both are let go");

    sent = ps5->set_button(PadButton::East, true) && ps5->set_stick({1.0f, 0.0f});
    pump();
    const bool before = pad.held(PadButton::East) && pad.stick().x == 1.0f;
    sent = push_focus(window, false) && sent;
    pump();
    const bool let_go = pad.released(PadButton::East) && !pad.held(PadButton::East) && pad.stick() == centred;
    sent = ps5->set_button(PadButton::North, true) && ps5->set_button(PadButton::North, false) && sent;
    pump();
    const bool deaf = !pad.used();
    sent = push_focus(window, true) && sent;
    pump();
    c.check(sent && before && let_go && deaf && pad.stick().x == 1.0f && !pad.held(PadButton::East),
            "losing the focus releases everything; a stick still tilted counts again when it is back");
    sent = ps5->set_button(PadButton::East, false) && ps5->set_stick(centred);
    pump();

    sent = ps5->set_button(PadButton::South, true) && ps5->set_button(PadButton::South, false) && sent; // in use
    pump();
    pad.set_rumble(0.0f, 0.0f);
    const bool quiet = ps5->rumble_low() == 0.0f && ps5->rumble_high() == 0.0f;
    pad.set_rumble(1.0f, 0.5f);
    const bool shaking = ps5->rumble_low() > 0.95f && std::abs(ps5->rumble_high() - 0.5f) < 0.05f;
    pad.set_rumble(0.0f, 0.0f);
    const bool stopped = ps5->rumble_low() == 0.0f && ps5->rumble_high() == 0.0f;
    pad.set_rumble(1.0f, 1.0f);
    sent = push_focus(window, false) && sent;
    pump();
    pad.set_rumble(1.0f, 1.0f);
    const bool unfocused = ps5->rumble_low() == 0.0f && ps5->rumble_high() == 0.0f;
    sent = push_focus(window, true) && sent;
    pump();
    c.check(sent && quiet && shaking && stopped && unfocused,
            "rumble reaches the controller in use, stops when told, and at once when the focus is lost");

    // Two controllers: the one used last counts, and the other's release doesn't touch it.
    {
        VirtualGamepad xbox{VirtualGamepad::Kind::XboxOne};
        pump();
        sent = ps5->set_button(PadButton::East, true) && sent;
        pump();
        sent = xbox.set_button(PadButton::South, true) && sent;
        pump();
        const bool taken = pad.held(PadButton::South) && !pad.held(PadButton::East) &&
                           pad.button_name(PadButton::South) == "A" && pad.button_name(PadButton::Start) == "Menu";
        sent = ps5->set_button(PadButton::East, false) && ps5->set_stick({0.0f, 1.0f}) && sent;
        pump();
        const bool kept = pad.held(PadButton::South) && pad.stick() == centred;
        sent = xbox.set_button(PadButton::South, false) && ps5->set_stick(centred) && sent;
        pump();
        sent = ps5->set_stick({0.0f, 1.0f}) && sent;
        pump();
        c.check(sent && taken && kept && pad.stick().y == 1.0f && pad.button_name(PadButton::South) == "Cross",
                "the controller used last is the one that counts");

        // All within one tick: the first lets go as the other takes over.
        sent = ps5->set_stick(centred) && xbox.set_stick({1.0f, 0.0f});
        pump();
        const bool stick_over = pad.stick().x == 1.0f && pad.button_name(PadButton::South) == "A";
        sent = xbox.set_stick(centred) && xbox.set_button(PadButton::East, true) &&
               ps5->set_button(PadButton::South, true) && sent;
        pump();
        const bool button_over = pad.pressed(PadButton::South) && !pad.pressed(PadButton::East);
        sent = ps5->set_button(PadButton::South, false) && sent;
        pump();
        sent = xbox.set_right_stick({-1.0f, 0.0f}) && sent;
        pump();
        const bool right_over = pad.right_stick().x == -1.0f && pad.button_name(PadButton::South) == "A";
        sent = xbox.set_right_stick(centred) && sent;
        pump();
        sent = xbox.set_button(PadButton::East, false) &&
               ps5->set_stick({0.0f, 1.0f}) && sent;
        pump();
        c.check(sent && stick_over && button_over && right_over && pad.stick().y == 1.0f,
                "another controller takes over within a tick, without the first one's presses");
    }
    pump();
    const bool other_gone = !pad.disconnected() && pad.stick().y == 1.0f;
    sent = ps5->set_button(PadButton::South, true) && sent;
    pump();
    ps5.reset();
    pump();
    const bool gone = pad.disconnected() && !pad.held(PadButton::South) && pad.stick() == centred;
    pump();
    c.check(sent && other_gone && gone && !pad.disconnected() && !pad.used(),
            "unplugging the controller in use releases everything and is told once; another's isn't told");

    ps5.emplace(VirtualGamepad::Kind::PlayStation5);
    sent = ps5->connected() && ps5->set_button(PadButton::South, true);
    pump();
    // Its press may come before it is open: SDL tells of the controller first, so the next one counts at the latest.
    sent = ps5->set_button(PadButton::South, false) && ps5->set_button(PadButton::South, true) && sent;
    pump();
    c.check(sent && pad.held(PadButton::South), "plugged in again, it works again");

    ps5.reset();
    pump();

    // The major models: each one's buttons, stick, motors and names, through the same code.
    struct Expected {
        VirtualGamepad::Kind kind;
        std::string_view model;
        std::string_view south;
        std::string_view north;
        std::string_view start;
    };
    constexpr std::array kModels{
        Expected{.kind = VirtualGamepad::Kind::PlayStation4, .model = "PS4", .south = "Cross", .north = "Triangle",
                 .start = "Options"},
        Expected{.kind = VirtualGamepad::Kind::PlayStation5, .model = "PS5", .south = "Cross", .north = "Triangle",
                 .start = "Options"},
        Expected{.kind = VirtualGamepad::Kind::Xbox360, .model = "Xbox 360", .south = "A", .north = "Y",
                 .start = "Start"},
        Expected{.kind = VirtualGamepad::Kind::XboxOne, .model = "Xbox One", .south = "A", .north = "Y",
                 .start = "Menu"},
        Expected{.kind = VirtualGamepad::Kind::XboxSeries, .model = "Xbox Series X", .south = "A", .north = "Y",
                 .start = "Menu"},
    };
    for (const Expected& expected : kModels) {
        VirtualGamepad device{expected.kind};
        pump();
        sent = device.connected() && device.set_button(PadButton::South, true) && device.set_stick({0.0f, 1.0f});
        pump();
        pad.set_rumble(1.0f, 1.0f);
        c.check(sent && pad.held(PadButton::South) && pad.stick().y == 1.0f && device.rumble_low() > 0.95f &&
                    pad.button_name(PadButton::South) == expected.south &&
                    pad.button_name(PadButton::North) == expected.north &&
                    pad.button_name(PadButton::Start) == expected.start,
                std::format("{} controller: works, its buttons named as on it ({}, {}, {})", expected.model,
                            pad.button_name(PadButton::South), pad.button_name(PadButton::North),
                            pad.button_name(PadButton::Start)));
    }

    if (c.failures() == 0) {
        log::info("Self test: platform passed");
    } else {
        log::error("Self test: platform: {} check(s) failed", c.failures());
    }
    return c.failures() == 0;
}

} // namespace kiln
