// What the renderer stands on: allocation tracking, the frame arena, the scene, PNG files.

#include "lit_support.hpp"
#include "topics.hpp"

#include "kiln/core/alloc_tracker.hpp"
#include "kiln/core/frame_arena.hpp"
#include "kiln/core/log.hpp"
#include "kiln/render/ambient_occlusion.hpp"
#include "kiln/platform/image.hpp"
#include "kiln/render/environment.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/motion_vectors.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/reflection_probe.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/shadow.hpp"
#include "kiln/render/sky_draw.hpp"
#include "kiln/render/temporal_resolve.hpp"
#include "kiln/render/upload.hpp"
#include "kiln/scene/scene.hpp"


#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <memory>
#include <memory_resource>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

namespace kiln::render_tests {
namespace {

// Screenshots are written by save_png(): a BGRA image must come back from the file as the same colors, opaque.
void test_png(Checker& c)
{
    constexpr std::uint32_t kWidth = 3;
    constexpr std::uint32_t kHeight = 2;
    std::vector<std::byte> bgra;
    for (std::uint32_t i = 0; i < kWidth * kHeight; ++i) {
        const auto value = [&](std::uint32_t k) { return static_cast<std::byte>((i * 40U + k * 7U) & 0xffU); };
        bgra.insert(bgra.end(), {value(2), value(1), value(0), std::byte{0}}); // B, G, R, alpha 0 (dropped)
    }
    // A private fixture directory, claimed exclusively: a name collision fails the test instead of working in
    // (and cleaning up) somebody else's directory.
    const std::filesystem::path fixture =
        std::filesystem::temp_directory_path() /
        std::format("kiln-self-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code fixture_error;
    if (!std::filesystem::create_directory(fixture, fixture_error) || fixture_error) {
        c.check(false, "save_png test fixture directory claimed");
        return;
    }
    const std::filesystem::path path = fixture / "image.png";
    const auto saved = save_png(path, {.width = kWidth, .height = kHeight, .bgra = true, .pixels = bgra});
    c.check(saved.has_value(), "save_png writes a 3x2 BGRA image");
    const auto loaded = load_png(path);
    bool same = loaded && loaded->width == kWidth && loaded->height == kHeight &&
                loaded->rgba.size() == bgra.size();
    for (std::size_t i = 0; same && i < bgra.size(); i += 4) {
        same = loaded->rgba[i] == bgra[i + 2] && loaded->rgba[i + 1] == bgra[i + 1] &&
               loaded->rgba[i + 2] == bgra[i] && loaded->rgba[i + 3] == std::byte{255};
    }
    c.check(same, "the PNG reads back with the same colors, opaque, rows top to bottom");
    // Six columns, the outer two cut off by the square shape; the middle four, black and white by turns, average in
    // linear light (188, not 128). The bottom half is blue, given as B, G, R.
    std::vector<std::byte> stripes;
    for (std::uint32_t y = 0; y < 4; ++y) {
        for (std::uint32_t x = 0; x < 6; ++x) {
            const bool edge = x == 0 || x == 5;
            const std::byte grey = !edge && x % 2 == 0 ? std::byte{255} : std::byte{0};
            stripes.insert(stripes.end(), {y < 2 ? grey : std::byte{255}, y < 2 ? grey : std::byte{0},
                                           edge ? std::byte{255} : (y < 2 ? grey : std::byte{0}), std::byte{0}});
        }
    }
    const PixelsView view{.width = 6, .height = 4, .bgra = true, .pixels = stripes};
    const LoadedImage half = scaled_to_cover(view, 2, 2);
    const std::vector<std::byte> expected{std::byte{188}, std::byte{188}, std::byte{188}, std::byte{255},
                                          std::byte{188}, std::byte{188}, std::byte{188}, std::byte{255},
                                          std::byte{0},   std::byte{0},   std::byte{255}, std::byte{255},
                                          std::byte{0},   std::byte{0},   std::byte{255}, std::byte{255}};
    const LoadedImage larger = scaled_to_cover(view, 32, 18);
    // Three columns, the middle one white, over two: each new pixel has half of it, a third of what it covers.
    std::vector<std::byte> middle(std::size_t{3} * 3 * 4, std::byte{0});
    for (std::size_t y = 0; y < 3; ++y) {
        std::fill_n(middle.begin() + static_cast<std::ptrdiff_t>((y * 12) + 4), 4, std::byte{255});
    }
    const LoadedImage shared = scaled_to_cover({.width = 3, .height = 3, .pixels = middle}, 2, 2);
    bool even = shared.rgba.size() == 16;
    for (std::size_t i = 0; even && i < shared.rgba.size(); ++i) {
        even = shared.rgba[i] == (i % 4 == 3 ? std::byte{255} : std::byte{156});
    }
    constexpr std::uint32_t kHuge = 1U << 31U; // whose bytes wrap round to 0
    c.check(even && scaled_to_cover({.width = kHuge, .height = kHuge}, 2, 2).rgba.empty(),
            "a pixel between two new ones is shared by them; a size that doesn't match the pixels gives nothing");
    c.check(half.width == 2 && half.height == 2 && half.rgba == expected && larger.rgba.size() == std::size_t{32} * 18 * 4 &&
                scaled_to_cover(view, 0, 2).rgba.empty(),
            "an image scales to its middle in the new shape, averaged in linear light");
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    const auto short_pixels =
        save_png(path, {.width = kWidth, .height = kHeight, .pixels = std::span{bgra}.first(4)});
    c.check(!short_pixels && !std::filesystem::exists(path), "save_png rejects too few pixels and writes nothing");
    const PixelsView pixels{.width = kWidth, .height = kHeight, .bgra = true, .pixels = bgra};
    c.check(save_png(path, pixels) && save_png(path, pixels), "save_png creates a file and overwrites a regular file");
    const std::filesystem::path dir_path = path.parent_path() / (path.filename().string() + "-dir");
    std::filesystem::create_directories(dir_path, ignored);
    c.check(!save_png(dir_path, pixels) && std::filesystem::is_directory(dir_path),
            "save_png refuses a directory as its output");
    std::filesystem::remove_all(dir_path, ignored);
    // A link as the output: opening it would truncate its target. Checked where links can be created.
    const std::filesystem::path link_path = path.parent_path() / (path.filename().string() + "-link.png");
    std::error_code link_error;
    std::filesystem::create_symlink(path, link_path, link_error);
    if (!link_error) {
        const auto size_before = std::filesystem::file_size(path, ignored);
        c.check(!save_png(link_path, pixels) && std::filesystem::file_size(path, ignored) == size_before &&
                    std::filesystem::is_symlink(link_path),
                "save_png refuses a link as its output, its target untouched");
        std::filesystem::remove(link_path, ignored);
    }
    // A hard link to the output: replacing the entry leaves the other name's contents alone.
    const std::filesystem::path hard_path = path.parent_path() / (path.filename().string() + "-hard.png");
    std::error_code hard_error;
    std::filesystem::create_hard_link(path, hard_path, hard_error);
    if (!hard_error) {
        const PixelsView smaller{.width = 2, .height = 1, .bgra = true, .pixels = std::span{bgra}.first(8)};
        const auto replaced = save_png(path, smaller);
        const auto through_hard = load_png(hard_path);
        const auto at_path = load_png(path);
        c.check(replaced && through_hard && through_hard->width == kWidth && at_path && at_path->width == 2,
                "save_png replaces the output entry; a hard-linked name keeps the old image");
        std::filesystem::remove(hard_path, ignored);
    }
    std::filesystem::remove_all(fixture, ignored);
}

// FrameArena: memory is reused after reset(), and allocations beyond the buffer are counted. Scene mesh renderers:
// set_mesh_renderer() adds once per entity and replaces afterwards.
void test_frame_arena_and_scene(Checker& c)
{
    log::info("Self test: frame arena, scene mesh renderers");
    FrameArena arena{1024};
    void* first = arena.resource()->allocate(256, 16);
    arena.reset();
    void* again = arena.resource()->allocate(256, 16);
    c.check(first == again, "the arena reuses its buffer after reset()");
    {
        std::pmr::vector<std::byte> big{arena.resource()};
        big.resize(4096); // larger than the buffer: comes from the heap through the counting upstream
        c.check(arena.overflow_bytes() >= 4096, "allocations beyond the buffer are counted as overflow");
    }
    arena.reset(); // logs the overflow warning once
    c.check(arena.overflow_bytes() == 0, "reset() clears the overflow count");

    Scene scene;
    const Entity a = scene.create();
    const Entity b = scene.create();
    scene.set_mesh_renderer(b, MeshRenderer{.mesh = {.index_count = 3}});
    scene.set_mesh_renderer(b, MeshRenderer{.mesh = {.index_count = 6}});
    c.check(scene.mesh_renderers().size() == 1 && scene.mesh_renderer_entities()[0] == b &&
                scene.mesh_renderers()[0].mesh.index_count == 6 && a != b,
            "set_mesh_renderer adds a component once and then replaces it");
    scene.clear();
    const Entity recreated = scene.create();
    c.check(scene.size() == 1 && scene.mesh_renderers().empty() && recreated.index == 0,
            "clear() forgets every entity and renderer (course switching, PLAN 10.3d)");
}

// Where test_heap_tracking() stores its pointers so the allocations can't be omitted.
std::vector<int>* volatile g_escaped_vector = nullptr;

int* volatile g_escaped_storage = nullptr;

// The tracker must see allocations, or "zero allocations per frame" would be meaningless.
void test_heap_tracking(Checker& c)
{
    log::info("Self test: heap allocation tracking ({})", heap_tracking_enabled() ? "on" : "off in this build");
    if (!heap_tracking_enabled()) {
        return;
    }
    // The pointers are stored through volatiles, which makes the allocations observable: compilers may omit the
    // allocation of a new-expression whose memory never escapes (C++14, [expr.new]; GCC did here, HANDBOOK F-030).
    const std::uint64_t before = heap_allocation_count();
    {
        auto values = std::make_unique<std::vector<int>>(1000); // two allocations: the vector and its storage
        g_escaped_vector = values.get();
        g_escaped_storage = values->data();
        c.check(values->size() == 1000, "test allocation succeeded");
    }
    g_escaped_vector = nullptr;
    g_escaped_storage = nullptr;
    c.check(heap_allocation_count() - before >= 2, "operator new calls are counted");
}

} // namespace

void core_tests(const GpuContext& /*gpu*/, Checker& c)
{
    test_heap_tracking(c);
    test_frame_arena_and_scene(c);
    test_png(c);
}

} // namespace kiln::render_tests
