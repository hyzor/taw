#pragma once

// A mesh's place in the MeshPool (mesh.hpp). Plain data in its own header so scene components can refer to meshes
// without including Vulkan.

#include <cstdint>

namespace kiln {

struct MeshRange {
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    std::int32_t vertex_offset = 0; // added to each index (vkCmdDrawIndexed's vertexOffset)
    std::uint32_t vertex_count = 0;
};

} // namespace kiln
