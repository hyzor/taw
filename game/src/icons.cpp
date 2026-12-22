#include "icons.hpp"

#include <utility>

namespace taw {

std::optional<std::uint32_t> medal_icon(Medal medal) noexcept
{
    switch (medal) {
    case Medal::Bronze: return 0;
    case Medal::Silver: return 1;
    case Medal::Gold: return 2;
    case Medal::Creator: return 3;
    case Medal::None: break;
    }
    return std::nullopt;
}

std::optional<std::uint32_t> medal_disc_icon(Medal medal) noexcept
{
    const std::optional<std::uint32_t> whole = medal_icon(medal);
    return whole ? std::optional{*whole + 4} : std::nullopt;
}

std::expected<std::vector<kiln::LoadedImage>, std::string> load_icons(const std::filesystem::path& directory)
{
    std::vector<kiln::LoadedImage> icons;
    icons.reserve(kIconFiles.size());
    for (const std::string_view file : kIconFiles) {
        auto icon = kiln::load_png(directory / file);
        if (!icon) {
            return std::unexpected("UI icon: " + icon.error());
        }
        icons.push_back(std::move(*icon));
    }
    return icons;
}

} // namespace taw
