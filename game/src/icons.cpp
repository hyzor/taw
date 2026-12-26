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

std::expected<std::vector<kiln::LoadedImage>, std::string> load_course_pictures(const std::filesystem::path& directory)
{
    std::vector<kiln::LoadedImage> pictures;
    pictures.reserve(kCourses.size() + 1);
    const auto load = [&](std::string_view level_file) -> std::expected<void, std::string> {
        auto picture = kiln::load_png(directory / std::filesystem::path{level_file}.replace_extension(".png"));
        if (!picture) {
            return std::unexpected("course picture: " + picture.error());
        }
        pictures.push_back(std::move(*picture));
        return {};
    };
    for (const Course& course : kCourses) {
        if (auto loaded = load(course.file); !loaded) {
            return std::unexpected(std::move(loaded.error()));
        }
    }
    if (auto loaded = load(kTutorialFile); !loaded) {
        return std::unexpected(std::move(loaded.error()));
    }
    return pictures;
}

} // namespace taw
