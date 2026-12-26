// Self tests: the game's UI on the real window: the font atlas, the menu under the mouse, the HUD's pixels.

#include "tests/support.hpp"

#include "courses.hpp"
#include "hud.hpp"
#include "icons.hpp"
#include "medals.hpp"
#include "menu.hpp"
#include "progress.hpp"
#include "run.hpp"
#include "taw_game.hpp"

#include <kiln/core/file.hpp>
#include <kiln/core/log.hpp>
#include <kiln/platform/events.hpp>
#include <kiln/platform/image.hpp>
#include <kiln/platform/keyboard.hpp>
#include <kiln/platform/virtual_gamepad.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/platform/window.hpp>
#include <kiln/render/camera.hpp>
#include <kiln/render/environment.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/gpu_memory.hpp>
#include <kiln/render/mesh.hpp>
#include <kiln/render/mesh_draw.hpp>
#include <kiln/render/pipeline.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/render/scene_color.hpp>
#include <kiln/render/shadow.hpp>
#include <kiln/render/swapchain.hpp>
#include <kiln/render/upload.hpp>
#include <kiln/ui/ui.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace taw::tests {
namespace {

struct UiFixture {
    std::vector<std::byte> text_font;
    std::vector<std::byte> heading_font;
    std::vector<kiln::LoadedImage> icons;
    std::unique_ptr<kiln::Renderer> renderer;
    std::unique_ptr<kiln::Ui> ui; // after the renderer it draws with

    [[nodiscard]] kiln::UiFonts fonts() const { return {.text = text_font, .heading = heading_font}; }
};

std::optional<UiFixture> create_ui(kiln::GpuContext& gpu, kiln::Window& window, Checker& c)
{
    auto base = kiln::base_path();
    if (c.expect(base, "base path available") == nullptr) {
        return std::nullopt;
    }
    auto text = kiln::read_file(*base / "fonts" / kHudFontFile, std::size_t{1} << 24);
    auto heading = kiln::read_file(*base / "fonts" / kHudHeadingFontFile, std::size_t{1} << 24);
    auto icons = load_icons(*base / "icons");
    auto renderer = kiln::Renderer::create(gpu, window, {.present_mode = kiln::PresentMode::Fifo, .taa_samples = 1});
    if (c.expect(text, "shipped HUD font loaded") == nullptr || c.expect(heading, "shipped heading font loaded") == nullptr ||
        c.expect(icons, "shipped icons loaded") == nullptr || c.expect(renderer, "renderer created") == nullptr) {
        return std::nullopt;
    }
    UiFixture f{.text_font = std::move(*text),
                .heading_font = std::move(*heading),
                .icons = std::move(*icons),
                .renderer = std::move(*renderer),
                .ui = nullptr};
    auto ui = kiln::Ui::create(*f.renderer, f.fonts(), {.icons = f.icons});
    if (c.expect(ui, "UI created (atlas, pipeline, buffers)") == nullptr) {
        return std::nullopt;
    }
    f.ui = std::move(*ui);
    return f;
}

void test_ui_text(Checker& c, UiFixture& f)
{
    kiln::log::info("Taw self test: UI text, icons and quads");
    kiln::Renderer& renderer = *f.renderer;
    kiln::Ui& ui = *f.ui;
    const kiln::UiFonts fonts = f.fonts();

    // Batch overflow: a 2-quad batch drops the rest of the frame (one warning) instead of writing past its buffer.
    {
        auto small_created = kiln::Ui::create(renderer, fonts, kiln::UiDesc{.max_quads = 2});
        std::unique_ptr<kiln::Ui>* small_ptr = c.expect(small_created, "a small UI batch created");
        if (small_ptr != nullptr) {
            kiln::Ui& small = **small_ptr;
            small.begin_frame({.width = 1280, .height = 720});
            small.panel(0.0f, 0.0f, 10.0f, 10.0f, glm::vec4{1.0f});
            small.panel(0.0f, 10.0f, 10.0f, 10.0f, glm::vec4{1.0f});
            small.panel(0.0f, 20.0f, 10.0f, 10.0f, glm::vec4{1.0f});
            c.check(small.dropped_quads() == 1, "quad batch overflow drops quads past its capacity");
        }
        small_created = std::unexpected(std::string{"destroyed"});
    }

    bool medal_icons_ok = !medal_icon(Medal::None) && !medal_disc_icon(Medal::None);
    for (const auto& [medal, metal] : {std::pair{Medal::Bronze, "bronze.png"}, std::pair{Medal::Silver, "silver.png"},
                                       std::pair{Medal::Gold, "gold.png"}, std::pair{Medal::Creator, "creator.png"}}) {
        const auto whole = medal_icon(medal);
        const auto disc = medal_disc_icon(medal);
        medal_icons_ok = medal_icons_ok && whole && disc && kIconFiles.at(*whole) == std::string{"medal_"} + metal &&
                         kIconFiles.at(*disc) == std::string{"disc_"} + metal;
    }
    c.check(medal_icons_ok, "every medal, the creator's too, has its own icon and disc");
    {
        std::vector<kiln::LoadedImage> mixed(2);
        for (std::uint32_t i = 0; i < 2; ++i) {
            const std::uint32_t side = 4u << i;
            mixed[i] = {.width = side, .height = side, .rgba = std::vector<std::byte>(std::size_t{side} * side * 4)};
        }
        c.check(!kiln::Ui::create(renderer, fonts, {.icons = mixed}).has_value(), "icons of different sizes are refused");
    }

    // Atlas: built from the shipped font at the target's height, rebuilt on a height change, measured in units.
    const bool built = ui.begin_frame({.width = 1280, .height = 720});
    const float line_720 = ui.line_height();
    const float width_720 = ui.text_width("First steps");
    const bool rebuilt_4k = ui.begin_frame({.width = 3840, .height = 2160});
    const float line_4k = ui.line_height();
    const float width_4k = ui.text_width("First steps");
    const bool back_720 = ui.begin_frame({.width = 1280, .height = 720});
    const bool same_again = ui.begin_frame({.width = 1280, .height = 720});
    c.check(built && rebuilt_4k && back_720 && !same_again && width_720 > 0.0f &&
                std::abs(width_4k - width_720) < 0.02f * width_720 &&
                std::abs(line_4k - line_720) < 0.02f * line_720 && ui.text_width("WW") > ui.text_width("ii") &&
                ui.text_width("") == 0.0f,
            "font atlas built from the shipped font, rebuilt on height change, and text measures in units");

    // Fixed-width digits: a clock keeps its width whatever it reads, in both faces.
    bool digits_even = true;
    for (const auto size : {kiln::Ui::TextSize::Normal, kiln::Ui::TextSize::Medium, kiln::Ui::TextSize::Large}) {
        digits_even = digits_even && ui.text_width("0", size) > 0.0f &&
                      ui.text_width("11.1", size) == ui.text_width("48.0", size);
    }
    c.check(digits_even, "every digit is as wide as the others");
}

void test_menu(Checker& c, kiln::Ui& ui)
{
    kiln::log::info("Taw self test: the menu, its motion and the mouse in it");
    // The finish card and the course menu with medals and ratings fit the quad batch.
    Run medal_run;
    medal_run.pushed();
    medal_run.tick(9.5);
    medal_run.finish();
    const MedalTimes medal_times{.gold = 9.0, .silver = 10.0, .bronze = 16.5, .creator = 8.458};
    CourseRevisions medal_revisions{};
    medal_revisions.fill(1U);
    Progress medal_progress{medal_revisions};
    std::vector<MenuCourse> medal_courses;
    for (std::size_t i = 0; i < kCourses.size(); ++i) {
        (void)medal_progress.record_finish(i, 8.0 + static_cast<double>(i), 0);
        medal_courses.push_back({.name = "A course name", .difficulty = std::uint8_t{3}, .medals = medal_times});
    }
    // The menu's motion: a screen slides in and the highlight glides, over in a moment; input doesn't wait for either.
    {
        Menu moving_menu;
        const auto draw_after = [&](std::optional<float> dt) {
            (void)ui.begin_frame({.width = 1280, .height = 720});
            moving_menu.draw(ui, {.courses = medal_courses, .progress = medal_progress, .dt = dt, .keys = {}});
            return moving_menu.moving();
        };
        const auto settles = [&] { // within a quarter of a second at 100 fps
            int frames = 0;
            while (draw_after(0.01f) && frames < 100) {
                ++frames;
            }
            return frames > 3 && frames <= 25;
        };
        moving_menu.open_menu();
        const bool opens = settles();
        moving_menu.move(1, kCourses.size());
        const bool glides = settles();
        moving_menu.point(0.0f, 0.0f);
        moving_menu.move(1, kCourses.size());
        c.check(!draw_after(0.01f), "with the mouse in use the highlight is there at once");
        moving_menu.forget_pointer();
        moving_menu.enter(Menu::Screen::Courses);
        const bool goes = settles();
        moving_menu.change_tab(1);
        const bool tab_moves = draw_after(0.01f);
        // The arrow back is where it ends up, though the screen has only begun to move.
        bool pressed = false;
        for (int y = 0; y < 720 && !pressed; y += 8) {
            for (int x = 0; x < 190 && !pressed; x += 8) {
                (void)moving_menu.click_at(static_cast<float>(x), static_cast<float>(y));
                pressed = moving_menu.screen() == Menu::Screen::Main;
            }
        }
        const bool still_menu = !draw_after(std::nullopt);
        moving_menu.move(1, kCourses.size());
        c.check(opens && glides && goes && tab_moves && pressed, "the menu's screens slide in and its highlight glides, "
                                                                 "and a click needn't wait for them");
        c.check(still_menu && !draw_after(std::nullopt), "without animations the menu is always where it ends up");
        (void)ui.begin_frame({.width = 1280, .height = 720});
    }
    draw_hud(ui, "First steps", medal_run, {.previous_best = 9.4, .medals = medal_times});
    const bool card_drawn = !ui.empty() && ui.dropped_quads() == 0;
    (void)ui.begin_frame({.width = 1280, .height = 720});
    Menu mouse_menu;
    const auto draw_menu = [&] {
        (void)ui.begin_frame({.width = 1280, .height = 720});
        mouse_menu.draw(ui, {.courses = medal_courses, .current = 0, .progress = medal_progress, .keys = {}});
        return !ui.empty() && ui.dropped_quads() == 0;
    };
    mouse_menu.enter_courses(0);
    const bool undrawn = mouse_menu.select_at(200.0f, 200.0f, kCourses.size());
    c.check(card_drawn && draw_menu(), "the finish card and the course menu draw medals and ratings within the quad batch");

    // The mouse in the menu (PLAN 11.3), down a column a pixel at a time: every entry once, in order; none beside it,
    // before the first draw, or on another screen until that is drawn.
    const auto entries_down = [&](float x) {
        std::vector<std::size_t> found;
        for (int y = 0; y < 720; ++y) {
            if (mouse_menu.select_at(x, static_cast<float>(y), kCourses.size()) &&
                (found.empty() || found.back() != mouse_menu.selected())) {
                found.push_back(mouse_menu.selected());
            }
        }
        return found;
    };
    const auto all_entries = [&] {
        std::vector<std::size_t> entries(mouse_menu.entry_count(kCourses.size()));
        std::ranges::iota(entries, std::size_t{0});
        return entries;
    };
    const bool courses_found = entries_down(200.0f) == all_entries();
    const bool beside = entries_down(5.0f).empty() && entries_down(900.0f).empty(); // the window's edge, the picture
    mouse_menu.open_menu();
    const bool too_early = !entries_down(640.0f).empty();
    c.check(!undrawn && courses_found && beside && !too_early && draw_menu() && entries_down(640.0f) == all_entries(),
            "the mouse finds each menu entry where it is drawn, and only on the screen as drawn");

    // Its tabs and buttons: found by clicking every few pixels, as their places follow the font.
    const auto click_until = [&](int top, const auto& done) {
        for (int y = top; y < 720; y += 4) {
            for (int x = 190; x < 1280; x += 4) { // right of the arrow back
                const Menu::Kind kind = mouse_menu.click_at(static_cast<float>(x), static_cast<float>(y));
                if (done(kind)) {
                    return true;
                }
            }
        }
        return false;
    };
    mouse_menu.enter_courses(0);
    (void)draw_menu();
    const bool tab_clicked = click_until(0, [&](Menu::Kind) { return mouse_menu.screen() == Menu::Screen::Random; });
    for (int i = 0; i < 40; ++i) {
        mouse_menu.generated().saved.push_back({.name = "Random 5 · 4294967295", .difficulty = std::uint8_t{5}});
    }
    mouse_menu.enter(Menu::Screen::Saved);
    (void)draw_menu();
    constexpr int kBelowTabs = 140;
    const bool asks = click_until(kBelowTabs, [&](Menu::Kind) { return mouse_menu.asking(); });
    const bool waits = !click_until(kBelowTabs, [&](Menu::Kind kind) { return kind == Menu::Kind::Delete; }); // until drawn again
    (void)draw_menu();
    const bool keeps_early = [&] { // Del, then a click where the button was before it was drawn again
        mouse_menu.back();
        (void)draw_menu();
        mouse_menu.ask_delete();
        return !click_until(kBelowTabs, [&](Menu::Kind kind) { return kind == Menu::Kind::Delete; });
    }();
    (void)draw_menu();
    const bool keeps = click_until(kBelowTabs, [&](Menu::Kind) { return !mouse_menu.asking(); });
    mouse_menu.ask_delete();
    (void)draw_menu();
    const bool still_asking = mouse_menu.asking();
    const bool row_keeps = mouse_menu.select_at(200.0f, 170.0f, kCourses.size()) && !mouse_menu.asking();
    c.check(tab_clicked && asks && waits && keeps_early && keeps && still_asking && row_keeps,
            "clicks change tabs and ask before deleting, and a click on the list keeps the course");

    // The arrow back to the main screen, on every screen under it: the leftmost thing to click.
    bool all_back = true;
    for (const Menu::Screen screen :
         {Menu::Screen::Courses, Menu::Screen::Random, Menu::Screen::Saved, Menu::Screen::Marbles,
          Menu::Screen::Controls, Menu::Screen::Settings}) {
        mouse_menu.enter(screen);
        (void)draw_menu();
        for (int x = 0; x < 1280 && mouse_menu.screen() == screen; x += 4) {
            for (int y = 0; y < 720 && mouse_menu.screen() == screen; y += 4) {
                (void)mouse_menu.click_at(static_cast<float>(x), static_cast<float>(y));
            }
        }
        all_back = all_back && mouse_menu.screen() == Menu::Screen::Main;
    }
    c.check(all_back, "every screen under the main one has an arrow back to click");

    // A screen that opens under a resting mouse selects the entry there, unless the keys were used since.
    const auto opens_on = [&](bool keys) {
        mouse_menu.enter(Menu::Screen::Courses);
        mouse_menu.select(3);
        (void)draw_menu();
        (void)mouse_menu.select_at(200.0f, 170.0f, kCourses.size());
        const std::size_t under = mouse_menu.selected();
        mouse_menu.select(3);
        mouse_menu.point(200.0f, 170.0f);
        if (keys) {
            mouse_menu.forget_pointer();
        }
        mouse_menu.enter(Menu::Screen::Courses);
        (void)draw_menu();
        return under != 3 && mouse_menu.selected() == (keys ? 3 : under);
    };
    c.check(opens_on(false) && opens_on(true), "a screen opening under the mouse selects what lies there, not after the keys");
    mouse_menu.enter(Menu::Screen::Saved);

    // A long list scrolls: going down it, the selected entry is always among those drawn.
    mouse_menu.select(0);
    bool in_sight = true;
    for (std::size_t entry = 0; entry < mouse_menu.generated().saved.size(); ++entry) {
        mouse_menu.select(entry);
        in_sight = draw_menu() && in_sight;
        in_sight = std::ranges::contains(entries_down(200.0f), entry) && in_sight;
    }
    c.check(in_sight, "a list longer than the screen scrolls with the selection");
}

// Draws real frames; destroys the fixture's UI at the end.
void test_hud_pixels(Checker& c, kiln::Window& window, UiFixture& f)
{
    kiln::log::info("Taw self test: the HUD's pixels");
    kiln::Renderer& renderer = *f.renderer;
    kiln::Keyboard keyboard;
    Run run;
    run.pushed();
    run.tick(12.34);
    run.fell();
    kiln::Ui* active = f.ui.get();
    const auto draw_frame = [&](bool with_hud) -> bool {
        kiln::pump_events(window, keyboard);
        auto frame = renderer.begin_frame();
        if (!frame) {
            return false;
        }
        renderer.set_frame_data(*frame, kiln::FrameData{});
        renderer.begin_scene(*frame, glm::vec4{0.5f, 0.5f, 0.5f, 1.0f});
        renderer.end_scene(*frame);
        std::array<kiln::OverlayDraw, 1> overlays{};
        std::size_t count = 0;
        if (active != nullptr) {
            (void)active->begin_frame(frame->extent);
            if (with_hud) {
                draw_hud(*active, "First steps", run);
            }
            if (!active->empty()) {
                overlays[count++] = active->overlay();
            }
        }
        renderer.end_frame(*frame, std::span{overlays}.first(count));
        return !renderer.failed();
    };
    const auto capture_frame =
        [&](bool with_hud, kiln::CaptureStage stage = kiln::CaptureStage::Final) -> std::optional<kiln::CapturedImage> {
        if (!renderer.request_capture(stage)) {
            return std::nullopt;
        }
        for (int attempt = 0; attempt < 64; ++attempt) {
            if (!draw_frame(with_hud)) {
                if (renderer.failed()) {
                    return std::nullopt;
                }
                continue;
            }
            if (auto image = renderer.take_capture()) {
                return image;
            }
        }
        return std::nullopt;
    };
    const auto sum_at = [](const kiln::CapturedImage& image, std::uint32_t x, std::uint32_t y) {
        const std::size_t index = ((static_cast<std::size_t>(y) * image.width) + x) * 4;
        int sum = 0;
        for (std::size_t channel = 0; channel < 3; ++channel) {
            sum += std::to_integer<int>(image.pixels[index + channel]);
        }
        return sum;
    };
    const auto check_hud_pixels = [&](const kiln::CapturedImage& image, const kiln::CapturedImage& clear,
                                      std::string_view what) {
        // The window may have been resized between the two captures; sampling either image at the other's size
        // would read out of bounds. A size mismatch is a failed check here, never a crash.
        if (image.width != clear.width || image.height != clear.height || image.width <= 8 || image.height <= 8) {
            c.check(false, what);
            kiln::log::error("         capture sizes differ: HUD {}x{}, clear {}x{}", image.width, image.height,
                             clear.width, clear.height);
            return;
        }
        const int background = sum_at(clear, 8, 8);
        int darkest = 100000;
        int brightest = -1;
        const std::uint32_t max_x = std::min(image.width, 560u);
        const std::uint32_t max_y = std::min(image.height, 160u);
        for (std::uint32_t y = 0; y < max_y; ++y) {
            for (std::uint32_t x = 0; x < max_x; ++x) {
                const int sum = sum_at(image, x, y);
                darkest = std::min(darkest, sum);
                brightest = std::max(brightest, sum);
            }
        }
        const std::uint32_t centre_x = image.width / 2;
        const std::uint32_t centre_y = image.height / 2;
        c.check(background - darkest > 30 && brightest - background > 15 &&
                    std::abs(sum_at(image, centre_x, centre_y) - sum_at(clear, centre_x, centre_y)) <= 3,
                what);
    };

    const bool readable = renderer.swapchain().readable();
    if (!readable) {
        kiln::log::warn("Self test: the swapchain can't be read back here; HUD pixels aren't checked");
    }
    const std::optional<kiln::CapturedImage> clear_image = readable ? capture_frame(false) : std::nullopt;
    const std::optional<kiln::CapturedImage> hud_image = readable ? capture_frame(true) : std::nullopt;
    if (readable) {
        c.check(clear_image.has_value() && hud_image.has_value(), "clean and HUD frames captured");
        if (clear_image && hud_image) {
            check_hud_pixels(*hud_image, *clear_image, "HUD dark panel and text draw top-left, screen centre clear");
        }
        const auto without_hud = capture_frame(true, kiln::CaptureStage::BeforeOverlays);
        c.check(clear_image && without_hud && without_hud->width == clear_image->width &&
                    std::ranges::equal(without_hud->pixels, clear_image->pixels,
                                       [](std::byte a, std::byte b) {
                                           return std::abs(std::to_integer<int>(a) - std::to_integer<int>(b)) <= 1;
                                       }),
                "a capture before the overlays has none of the HUD drawn that frame");
    }

    renderer.request_swapchain_rebuild();
    const auto draw_frames = [&](bool with_hud, int frames) {
        int completed = 0;
        for (int attempt = 0; attempt < 64 && completed < frames; ++attempt) {
            if (draw_frame(with_hud)) {
                ++completed;
            } else if (renderer.failed()) {
                return false;
            }
        }
        return completed == frames && !renderer.failed();
    };
    c.check(draw_frames(true, 1) && draw_frames(false, 1), "HUD frames draw after a swapchain rebuild");
    if (readable) {
        const std::optional<kiln::CapturedImage> rebuilt_image = capture_frame(true);
        if (clear_image && rebuilt_image) {
            check_hud_pixels(*rebuilt_image, *clear_image, "HUD still draws after a swapchain rebuild");
        } else {
            c.check(false, "HUD frame captured after a swapchain rebuild");
        }
        // Finished: the card in the middle of the screen (its dark panel over the centre) instead of the top-left
        // panel, whose corner stays clear.
        run.finish();
        const std::optional<kiln::CapturedImage> finish_image = capture_frame(true);
        if (clear_image && finish_image && finish_image->width == clear_image->width &&
            finish_image->height == clear_image->height) {
            const std::uint32_t corner_x = std::min(finish_image->width - 1, 60u);
            const std::uint32_t corner_y = std::min(finish_image->height - 1, 40u);
            const std::uint32_t centre_x = finish_image->width / 2;
            const std::uint32_t centre_y = finish_image->height / 2;
            // The darkest pixel round the centre: the panel between glyphs (a glyph may cover the centre itself).
            int darkest = 100000;
            for (std::uint32_t y = centre_y - std::min(centre_y, 10u); y < std::min(finish_image->height, centre_y + 10);
                 ++y) {
                for (std::uint32_t x = centre_x - std::min(centre_x, 40u);
                     x < std::min(finish_image->width, centre_x + 40); ++x) {
                    darkest = std::min(darkest, sum_at(*finish_image, x, y));
                }
            }
            c.check(sum_at(*clear_image, centre_x, centre_y) - darkest > 30 &&
                        std::abs(sum_at(*finish_image, corner_x, corner_y) -
                                 sum_at(*clear_image, corner_x, corner_y)) <= 3,
                    "finish card draws in the screen centre, the top-left panel gone");
        } else {
            c.check(false, "finish card frame captured at the clean frame's size");
        }
    }

    active = nullptr;
    f.ui.reset();
    c.check(draw_frames(false, 1), "the renderer goes on after the UI is destroyed");
}

} // namespace

void ui_tests(kiln::GpuContext& gpu, kiln::Window& window, Checker& c)
{
    if (auto f = create_ui(gpu, window, c)) {
        test_ui_text(c, *f);
        test_menu(c, *f->ui);
        test_hud_pixels(c, window, *f);
    }
}

} // namespace taw::tests
