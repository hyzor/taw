#pragma once

// The ghost of a course's best run (PLAN 10.7): the run that sets a course's best is recorded (the marble's pose 30
// times a second from the first push, on the run clock) and saved beside progress.toml; later runs of the course
// replay it as a faded copy of the marble on the same clock, so the player races their own line. Pure data, driven by
// TawGame once per tick; the file format is a small versioned binary, little-endian whatever the host.

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace taw {

// Every 8th tick at 240 Hz: smooth under interpolation, ~32 bytes a sample.
inline constexpr double kGhostSampleSeconds = 1.0 / 30.0;
// A run longer than this isn't recorded (it saves no ghost): the buffer is reserved once, at course load.
inline constexpr double kGhostMaxSeconds = 600.0;
inline constexpr std::size_t kGhostMaxSamples = static_cast<std::size_t>(kGhostMaxSeconds / kGhostSampleSeconds) + 1;
// Checkpoints a ghost file may list (the run's checkpoint bitmask has 32 bits).
inline constexpr std::size_t kGhostMaxCheckpoints = 32;
// How much of the glass the ghost keeps (glass.frag's opacity, MeshDraw::color alpha): the rest is the scene behind it.
inline constexpr float kGhostOpacity = 0.5f;
// The ghost's glass tint (MeshDraw::color rgb): a cool blue, so it never reads as the player's marble.
inline constexpr glm::vec3 kGhostTint{0.35f, 0.6f, 1.0f};

struct GhostSample {
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    bool cut = false; // the first sample after a respawn: playback jumps to it instead of gliding from the one before
};

struct GhostPose {
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
};

// A recorded run: sample i is the pose kGhostSampleSeconds × i after the first push.
struct GhostRun {
    double seconds = 0.0;    // the run's finish time
    std::uint32_t falls = 0; // and falls: a ghost is replaced only by a better run (time, then falls)
    std::vector<GhostSample> samples;
    // When the run first reached each checkpoint (course order; negative: never), for the splits (PLAN 10.8).
    std::vector<double> checkpoint_seconds;
};

// True when a run of `seconds`/`falls` beats `best` (lower time, or the same time with fewer falls), as
// Progress::record_finish() judges a best.
[[nodiscard]] bool ghost_beats(double seconds, std::uint32_t falls, const GhostRun& best) noexcept;

// The pose at `seconds` on the run clock: samples interpolated (position lerp, rotation slerp), none blended across a
// cut (the pose holds until the jump), clamped to the first and last sample. None without samples.
[[nodiscard]] std::optional<GhostPose> ghost_pose(std::span<const GhostSample> samples, double seconds) noexcept;

// Records the current run. reserve() at course load; then every call is allocation-free.
class GhostRecorder {
public:
    void reserve(std::size_t checkpoints);
    // Empty again, for a run on a course with `checkpoints` checkpoints (at most the reserved count).
    void restart(std::size_t checkpoints) noexcept;
    // The marble respawned: the next sample is a cut.
    void cut() noexcept { cut_pending_ = true; }
    // One tick of the running run, its clock at `seconds` after the tick: takes the samples due by then.
    void record(double seconds, glm::vec3 position, glm::quat rotation) noexcept;
    // The run is on checkpoint `index` at `seconds`: kept the first time only.
    void reach_checkpoint(std::uint32_t index, double seconds) noexcept;
    // The run finished: its time and falls.
    void finish(double seconds, std::uint32_t falls) noexcept;

    // The run outgrew kGhostMaxSeconds: it isn't a whole recording, so it saves no ghost.
    [[nodiscard]] bool overflowed() const noexcept { return overflowed_; }
    [[nodiscard]] const GhostRun& run() const noexcept { return run_; }

private:
    GhostRun run_;
    std::size_t checkpoint_capacity_ = 0;
    bool cut_pending_ = false;
    bool overflowed_ = false;
};

// The file's bytes: magic "TAWG", format version, the course's id and revision, the run's time and falls, the sample
// interval, the checkpoint times and the samples.
[[nodiscard]] std::vector<std::byte> serialize_ghost(const GhostRun& run, std::string_view course_id,
                                                     std::uint32_t revision);

// Parses serialize_ghost()'s bytes for course `course_id` at `revision`. Fails on a wrong magic, version, course,
// revision or sample interval, on a truncated or overlong file, and on values that aren't finite or in range.
[[nodiscard]] std::expected<GhostRun, std::string> parse_ghost(std::span<const std::byte> bytes,
                                                               std::string_view course_id, std::uint32_t revision);

// Loads `path`: none when there is no file; an error when it can't be read or parsed (the caller plays without).
[[nodiscard]] std::expected<std::optional<GhostRun>, std::string> load_ghost_file(const std::filesystem::path& path,
                                                                                  std::string_view course_id,
                                                                                  std::uint32_t revision);

// Writes `run` to `path` atomically (creating its directory), unless the file there already holds a ghost of this
// course that `run` doesn't beat, or one recorded on a later revision (a newer build's): a second running instance's slower "best" must not replace a better
// ghost (as progress.toml's merge keeps the better best). Returns whether it wrote.
[[nodiscard]] std::expected<bool, std::string> save_ghost_file(const std::filesystem::path& path, const GhostRun& run,
                                                               std::string_view course_id, std::uint32_t revision);

} // namespace taw
