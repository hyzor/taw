#include "kiln/platform/window.hpp"

#include "kiln/core/log.hpp"
#include "kiln/core/utf8.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <format>
#include <utility>

namespace kiln {

std::expected<Window, std::string> Window::create(const WindowDesc& desc)
{
    const std::string title{desc.title};
    constexpr SDL_WindowFlags kFlags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;

    SDL_Window* handle =
        SDL_CreateWindow(title.c_str(), static_cast<int>(desc.width), static_cast<int>(desc.height), kFlags);
    if (handle == nullptr) {
        return std::unexpected(std::format("SDL_CreateWindow failed: {}", SDL_GetError()));
    }

    Window window;
    window.window_ = handle;
    window.id_ = SDL_GetWindowID(handle);
    window.refresh_pixel_size();
    window.resized_ = false;

    log::info("Window: created {}x{} (pixels {}x{})", desc.width, desc.height, window.pixel_size_.width,
              window.pixel_size_.height);
    if (desc.fullscreen && !window.set_fullscreen(true)) {
        log::warn("Window: could not start fullscreen ({}); continuing windowed", SDL_GetError());
    }
    return window;
}

Window::Window(Window&& other) noexcept
    : window_{std::exchange(other.window_, nullptr)},
      id_{std::exchange(other.id_, 0)},
      pixel_size_{other.pixel_size_},
      minimized_{other.minimized_},
      occluded_{other.occluded_},
      close_requested_{other.close_requested_},
      resized_{other.resized_},
      hidden_{other.hidden_},
      fullscreen_pending_{other.fullscreen_pending_},
      fullscreen_target_{other.fullscreen_target_},
      pointer_{other.pointer_},
      focused_{other.focused_},
      pointer_captured_{std::exchange(other.pointer_captured_, false)},
      capture_failed_{other.capture_failed_},
      event_listener_{std::exchange(other.event_listener_, EventListener{})}
{
}

Window& Window::operator=(Window&& other) noexcept
{
    if (this != &other) {
        destroy();
        window_ = std::exchange(other.window_, nullptr);
        id_ = std::exchange(other.id_, 0);
        pixel_size_ = other.pixel_size_;
        minimized_ = other.minimized_;
        occluded_ = other.occluded_;
        close_requested_ = other.close_requested_;
        resized_ = other.resized_;
        hidden_ = other.hidden_;
        fullscreen_pending_ = other.fullscreen_pending_;
        fullscreen_target_ = other.fullscreen_target_;
        pointer_ = other.pointer_;
        focused_ = other.focused_;
        pointer_captured_ = std::exchange(other.pointer_captured_, false);
        capture_failed_ = other.capture_failed_;
        event_listener_ = std::exchange(other.event_listener_, EventListener{});
    }
    return *this;
}

Window::~Window()
{
    destroy();
}

void Window::destroy() noexcept
{
    if (window_ != nullptr) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
}

bool Window::consume_resized() noexcept
{
    return std::exchange(resized_, false);
}

bool Window::consume_hidden() noexcept
{
    return std::exchange(hidden_, false);
}

void Window::set_title(std::string_view title) noexcept
{
    // SDL wants a null-terminated string; a stack buffer avoids a std::string allocation.
    std::array<char, kMaxTitleLength + 1> text{};
    std::ranges::copy(utf8::prefix(title, kMaxTitleLength), text.begin());
    SDL_SetWindowTitle(window_, text.data());
}

void Window::capture_pointer(bool captured) noexcept
{
    if (captured == pointer_captured_ || (captured && capture_failed_)) {
        return;
    }
    if (!SDL_SetWindowRelativeMouseMode(window_, captured)) {
        log::warn("Window: could not {} the pointer ({})", captured ? "capture" : "release", SDL_GetError());
        capture_failed_ = true;
        return;
    }
    pointer_captured_ = captured;
}

float Window::display_refresh_rate() const noexcept
{
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
    return mode != nullptr ? mode->refresh_rate : 0.0f;
}

bool Window::fullscreen() const noexcept
{
    return window_ != nullptr && (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
}

void Window::note_fullscreen_event(bool entered) noexcept
{
    if (!fullscreen_pending_ || fullscreen_target_ == entered) {
        fullscreen_pending_ = false;
        fullscreen_target_ = entered;
    }
}

bool Window::set_fullscreen(bool fullscreen) noexcept
{
    if (window_ == nullptr || !SDL_SetWindowFullscreen(window_, fullscreen)) {
        fullscreen_pending_ = false; // nothing in flight: the reported state stands
        return false;
    }
    fullscreen_pending_ = true;
    fullscreen_target_ = fullscreen;
    refresh_pixel_size(); // the size event follows too; take what is already true now
    log::info("Window: fullscreen {}", fullscreen ? "on" : "off");
    return true;
}

void Window::refresh_pixel_size() noexcept
{
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    const Extent2D size{.width = static_cast<std::uint32_t>(width), .height = static_cast<std::uint32_t>(height)};
    if (size != pixel_size_) {
        pixel_size_ = size;
        resized_ = true;
    }
}

} // namespace kiln
