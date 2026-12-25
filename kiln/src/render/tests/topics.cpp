#include "topics.hpp"

#include "kiln/render/self_test.hpp"

#include <array>
#include <span>

namespace kiln {

std::span<const RenderTopic> render_test_topics()
{
    static constexpr std::array kTopics{
        RenderTopic{.name = "core", .run = render_tests::core_tests},
        RenderTopic{.name = "gpu", .run = render_tests::gpu_tests},
        RenderTopic{.name = "meshes", .run = render_tests::meshes_tests},
        RenderTopic{.name = "camera", .run = render_tests::camera_tests},
        RenderTopic{.name = "taa", .run = render_tests::taa_tests},
        RenderTopic{.name = "motion", .run = render_tests::motion_tests},
        RenderTopic{.name = "sky", .run = render_tests::sky_tests},
        RenderTopic{.name = "environment", .run = render_tests::environment_tests},
        RenderTopic{.name = "materials", .run = render_tests::materials_tests},
        RenderTopic{.name = "reflections", .run = render_tests::reflections_tests},
        RenderTopic{.name = "shadows", .run = render_tests::shadows_tests},
    };
    return kTopics;
}

} // namespace kiln
