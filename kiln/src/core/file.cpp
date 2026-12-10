#include "kiln/core/file.hpp"

#include <cstdint>
#include <format>
#include <fstream>
#include <ios>
#include <system_error>

namespace kiln {

std::expected<std::vector<std::byte>, std::string> read_file(const std::filesystem::path& path)
{
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) {
        return std::unexpected(std::format("Reading '{}' failed: {}", path.string(), ec.message()));
    }
    std::ifstream file{path, std::ios::binary};
    std::vector<std::byte> data(static_cast<std::size_t>(size));
    if (!file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) {
        return std::unexpected(std::format("Reading '{}' failed", path.string()));
    }
    return data;
}

std::expected<void, std::string> write_file_atomic(const std::filesystem::path& path, std::span<const std::byte> data)
{
    std::filesystem::path temp = path;
    temp += ".tmp";
    {
        std::ofstream file{temp, std::ios::binary | std::ios::trunc};
        const auto* bytes = reinterpret_cast<const char*>(data.data());
        if (!file || !file.write(bytes, static_cast<std::streamsize>(data.size())) || !file.flush()) {
            return std::unexpected(std::format("Writing '{}' failed", temp.string()));
        }
    }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return std::unexpected(std::format("Replacing '{}' failed: {}", path.string(), ec.message()));
    }
    return {};
}

} // namespace kiln
