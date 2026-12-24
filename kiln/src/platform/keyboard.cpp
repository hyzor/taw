#include "kiln/platform/keyboard.hpp"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>

namespace kiln {

static_assert(Keyboard::kKeyCount == SDL_SCANCODE_COUNT);
static_assert(static_cast<int>(Key::A) == SDL_SCANCODE_A);
static_assert(static_cast<int>(Key::Z) == SDL_SCANCODE_Z);
static_assert(static_cast<int>(Key::Num1) == SDL_SCANCODE_1);
static_assert(static_cast<int>(Key::Num0) == SDL_SCANCODE_0);
static_assert(static_cast<int>(Key::Return) == SDL_SCANCODE_RETURN);
static_assert(static_cast<int>(Key::Escape) == SDL_SCANCODE_ESCAPE);
static_assert(static_cast<int>(Key::Backspace) == SDL_SCANCODE_BACKSPACE);
static_assert(static_cast<int>(Key::Tab) == SDL_SCANCODE_TAB);
static_assert(static_cast<int>(Key::Delete) == SDL_SCANCODE_DELETE);
static_assert(static_cast<int>(Key::Space) == SDL_SCANCODE_SPACE);
static_assert(static_cast<int>(Key::F1) == SDL_SCANCODE_F1);
static_assert(static_cast<int>(Key::F12) == SDL_SCANCODE_F12);
static_assert(static_cast<int>(Key::Right) == SDL_SCANCODE_RIGHT);
static_assert(static_cast<int>(Key::Left) == SDL_SCANCODE_LEFT);
static_assert(static_cast<int>(Key::Down) == SDL_SCANCODE_DOWN);
static_assert(static_cast<int>(Key::Up) == SDL_SCANCODE_UP);
static_assert(static_cast<int>(Key::LeftCtrl) == SDL_SCANCODE_LCTRL);
static_assert(static_cast<int>(Key::LeftShift) == SDL_SCANCODE_LSHIFT);
static_assert(static_cast<int>(Key::LeftAlt) == SDL_SCANCODE_LALT);
static_assert(static_cast<int>(Key::RightCtrl) == SDL_SCANCODE_RCTRL);
static_assert(static_cast<int>(Key::RightShift) == SDL_SCANCODE_RSHIFT);
static_assert(static_cast<int>(Key::RightAlt) == SDL_SCANCODE_RALT);

std::string_view key_name(Key key) noexcept
{
    const char* name = SDL_GetScancodeName(static_cast<SDL_Scancode>(key));
    return (name != nullptr && name[0] != '\0') ? name : "Unknown";
}

void Keyboard::set_key(std::uint16_t scancode, bool down) noexcept
{
    if (scancode >= kKeyCount) {
        return;
    }
    const std::size_t i = scancode;
    if (down && !held_.test(i)) {
        pressed_.set(i);
    } else if (!down && held_.test(i)) {
        released_.set(i);
    }
    held_.set(i, down);
}

void Keyboard::release_all() noexcept
{
    released_ |= held_;
    held_.reset();
}

} // namespace kiln
