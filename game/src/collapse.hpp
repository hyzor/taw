#pragma once

// The track that falls away behind the marble (PLAN 15.4e3): which pieces a level breaks into, when each goes, and the
// clock that decides it. Nothing that falls is simulated: a piece's collision is switched off and its fall is only drawn.
// Pure data and rules; TawGame moves the entities and switches the shapes.

#include "level.hpp"

#include <kiln/render/mesh.hpp>
#include <kiln/scene/scene.hpp>

#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace taw {

inline constexpr float kNeverFalls = std::numeric_limits<float>::infinity(); // the checkpoints' and the finish's platforms
inline constexpr float kFallShake = 0.5f;   // s a piece shakes before it goes
inline constexpr float kFallVisible = 2.5f; // s it is drawn falling

// The level with its long platforms, ramps, rails and halfpipes cut into short ones, which can fall one by one. Those a
// checkpoint or the finish lies on stay whole.
[[nodiscard]] Level cut_for_collapse(const Level& level);

// When the course's clock passes each place: seconds along its ways (Collapse::ways).
class FallTimes {
public:
    // The times of `collapse`, the level's own.
    FallTimes(const Level& level, const Collapse& collapse);

    // At the way's point nearest to `place`.
    [[nodiscard]] float at(const glm::vec3& place) const noexcept;
    // For a piece that reaches from `low` to `high`: once the last of it is passed, so nobody falls through track that is
    // still ahead. kNeverFalls on a checkpoint's or the finish's platform.
    [[nodiscard]] float of(const glm::vec3& low, const glm::vec3& high) const noexcept;
    [[nodiscard]] std::span<const float> checkpoints() const noexcept { return checkpoints_; }
    // The platforms that stay: under each checkpoint and the finish.
    [[nodiscard]] std::span<const Bounds> safe() const noexcept { return safe_; }

private:
    std::vector<std::vector<TimedPlace>> ways_;
    std::vector<Bounds> safe_; // the platforms that stay
    std::vector<float> checkpoints_;
};

// One piece of a mesh that falls as a whole.
struct FallingPiece {
    float falls = kNeverFalls; // on the clock
    glm::vec3 centre{0.0f};
    std::uint32_t first_index = 0; // in the mesh
    std::uint32_t index_count = 0;
    std::uint32_t first_shape = 0; // in BrokenMesh::shapes
    std::uint32_t shape_count = 0;
};

// A static mesh and body as pieces in the order they fall, and the mesh's triangles in the same order: what still stands is
// one range of it.
struct BrokenMesh {
    std::vector<FallingPiece> pieces;
    std::vector<std::uint32_t> shapes; // indices into the body's
};

// The bounds of each of a level's shapes; LevelGeometry::piece_bounds are those of all that belongs together.
[[nodiscard]] std::vector<Bounds> shape_bounds(const LevelGeometry& geometry);

// Breaks `mesh` up, reordering its indices; `shapes` are the bounds of each of the body's shapes. A group falls together, but
// one that takes long to pass (a wire rail, a curve's fence) is broken up further, and one of loose planks into those.
[[nodiscard]] BrokenMesh break_up(kiln::MeshData& mesh, std::span<const PieceGroup> groups, std::span<const Bounds> shapes,
                                  const FallTimes& times);

// The clock. It runs faster the further ahead the marble is (CollapseTuning) and never waits for it, but rests at the start and
// at every checkpoint until the marble has left and had its head start.
class CollapseClock {
public:
    // At rest at `base`, the time of the checkpoint the marble starts from (0: the start), up to `next`, that of the one
    // after it: all before `base` is gone.
    void rest_at(float base, float next) noexcept;
    // The marble took the next checkpoint: what is left before it still falls, nothing after it before the marble leaves.
    void reach(float base, float next) noexcept;
    // `marble`: the time of the way where it is (FallTimes::at()).
    void tick(float dt, bool left, float marble, const CollapseTuning& tuning) noexcept;

    [[nodiscard]] float seconds() const noexcept { return seconds_; }
    // How many of its seconds pass in one, while it runs.
    [[nodiscard]] float rate() const noexcept { return rate_; }
    // As far as it runs for now: what goes later doesn't shake yet.
    [[nodiscard]] float until() const noexcept { return started_ ? next_ : base_; }

private:
    float seconds_ = 0.0f;
    float base_ = 0.0f;
    float next_ = kNeverFalls;
    float rate_ = 1.0f;
    float waited_ = 0.0f; // s since the marble left
    bool left_ = false;
    bool started_ = true;
};

// How a piece has moved `falling` seconds after it went, or while it shakes, `falling` still negative; `piece` makes each
// different. It turns about `centre`, a place in the space of its mesh.
[[nodiscard]] kiln::Transform fall_pose(float falling, const glm::vec3& centre, std::uint32_t piece) noexcept;
// The same for a peg, a shuttle or a lift: it falls as fast, and spins evenly about `centre`, each `object` at a speed and in a
// direction of its own. `pose` is where it would be without the spin and the fall.
[[nodiscard]] kiln::Transform spin_pose(float falling, const kiln::Transform& pose, const glm::vec3& centre,
                                        std::uint32_t object) noexcept;
// And for a disk or what turns over the track, which wobbles, sways and tumbles, each `object` in its own way. `pose` is where it would be, or what rides on it, had it not gone; it turns about `centre`. `tumble`: 0 to 1, how far
// it may turn over; a wide disk only rocks.
[[nodiscard]] kiln::Transform tumble_pose(float falling, const kiln::Transform& pose, const glm::vec3& centre, float tumble,
                                          std::uint32_t object) noexcept;

} // namespace taw
