#include "progress.hpp"

#include <kiln/core/file.hpp>
#include <kiln/core/log.hpp>
#include <kiln/platform/platform.hpp>

#include <toml++/toml.hpp>

#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <system_error>
#include <utility>

namespace taw {
namespace {

// The largest progress file read back (load_progress_file): saves stay within it too, so a save can never
// write a file the next load would reject (unknown tables make the serialized form larger than the input).
inline constexpr std::size_t kMaxProgressBytes = std::size_t{1} << 20;

// Shortest round-trippable decimal: a best saved at millisecond precision would lose an equal-time/fewer-falls
// win after a reload (241/240 s saved as 1.004 compares slower than the same run).
std::string format_seconds(double seconds)
{
    std::array<char, 32> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), seconds);
    std::string text{buffer.data(), result.ptr};
    // A whole number prints without '.' or exponent ("40", "12345678901234567168"): TOML would read an integer,
    // which can overflow int64. Keep it a float token.
    if (text.find_first_of(".e") == std::string::npos) {
        text += ".0";
    }
    return text;
}

// Moves an unparsable progress file aside as path + ".bad" (replacing an older one), with one warning, so starting
// fresh or overwriting it never destroys what it held.
std::expected<void, std::string> quarantine(const std::filesystem::path& path, std::string_view reason,
                                            std::string_view then)
{
    auto bad = path;
    bad += ".bad";
    std::error_code rename_error;
    std::filesystem::rename(path, bad, rename_error);
    if (rename_error) {
        return std::unexpected(std::format("backing up '{}' failed: {}", kiln::to_utf8(path),
                                            rename_error.message()));
    }
    kiln::log::warn("Progress: '{}' didn't parse ({}); {} (saved as '{}')", kiln::to_utf8(path), reason, then,
                    kiln::to_utf8(bad));
    return {};
}

} // namespace

bool Progress::record_finish(std::size_t index, double seconds, std::uint32_t falls) noexcept
{
    CourseProgress& course = courses_[index];
    course.finished = true;
    // A best needs the layout it was set on: with the course's revision unknown (its level file didn't load at
    // startup) it would be saved under a wrong one and dropped on the next load, so the finish counts but sets none.
    if (!revisions_[index].has_value()) {
        return false;
    }
    const bool better = !course.best_seconds.has_value() || seconds < *course.best_seconds ||
                        (seconds == *course.best_seconds && falls < course.best_falls);
    if (better) {
        course.best_seconds = seconds;
        course.best_falls = falls;
    }
    return better;
}

void Progress::keep_newer(std::size_t index, const NewerBest& best) noexcept
{
    std::optional<NewerBest>& kept = courses_[index].newer;
    courses_[index].finished = true;
    if (!kept.has_value() || best.revision > kept->revision ||
        (best.revision == kept->revision &&
         (best.seconds < kept->seconds || (best.seconds == kept->seconds && best.falls < kept->falls)))) {
        kept = best;
    }
}

void Progress::put_unknown_course(UnknownCourse course)
{
    for (UnknownCourse& existing : unknown_courses_) {
        if (existing.id == course.id) {
            existing = std::move(course);
            return;
        }
    }
    unknown_courses_.push_back(std::move(course));
}

std::string_view starting_level(const Progress& progress, bool tutorial) noexcept
{
    const std::optional<std::size_t> last = progress.last_course();
    if (last && progress.unlocked(*last)) {
        return kCourses[*last].file;
    }
    return tutorial && !last && !progress.course(0).finished ? kTutorialFile : kCourses[0].file;
}

std::string serialize_progress(const Progress& progress)
{
    std::string text;
    if (const auto last = progress.last_course(); last.has_value()) {
        text += std::format("last_course = \"{}\"\n", kCourses[*last].id);
    }
    for (std::size_t i = 0; i < kCourses.size(); ++i) {
        const CourseProgress& course = progress.course(i);
        text += std::format("\n[{}]\nfinished = {}\n", kCourses[i].id, course.finished ? "true" : "false");
        if (course.newer.has_value()) {
            text += std::format("best_seconds = {}\nbest_falls = {}\nbest_revision = {}\n",
                                format_seconds(course.newer->seconds), course.newer->falls, course.newer->revision);
        } else if (const auto revision = progress.revision(i); course.best_seconds.has_value() && revision.has_value()) {
            // record_finish() sets no best without a revision, so a best always has one here.
            text += std::format("best_seconds = {}\nbest_falls = {}\nbest_revision = {}\n",
                                format_seconds(*course.best_seconds), course.best_falls, *revision);
        }
        if (course.stars != 0) {
            text += std::format("stars = {}\n", course.stars);
        }
    }
    // Unknown courses ride back out field-for-field, in the order the file held them. best_falls always
    // writes: a well-typed falls with no time is still part of the record (and 0 matches an absent falls).
    for (const UnknownCourse& course : progress.unknown_courses()) {
        text += std::format("\n[{}]\nfinished = {}\n", course.id, course.finished ? "true" : "false");
        if (course.best_seconds.has_value()) {
            text += std::format("best_seconds = {}\n", format_seconds(*course.best_seconds));
        }
        text += std::format("best_falls = {}\n", course.best_falls);
        if (course.best_revision.has_value()) {
            text += std::format("best_revision = {}\n", *course.best_revision);
        }
        if (course.stars != 0) {
            text += std::format("stars = {}\n", course.stars);
        }
    }
    return text;
}

std::expected<Progress, std::string> parse_progress(std::string_view text, const CourseRevisions& revisions)
{
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed) {
        return std::unexpected(std::format("{}", parsed.error().description()));
    }
    Progress progress{revisions};
    if (const toml::node* last_node = parsed["last_course"].node()) {
        const auto last = last_node->value<std::string_view>();
        if (!last) {
            return std::unexpected(std::string{"'last_course' must be a string"});
        }
        if (const auto index = find_course(*last); index.has_value()) {
            progress.set_last_course(*index);
        }
    }
    // Courses are value members only, but record_finish needs mutable access: rebuild through a copy.
    std::array<CourseProgress, Progress::kCourses> courses{};
    for (std::size_t i = 0; i < kCourses.size(); ++i) {
        if (parsed[kCourses[i].id].node() != nullptr && parsed[kCourses[i].id].as_table() == nullptr) {
            return std::unexpected(std::format("'{}' must be a table", kCourses[i].id));
        }
        const auto* table = parsed[kCourses[i].id].as_table();
        if (table == nullptr) {
            continue;
        }
        CourseProgress course;
        if (const toml::node* finished = (*table)["finished"].node()) {
            const auto value = finished->value_exact<bool>();
            if (!value) {
                return std::unexpected(std::format("'{}': 'finished' must be a boolean", kCourses[i].id));
            }
            course.finished = *value;
        }
        if (const toml::node* seconds = (*table)["best_seconds"].node()) {
            // Any number (an integer reads exactly as a double), but not a boolean: value<double>() converts those.
            const auto value = seconds->is_number() ? seconds->value<double>() : std::nullopt;
            if (!value || !std::isfinite(*value) || *value < 0.0) {
                return std::unexpected(std::format("'{}': 'best_seconds' must be a non-negative number", kCourses[i].id));
            }
            course.best_seconds = value;
        }
        if (const toml::node* falls = (*table)["best_falls"].node()) {
            const auto value = falls->value_exact<std::int64_t>(); // value<>() would take true or 1.0
            if (!value || *value < 0 || std::cmp_greater(*value, std::numeric_limits<std::uint32_t>::max())) {
                return std::unexpected(std::format("'{}': 'best_falls' must be a non-negative integer", kCourses[i].id));
            }
            course.best_falls = static_cast<std::uint32_t>(*value);
        }
        if (const toml::node* stars = (*table)["stars"].node()) {
            const auto value = stars->value_exact<std::int64_t>();
            if (!value || *value < 0 || std::cmp_greater(*value, std::numeric_limits<std::uint32_t>::max())) {
                return std::unexpected(std::format("'{}': 'stars' must be a non-negative integer", kCourses[i].id));
            }
            course.stars = static_cast<std::uint32_t>(*value);
        }
        std::int64_t revision = 1;
        if (const toml::node* node = (*table)["best_revision"].node()) {
            const auto value = node->value_exact<std::int64_t>();
            if (!value || *value < 1 || std::cmp_greater(*value, std::numeric_limits<std::uint32_t>::max())) {
                return std::unexpected(std::format("'{}': 'best_revision' must be a positive integer", kCourses[i].id));
            }
            revision = *value;
        }
        if (course.best_seconds.has_value()) {
            course.finished = true;
            const std::optional<std::uint32_t> current = revisions[i];
            if (!current.has_value()) {
                kiln::log::info("Progress: {}'s revision is unknown; its best (revision {}) is kept untouched",
                                kCourses[i].id, revision);
                course.newer = NewerBest{.seconds = *course.best_seconds,
                                         .falls = course.best_falls,
                                         .revision = static_cast<std::uint32_t>(revision)};
                course.best_seconds.reset();
                course.best_falls = 0;
            } else if (std::cmp_greater(revision, *current)) {
                kiln::log::info("Progress: {}'s best was set on revision {}, newer than this build's {}; kept for "
                                "that build",
                                kCourses[i].id, revision, *current);
                course.newer = NewerBest{.seconds = *course.best_seconds,
                                         .falls = course.best_falls,
                                         .revision = static_cast<std::uint32_t>(revision)};
                course.best_seconds.reset();
                course.best_falls = 0;
            } else if (std::cmp_not_equal(revision, *current)) {
                kiln::log::info("Progress: {}'s best was set on revision {}, the course is now revision {}; cleared",
                                kCourses[i].id, revision, *current);
                course.best_seconds.reset();
                course.best_falls = 0;
            }
        }
        courses[i] = course;
    }
    Progress result{revisions};
    result.courses_ = courses;
    if (auto last = progress.last_course(); last.has_value()) {
        result.set_last_course(*last);
    }
    // Tables for courses this build doesn't ship ride along (fields only): dropping them here would lose a newer
    // course's finish the next time an older build saves this file over theirs (A-099). Ill-typed fields are
    // skipped rather than failing the parse: an unknown record must never make a known-good file unreadable.
    for (const auto& [key, node] : parsed) {
        const std::string_view id = key.str();
        if (id == "last_course" || find_course(id).has_value() || !node.is_table()) {
            continue;
        }
        // Only a bare-key id (every course id is a level file stem) can be written back as a [table] header.
        const bool bare = !id.empty() &&
                          id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") ==
                              std::string_view::npos;
        if (!bare) {
            continue;
        }
        const auto* table = node.as_table();
        UnknownCourse unknown{.id = std::string{id}};
        if (const toml::node* finished = (*table)["finished"].node()) {
            if (const auto value = finished->value_exact<bool>()) {
                unknown.finished = *value;
            }
        }
        if (const toml::node* seconds = (*table)["best_seconds"].node()) {
            const auto value = seconds->is_number() ? seconds->value<double>() : std::nullopt;
            if (value && std::isfinite(*value) && *value >= 0.0) {
                unknown.best_seconds = value;
            }
        }
        if (const toml::node* falls = (*table)["best_falls"].node()) {
            if (const auto value = falls->value_exact<std::int64_t>();
                value && *value >= 0 && !std::cmp_greater(*value, std::numeric_limits<std::uint32_t>::max())) {
                unknown.best_falls = static_cast<std::uint32_t>(*value);
            }
        }
        if (const toml::node* revision_node = (*table)["best_revision"].node()) {
            if (const auto value = revision_node->value_exact<std::int64_t>();
                value && *value >= 1 && !std::cmp_greater(*value, std::numeric_limits<std::uint32_t>::max())) {
                unknown.best_revision = static_cast<std::uint32_t>(*value);
            }
        }
        if (const toml::node* stars = (*table)["stars"].node()) {
            if (const auto value = stars->value_exact<std::int64_t>();
                value && *value >= 0 && !std::cmp_greater(*value, std::numeric_limits<std::uint32_t>::max())) {
                unknown.stars = static_cast<std::uint32_t>(*value);
            }
        }
        if (unknown.best_seconds.has_value()) {
            unknown.finished = true;
        }
        result.unknown_courses_.push_back(std::move(unknown));
    }
    return result;
}

std::expected<Progress, std::string> load_progress_file(const std::filesystem::path& path,
                                                        const CourseRevisions& revisions)
{
    std::error_code error;
    const bool present = std::filesystem::exists(path, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        return std::unexpected(std::format("checking '{}': {}", kiln::to_utf8(path), error.message()));
    }
    if (!present) {
        return Progress{revisions};
    }
    auto data = kiln::read_file(path, kMaxProgressBytes);
    if (!data) {
        return std::unexpected(data.error());
    }
    const std::string_view text{reinterpret_cast<const char*>(data->data()), data->size()};
    auto parsed = parse_progress(text, revisions);
    if (parsed) {
        return *parsed;
    }
    if (auto moved = quarantine(path, parsed.error(), "starting fresh"); !moved) {
        return std::unexpected(moved.error());
    }
    return Progress{revisions};
}

std::expected<Progress, std::string> save_progress_file(const std::filesystem::path& path, const Progress& progress)
{
    // The merge is what keeps another instance's newer finish: a file that can't be read is left alone (no save), and
    // one that can't be parsed is backed up before it is replaced, never overwritten silently.
    Progress merged = progress;
    std::error_code ignored;
    if (std::filesystem::exists(path, ignored)) {
        auto data = kiln::read_file(path, kMaxProgressBytes);
        if (!data) {
            return std::unexpected(std::format("not saving over unreadable '{}': {}", kiln::to_utf8(path),
                                               data.error()));
        }
        const std::string_view text{reinterpret_cast<const char*>(data->data()), data->size()};
        if (auto existing = parse_progress(text, progress.revisions()); !existing) {
            if (auto moved = quarantine(path, existing.error(), "replacing it"); !moved) {
                return std::unexpected(moved.error());
            }
        } else {
            for (std::size_t i = 0; i < kCourses.size(); ++i) {
                const CourseProgress& other = existing->course(i);
                if (other.finished && other.best_seconds.has_value()) {
                    (void)merged.record_finish(i, *other.best_seconds, other.best_falls);
                } else if (other.finished) {
                    merged.mark_finished(i);
                }
                merged.record_stars(i, other.stars);
                if (other.newer.has_value()) {
                    merged.keep_newer(i, *other.newer);
                }
            }
            // Unknown courses merge by the same better-best rule, so this save can't drop a newer build's finish.
            for (const UnknownCourse& other : existing->unknown_courses()) {
                UnknownCourse keep = other;
                for (const UnknownCourse& mine : merged.unknown_courses()) {
                    if (mine.id == other.id) {
                        keep = mine;
                        keep.finished = keep.finished || other.finished;
                        keep.stars |= other.stars;
                        // Bests compare only within one revision (absent counts as 1, as on load): across revisions
                        // the disk record stands, never a stale snapshot's faster obsolete-layout time — the owning
                        // build would drop that best on reload and the current-layout best would be lost. Within a
                        // revision the better best (lower time, then fewer falls) wins, via optional comparisons.
                        const bool same_revision =
                            keep.best_revision.value_or(1) == other.best_revision.value_or(1);
                        const bool take_other =
                            !same_revision ||
                            (other.best_seconds.has_value() &&
                             (!keep.best_seconds.has_value() || other.best_seconds < keep.best_seconds ||
                              (other.best_seconds == keep.best_seconds && other.best_falls < keep.best_falls)));
                        if (take_other) {
                            keep.best_seconds = other.best_seconds;
                            keep.best_falls = other.best_falls;
                            keep.best_revision = other.best_revision;
                        }
                        break;
                    }
                }
                merged.put_unknown_course(std::move(keep));
            }
            const auto existing_last = existing->last_course();
            if (!merged.last_course().has_value() && existing_last.has_value()) {
                merged.set_last_course(*existing_last);
            }
        }
    }
    const std::string text = serialize_progress(merged);
    if (text.size() > kMaxProgressBytes) {
        return std::unexpected(std::format("not saving {} bytes of progress over '{}': over the {}-byte read limit",
                                           text.size(), kiln::to_utf8(path), kMaxProgressBytes));
    }
    if (auto written = kiln::write_file_atomic(path, {reinterpret_cast<const std::byte*>(text.data()), text.size()});
        !written) {
        return std::unexpected(written.error());
    }
    return merged;
}

} // namespace taw
