#include "kiln/core/file.hpp"

#include <cstdint>
#include <format>
#include <fstream>
#include <ios>
#include <random>
#include <system_error>
#include <utility>

namespace kiln {
namespace {

// A temporary name next to `path` that no other writer uses: "<path>.<random>.tmp".
std::filesystem::path unique_temp_path(const std::filesystem::path& path)
{
    std::random_device random;
    const std::uint64_t suffix = (std::uint64_t{random()} << 32) | random();
    std::filesystem::path temp = path;
    temp += std::format(".{:016x}.tmp", suffix);
    return temp;
}

} // namespace

std::expected<std::vector<std::byte>, std::string> read_file(const std::filesystem::path& path, std::size_t max_size)
{
    // Size from the open stream, so it belongs to the file actually being read.
    std::ifstream file{path, std::ios::binary | std::ios::ate};
    if (!file) {
        return std::unexpected(std::format("Opening '{}' failed", path.string()));
    }
    const std::streamoff size = file.tellg();
    if (size < 0 || !file.seekg(0)) {
        return std::unexpected(std::format("Reading the size of '{}' failed", path.string()));
    }
    if (std::cmp_greater(size, max_size)) { // checked before allocating
        return std::unexpected(std::format("'{}' is too large ({} bytes, limit {})", path.string(), size, max_size));
    }
    std::vector<std::byte> data(static_cast<std::size_t>(size));
    if (!file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) {
        return std::unexpected(std::format("Reading '{}' failed", path.string()));
    }
    return data;
}

std::expected<void, std::string> write_file_atomic(const std::filesystem::path& path, std::span<const std::byte> data)
{
    // Each write gets its own exclusively created temp file (noreplace fails rather than reuse or follow an existing
    // file), so concurrent writers never touch each other's data, and a rename publishes only a complete file.
    const std::filesystem::path temp = unique_temp_path(path);
    {
        std::ofstream file{temp, std::ios::binary | std::ios::noreplace};
        if (!file) { // not ours to remove: it may be another writer's file
            return std::unexpected(std::format("Creating '{}' failed", temp.string()));
        }
        const auto* bytes = reinterpret_cast<const char*>(data.data());
        // close() flushes; only a successfully closed file may be published.
        bool written = static_cast<bool>(file.write(bytes, static_cast<std::streamsize>(data.size())));
        file.close();
        written = written && !file.fail();
        if (!written) {
            std::error_code ignored;
            std::filesystem::remove(temp, ignored);
            return std::unexpected(std::format("Writing '{}' failed", temp.string()));
        }
    }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::error_code ignored; // keep the rename error for the message
        std::filesystem::remove(temp, ignored);
        return std::unexpected(std::format("Replacing '{}' failed: {}", path.string(), ec.message()));
    }
    return {};
}

} // namespace kiln
