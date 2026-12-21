#include "courses.hpp"

#include "level.hpp"

#include <kiln/core/log.hpp>

namespace taw {

CourseRevisions read_course_revisions(const std::filesystem::path& levels_dir)
{
    CourseRevisions revisions{};
    for (std::size_t i = 0; i < kCourses.size(); ++i) {
        // The whole level is parsed: five small files once at startup, and a file that fails to load can't be played,
        // so its records must not be judged against a revision it may not even declare.
        if (auto level = load_level(levels_dir / kCourses[i].file); level) {
            revisions[i] = level->revision;
        } else {
            kiln::log::warn("Progress: {}'s revision is unknown ({}); its records are kept untouched", kCourses[i].id,
                            level.error());
        }
    }
    return revisions;
}

} // namespace taw
