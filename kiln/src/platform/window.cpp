#include "kiln/platform/window.hpp"

#include "kiln/core/log.hpp"

#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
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
    return window;
}

Window::Window(Window&& other) noexcept
    : window_{std::exchange(other.window_, nullptr)},
      id_{std::exchange(other.id_, 0)},
      pixel_size_{other.pixel_size_},
      minimized_{other.minimized_},
      close_requested_{other.close_requested_},
      resized_{other.resized_}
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
        close_requested_ = other.close_requested_;
        resized_ = other.resized_;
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

void Window::set_title(std::string_view title)
{
    const std::string text{title};
    SDL_SetWindowTitle(window_, text.c_str());
}

float Window::display_refresh_rate() const noexcept
{
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
    return mode != nullptr ? mode->refresh_rate : 0.0f;
}

void Window::present_placeholder(float r, float g, float b) noexcept
{
    SDL_Surface* surface = SDL_GetWindowSurface(window_);
    if (surface == nullptr) {
        return;
    }
    const auto to_byte = [](float v) { return static_cast<Uint8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    const Uint32 color = SDL_MapSurfaceRGB(surface, to_byte(r), to_byte(g), to_byte(b));
    SDL_FillSurfaceRect(surface, nullptr, color);
    SDL_UpdateWindowSurface(window_);
}

void Window::refresh_pixel_size() noexcept
{
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    const Extent2D size{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
    if (size != pixel_size_) {
        pixel_size_ = size;
        resized_ = true;
    }
}

} // namespace kiln
