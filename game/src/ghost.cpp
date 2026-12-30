#include "ghost.hpp"

#include <kiln/core/file.hpp>
#include <kiln/platform/platform.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <system_error>

namespace taw {
namespace {

constexpr std::array<std::byte, 4> kMagic{std::byte{'T'}, std::byte{'A'}, std::byte{'W'}, std::byte{'G'}};
constexpr std::uint32_t kFormatVersion = 1;
constexpr std::size_t kMaxCourseIdBytes = 256;
constexpr std::uint32_t kCutFlag = 1;
// Header and checkpoints well within this; samples 32 bytes each.
constexpr std::size_t kMaxGhostBytes = 4096 + (kGhostMaxSamples * 32);
// Sample times within a tick of the clock: rounding of the summed tick durations never skips or doubles a sample.
constexpr double kSampleSlack = 1e-6;

class ByteWriter {
public:
    explicit ByteWriter(std::vector<std::byte>& out) : out_{out} {}
    void bytes(std::span<const std::byte> data) { out_.insert(out_.end(), data.begin(), data.end()); }
    void u32(std::uint32_t value)
    {
        for (int shift = 0; shift < 32; shift += 8) {
            out_.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
        }
    }
    void u64(std::uint64_t value)
    {
        for (int shift = 0; shift < 64; shift += 8) {
            out_.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
        }
    }
    void f32(float value) { u32(std::bit_cast<std::uint32_t>(value)); }
    void f64(double value) { u64(std::bit_cast<std::uint64_t>(value)); }

private:
    std::vector<std::byte>& out_;
};

class ByteReader {
public:
    explicit ByteReader(std::span<const std::byte> data) : data_{data} {}
    [[nodiscard]] std::size_t remaining() const noexcept { return data_.size() - offset_; }
    [[nodiscard]] std::optional<std::span<const std::byte>> bytes(std::size_t count) noexcept
    {
        if (remaining() < count) {
            return std::nullopt;
        }
        const auto out = data_.subspan(offset_, count);
        offset_ += count;
        return out;
    }
    [[nodiscard]] std::optional<std::uint32_t> u32() noexcept
    {
        const auto raw = bytes(4);
        if (!raw) {
            return std::nullopt;
        }
        std::uint32_t value = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            value |= std::to_integer<std::uint32_t>((*raw)[i]) << (8 * i);
        }
        return value;
    }
    [[nodiscard]] std::optional<std::uint64_t> u64() noexcept
    {
        const auto raw = bytes(8);
        if (!raw) {
            return std::nullopt;
        }
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < 8; ++i) {
            value |= std::to_integer<std::uint64_t>((*raw)[i]) << (8 * i);
        }
        return value;
    }
    [[nodiscard]] std::optional<float> f32() noexcept
    {
        const auto value = u32();
        return value ? std::optional{std::bit_cast<float>(*value)} : std::nullopt;
    }
    [[nodiscard]] std::optional<double> f64() noexcept
    {
        const auto value = u64();
        return value ? std::optional{std::bit_cast<double>(*value)} : std::nullopt;
    }

private:
    std::span<const std::byte> data_;
    std::size_t offset_ = 0;
};

std::unexpected<std::string> truncated()
{
    return std::unexpected(std::string{"truncated"});
}

// The course revision in a ghost file's header, if it is a ghost of `course_id` in this format.
std::optional<std::uint32_t> header_revision(std::span<const std::byte> bytes, std::string_view course_id) noexcept
{
    ByteReader r{bytes};
    const auto magic = r.bytes(kMagic.size());
    if (!magic || !std::ranges::equal(*magic, kMagic) || r.u32() != std::optional{kFormatVersion}) {
        return std::nullopt;
    }
    const auto id_length = r.u32();
    if (!id_length || *id_length > kMaxCourseIdBytes) {
        return std::nullopt;
    }
    const auto id = r.bytes(*id_length);
    if (!id || std::string_view{reinterpret_cast<const char*>(id->data()), id->size()} != course_id) {
        return std::nullopt;
    }
    return r.u32();
}

} // namespace

std::optional<GhostPose> ghost_pose(std::span<const GhostSample> samples, double seconds) noexcept
{
    if (samples.empty()) {
        return std::nullopt;
    }
    const double position = std::max(seconds, 0.0) / kGhostSampleSeconds;
    const double whole = std::floor(position);
    if (whole >= static_cast<double>(samples.size() - 1)) {
        return GhostPose{.position = samples.back().position, .rotation = samples.back().rotation};
    }
    const auto index = static_cast<std::size_t>(whole);
    const GhostSample& from = samples[index];
    const GhostSample& to = samples[index + 1];
    if (to.cut) {
        return GhostPose{.position = from.position, .rotation = from.rotation}; // held until the respawn's jump
    }
    const auto t = static_cast<float>(position - whole);
    return GhostPose{.position = glm::mix(from.position, to.position, t),
                     .rotation = glm::slerp(from.rotation, to.rotation, t)};
}

void GhostRecorder::reserve(std::size_t checkpoints)
{
    run_.samples.reserve(kGhostMaxSamples);
    checkpoint_capacity_ = std::min(checkpoints, kGhostMaxCheckpoints);
    run_.checkpoint_seconds.reserve(checkpoint_capacity_);
    restart(checkpoints);
}

// Never allocates, so never throws: within the capacity reserve() took (clang-tidy sees MSVC's library throw there).
// NOLINTNEXTLINE(bugprone-exception-escape)
void GhostRecorder::restart(std::size_t checkpoints) noexcept
{
    run_.seconds = 0.0;
    run_.falls = 0;
    run_.samples.clear();
    // Within the reserved capacity: no allocation.
    run_.checkpoint_seconds.assign(std::min(checkpoints, checkpoint_capacity_), -1.0);
    cut_pending_ = false;
    overflowed_ = false;
}

// Never allocates, so never throws: within the capacity reserve() took (clang-tidy sees MSVC's library throw there).
// NOLINTNEXTLINE(bugprone-exception-escape)
void GhostRecorder::record(double seconds, glm::vec3 position, glm::quat rotation) noexcept
{
    if (seconds > kGhostMaxSeconds + kSampleSlack) {
        overflowed_ = true; // past the cap, whether or not a sample is due: parse_ghost() would reject its time
        return;
    }
    while (static_cast<double>(run_.samples.size()) * kGhostSampleSeconds <= seconds + kSampleSlack) {
        if (run_.samples.size() >= kGhostMaxSamples) {
            overflowed_ = true;
            return;
        }
        run_.samples.push_back({.position = position, .rotation = rotation, .cut = cut_pending_});
        cut_pending_ = false;
    }
}

void GhostRecorder::reach_checkpoint(std::uint32_t index, double seconds) noexcept
{
    if (index < run_.checkpoint_seconds.size() && run_.checkpoint_seconds[index] < 0.0) {
        run_.checkpoint_seconds[index] = seconds;
    }
}

void GhostRecorder::finish(double seconds, std::uint32_t falls) noexcept
{
    run_.seconds = seconds;
    run_.falls = falls;
}

std::vector<std::byte> serialize_ghost(const GhostRun& run, std::string_view course_id, std::uint32_t revision)
{
    std::vector<std::byte> out;
    out.reserve(64 + course_id.size() + (run.checkpoint_seconds.size() * 8) + (run.samples.size() * 32));
    ByteWriter w{out};
    w.bytes(kMagic);
    w.u32(kFormatVersion);
    w.u32(static_cast<std::uint32_t>(course_id.size()));
    w.bytes(std::as_bytes(std::span{course_id}));
    w.u32(revision);
    w.f64(run.seconds);
    w.u32(run.falls);
    w.f64(kGhostSampleSeconds);
    w.u32(static_cast<std::uint32_t>(run.checkpoint_seconds.size()));
    for (const double seconds : run.checkpoint_seconds) {
        w.f64(seconds);
    }
    w.u32(static_cast<std::uint32_t>(run.samples.size()));
    for (const GhostSample& s : run.samples) {
        w.f32(s.position.x);
        w.f32(s.position.y);
        w.f32(s.position.z);
        w.f32(s.rotation.w);
        w.f32(s.rotation.x);
        w.f32(s.rotation.y);
        w.f32(s.rotation.z);
        w.u32(s.cut ? kCutFlag : 0U);
    }
    return out;
}

std::expected<GhostRun, std::string> parse_ghost(std::span<const std::byte> bytes, std::string_view course_id,
                                                 std::uint32_t revision)
{
    ByteReader r{bytes};
    const auto magic = r.bytes(kMagic.size());
    if (!magic || !std::ranges::equal(*magic, kMagic)) {
        return std::unexpected(std::string{"not a ghost file"});
    }
    const auto version = r.u32();
    if (!version) {
        return truncated();
    }
    if (*version != kFormatVersion) {
        return std::unexpected(std::format("format version {}, this build reads {}", *version, kFormatVersion));
    }
    const auto id_length = r.u32();
    if (!id_length) {
        return truncated();
    }
    if (*id_length > kMaxCourseIdBytes) {
        return std::unexpected(std::string{"course id too long"});
    }
    const auto id = r.bytes(*id_length);
    if (!id) {
        return truncated();
    }
    const std::string_view file_id{reinterpret_cast<const char*>(id->data()), id->size()};
    if (file_id != course_id) {
        return std::unexpected(std::format("recorded on course '{}'", file_id));
    }
    const auto file_revision = r.u32();
    if (!file_revision) {
        return truncated();
    }
    if (*file_revision != revision) {
        return std::unexpected(std::format("recorded on revision {}, the course is now revision {}", *file_revision,
                                           revision));
    }
    GhostRun run;
    const auto seconds = r.f64();
    const auto falls = r.u32();
    const auto interval = r.f64();
    const auto checkpoints = r.u32();
    if (!seconds || !falls || !interval || !checkpoints) {
        return truncated();
    }
    // The recorder's slack: a run clock summed to 600 s lands a hair past it.
    if (!std::isfinite(*seconds) || *seconds < 0.0 || *seconds > kGhostMaxSeconds + kSampleSlack) {
        return std::unexpected(std::string{"finish time out of range"});
    }
    if (*interval != kGhostSampleSeconds) {
        return std::unexpected(std::format("sample interval {} s, this build samples every {} s", *interval,
                                           kGhostSampleSeconds));
    }
    if (*checkpoints > kGhostMaxCheckpoints) {
        return std::unexpected(std::string{"too many checkpoints"});
    }
    run.seconds = *seconds;
    run.falls = *falls;
    run.checkpoint_seconds.reserve(*checkpoints);
    for (std::uint32_t i = 0; i < *checkpoints; ++i) {
        const auto value = r.f64();
        if (!value) {
            return truncated();
        }
        if (!std::isfinite(*value) || *value > run.seconds) {
            return std::unexpected(std::string{"checkpoint time out of range"});
        }
        run.checkpoint_seconds.push_back(*value < 0.0 ? -1.0 : *value);
    }
    const auto count = r.u32();
    if (!count) {
        return truncated();
    }
    // At most one sample per interval up to the finish, plus the one at time 0.
    const auto most = static_cast<std::size_t>(std::floor((run.seconds / kGhostSampleSeconds) + kSampleSlack)) + 1;
    if (*count == 0 || *count > most || *count > kGhostMaxSamples) {
        return std::unexpected(std::format("{} samples for a {:.2f} s run", *count, run.seconds));
    }
    if (r.remaining() != static_cast<std::size_t>(*count) * 32) {
        return r.remaining() < static_cast<std::size_t>(*count) * 32
                   ? truncated()
                   : std::unexpected(std::string{"trailing bytes after the samples"});
    }
    run.samples.reserve(*count);
    for (std::uint32_t i = 0; i < *count; ++i) {
        std::array<float, 7> v{};
        for (float& value : v) {
            value = r.f32().value_or(0.0f); // the size was checked above
        }
        const std::uint32_t flags = r.u32().value_or(0U);
        if (!std::ranges::all_of(v, [](float value) { return std::isfinite(value); }) || flags > kCutFlag) {
            return std::unexpected(std::format("sample {} is not a pose", i));
        }
        const glm::quat rotation{v[3], v[4], v[5], v[6]};
        const float length = glm::length(rotation);
        if (std::abs(length - 1.0f) > 1e-3f) {
            return std::unexpected(std::format("sample {}'s rotation is not a unit quaternion", i));
        }
        run.samples.push_back({.position = {v[0], v[1], v[2]}, .rotation = rotation / length, .cut = flags != 0U});
    }
    return run;
}

std::expected<std::optional<GhostRun>, std::string> load_ghost_file(const std::filesystem::path& path,
                                                                    std::string_view course_id, std::uint32_t revision)
{
    std::error_code error;
    const bool present = std::filesystem::exists(path, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        return std::unexpected(std::format("checking '{}': {}", kiln::to_utf8(path), error.message()));
    }
    if (!present) {
        return std::optional<GhostRun>{};
    }
    auto data = kiln::read_file(path, kMaxGhostBytes);
    if (!data) {
        return std::unexpected(data.error());
    }
    auto parsed = parse_ghost(*data, course_id, revision);
    if (!parsed) {
        return std::unexpected(std::format("'{}': {}", kiln::to_utf8(path), parsed.error()));
    }
    return std::optional<GhostRun>{std::move(*parsed)};
}

std::expected<bool, std::string> save_ghost_file(const std::filesystem::path& path, const GhostRun& run,
                                                 std::string_view course_id, std::uint32_t revision)
{
    // A ghost a newer build recorded on a later revision is kept for it, as progress.toml keeps its best; a file that
    // can't be read might be one, so it is left alone too.
    std::error_code ignored;
    if (std::filesystem::exists(path, ignored)) {
        auto bytes = kiln::read_file(path, kMaxGhostBytes);
        if (!bytes) {
            return std::unexpected(std::format("not saving over unreadable '{}': {}", kiln::to_utf8(path),
                                               bytes.error()));
        }
        if (const auto file_revision = header_revision(*bytes, course_id);
            file_revision.has_value() && *file_revision > revision) {
            return false;
        }
    }
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
        return std::unexpected(std::format("creating '{}': {}", kiln::to_utf8(path.parent_path()), error.message()));
    }
    const std::vector<std::byte> bytes = serialize_ghost(run, course_id, revision);
    if (auto written = kiln::write_file_atomic(path, bytes); !written) {
        return std::unexpected(written.error());
    }
    return true;
}

} // namespace taw
