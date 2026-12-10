#include "kiln/platform/events.hpp"

#include "kiln/core/log.hpp"
#include "kiln/platform/keyboard.hpp"
#include "kiln/platform/window.hpp"

#include <SDL3/SDL_events.h>

namespace kiln {

void pump_events(Window& window, Keyboard& keyboard) noexcept
{
    keyboard.begin_tick();

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
        case SDL_EVENT_QUIT:
            window.close_requested_ = true;
            break;

        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            if (!event.key.repeat) {
                keyboard.set_key(static_cast<std::uint16_t>(event.key.scancode), event.key.down);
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

        case SDL_EVENT_WINDOW_MINIMIZED:
            window.minimized_ = true;
            log::debug("Window: minimized");
            break;

        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_MAXIMIZED:
            if (window.minimized_) {
                window.minimized_ = false;
                log::debug("Window: restored");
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
}

} // namespace kiln
