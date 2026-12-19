#include "kiln/platform/events.hpp"

#include "kiln/core/log.hpp"
#include "kiln/platform/keyboard.hpp"
#include "kiln/platform/window.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_scancode.h>

namespace kiln {

void pump_events(Window& window, Keyboard& keyboard) noexcept
{
    keyboard.begin_tick();

    const EventListener listener = window.event_listener_;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        const bool taken = listener.on_event != nullptr && listener.on_event(listener.user, event);
        switch (event.type) {
        case SDL_EVENT_QUIT:
            window.close_requested_ = true;
            break;

        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            if (!event.key.repeat && !(taken && event.key.down)) {
                keyboard.set_key(static_cast<std::uint16_t>(event.key.scancode), event.key.down);
                // Capture the chord now, at event time: Alt may be released before tick() reads held().
                if (event.key.down && event.key.scancode == SDL_SCANCODE_RETURN &&
                    (event.key.mod & SDL_KMOD_ALT) != 0) {
                    keyboard.latch_alt_enter();
                }
            }
            break;

        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (event.window.windowID == window.id_) {
                window.close_requested_ = true;
            }
            break;

        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            if (event.window.windowID == window.id_) {
                window.refresh_pixel_size();
            }
            break;

        case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
        case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
            if (event.window.windowID == window.id_) {
                window.note_fullscreen_event(event.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN);
            }
            break;

        case SDL_EVENT_WINDOW_MINIMIZED:
            window.minimized_ = true;
            window.hidden_ = true;
            log::debug("Window: minimized");
            break;

        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_MAXIMIZED:
            if (window.minimized_) {
                window.minimized_ = false;
                log::debug("Window: restored");
            }
            break;

        // Wayland has no minimized state: a minimized window arrives as occluded (the compositor suspends it).
        case SDL_EVENT_WINDOW_OCCLUDED:
        case SDL_EVENT_WINDOW_EXPOSED:
            if (event.window.windowID == window.id_) {
                const bool occluded = event.type == SDL_EVENT_WINDOW_OCCLUDED;
                window.hidden_ = window.hidden_ || occluded;
                if (window.occluded_ != occluded) {
                    window.occluded_ = occluded;
                    log::debug("Window: {}", occluded ? "occluded" : "exposed");
                }
            }
            break;

        case SDL_EVENT_WINDOW_FOCUS_LOST:
            // Key-up events for held keys may never arrive while unfocused.
            keyboard.release_all();
            break;

        default:
            break;
        }
    }

    // A platform that settles a request without the enter/leave event: flags matching the target clears it.
    if (window.fullscreen_pending_ && window.fullscreen() == window.fullscreen_target_) {
        window.fullscreen_pending_ = false;
    }
}

} // namespace kiln
