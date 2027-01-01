#include "taw_game.hpp"

#include "bumper.hpp"
#include "course_files.hpp"

#include "icons.hpp"

#include "hud.hpp"
#include "level.hpp"
#include "marble.hpp"
#include "marble_look.hpp"
#include "play_camera.hpp"
#include "shots.hpp"
#include "sounds.hpp"
#include "wood.hpp"

#include <kiln/core/assert.hpp>
#include <kiln/core/file.hpp>
#include <kiln/core/log.hpp>
#include <kiln/platform/image.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/platform/window.hpp>
#include <kiln/procgen/mesh_merge.hpp>
#include <kiln/procgen/icosphere.hpp>
#include <kiln/procgen/rounded_prism.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/scene_draws.hpp>
#include <kiln/render/upload.hpp>

#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <memory_resource>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace taw {
namespace {

// The follow camera (HANDBOOK A-050): behind and above the marble, along the level's camera_yaw unless the player turns
// it (camera_turn.hpp). The place is in play_camera.hpp: ~6.0 m up, ~7.2 m behind in world space. The focus trails the
// marble by 2 v / stiffness: 1.4 m at 7 m/s horizontally; vertically it follows slopes and hops more slowly, so they
// don't bob the view.
// A saved course's picture: the shipped ones' size, taken this many frames after loading, when the temporal antialiasing
// and the reflection probe have settled and the marble has hardly moved.
constexpr std::uint32_t kCoursePictureWidth = 1024;
constexpr std::uint32_t kCoursePictureHeight = 576;
constexpr std::uint32_t kCourseShotFrames = 30;
constexpr float kCameraHorizontalStiffness = 10.0f;  // 1/s
constexpr float kCameraVerticalStiffness = 4.0f;     // 1/s
// Framing from the marble's velocity (HANDBOOK A-052, G-024, G-025): while it rolls towards the camera, the view looks
// down more steeply from a little further back, eased in slowly, and aims 0.15 s ahead of it, cancelling most of the
// focus spring's 0.2 s lag so the marble sits higher on screen with the track behind it in view. Rolling forward
// there is no look-ahead, so the camera behaves as before (a hard stop against a block eases in, peaking near
// 22 m/s² at 6 m/s). A smoothed velocity drives it all, so a bounce off a block doesn't flip the view.
constexpr float kCameraLeadTime = 0.15f;                    // s
constexpr float kCameraMaxLead = 1.0f;                      // m
constexpr float kCameraVelocitySmoothing = 4.0f;            // 1/s
constexpr float kCameraBackSpeed = 1.5f;                    // m/s towards the camera for the full backing-up framing
constexpr float kCameraBackStiffness = 2.0f;                // 1/s
// Fixed in the world: high, behind the camera and to its right, so the faces turning towards the camera are lit.
// Color = irradiance on a surface facing the sun.
constexpr kiln::SunLight kSun{.direction = {0.5f, 0.6f, 0.6f}, .color = glm::vec3{1.0f, 0.9f, 0.75f} * 3.75f};
// The glass marble (HANDBOOK G-007): a unit icosphere scaled to the radius; glass.frag intersects the exact sphere, so
// the mesh only needs to cover it (inscribed, 20480 triangles keep the facets inside the silhouette's pixel).
constexpr std::uint32_t kMarbleSubdivisions = 5;
// The marble's shadow (SunOccluder): extra softness of its edges, as a fraction of the radius: none, so its outline is
// as sharp as the shadow map's shadows near it (the sun disc's blur, ~2.6 cm against PCF's ~2.4).
constexpr float kMarbleShadowSoftness = 0.0f;

// The lighting test scene (--test-scene; tests and debugging), one 24 x 26 m floor to roll around on. From the marble's
// start away from the camera: brushed steel pegs from thin to thick, a staggered peg field between three blocks (left,
// one per wood) and a ramp (right), then two rows of spheres, dielectric in front and metal behind, roughness rising
// from 0 (left) to 1 (right).
constexpr std::uint32_t kSphereSubdivisions = 4; // 5120 triangles: smooth silhouettes at this distance
constexpr int kSpheresPerRow = 8;
constexpr float kSphereRadius = 0.6f;
constexpr float kSphereSpacing = 2.4f; // between centres in a row: the marble fits through
constexpr float kFloorTop = -0.9f;
constexpr glm::vec3 kFloorHalfExtents{12.0f, 0.1f, 13.0f}; // z from -21 to 5
constexpr glm::vec3 kFloorCentre{0.0f, kFloorTop - kFloorHalfExtents.y, -8.0f};
// The floor is laid from varnished maple planks running along Z, in rows of kPlanksPerRow planks end to end; their
// bevels meet in shallow grooves that catch the light. Like real flooring, the end joints are staggered: each row is
// shifted by a multiple of a third of a plank, so its first and last planks are cut to one or two thirds. Three
// meshes (one, two and three thirds long) cover every piece; each draw gets its own wood seed.
constexpr int kPlankRows = 40;
constexpr int kPlanksPerRow = 8;
constexpr float kPlankHalfWidth = kFloorHalfExtents.x / kPlankRows;      // 0.6 m wide
constexpr float kPlankLength = 2.0f * kFloorHalfExtents.z / kPlanksPerRow; // 3.25 m long
constexpr std::array<int, 3> kRowShiftThirds{0, 2, 1}; // repeating, so neighbouring rows never share a joint
constexpr float kBevelRadius = 0.015f;
// The blocks: grain along X, so their sides facing the marble's start show end grain.
constexpr glm::vec3 kBlockHalfExtents{0.8f, 0.5f, 0.8f};
struct TestBlock {
    WoodSpecies species = WoodSpecies::Walnut;
    glm::vec3 centre{0.0f};
};
constexpr std::array kTestBlocks{
    TestBlock{.species = WoodSpecies::Walnut, .centre = {-8.0f, kFloorTop + kBlockHalfExtents.y, -4.0f}},
    TestBlock{.species = WoodSpecies::Cherry, .centre = {-8.0f, kFloorTop + kBlockHalfExtents.y, -7.5f}},
    TestBlock{.species = WoodSpecies::Maple, .centre = {-8.0f, kFloorTop + kBlockHalfExtents.y, -11.0f}},
};
// The maple ramp, rising away from the camera.
constexpr kiln::procgen::RampDesc kRamp{.width = 2.0f, .length = 4.0f, .rise = 1.0f, .low_height = 0.1f,
                                        .radius = kBevelRadius};
constexpr glm::vec3 kRampCentre{8.0f, kFloorTop + ((kRamp.low_height + kRamp.rise) * 0.5f), -7.5f};
// The pegs (bottom centres, on the planks): every size in a row, then the field, spaced for the marble to roll through.
constexpr std::array kTestPegs{
    Peg{.position = {-5.0f, kFloorTop, -3.5f}, .radius = 0.1f, .height = 0.6f},
    Peg{.position = {-3.0f, kFloorTop, -3.5f}, .radius = 0.15f, .height = 0.6f},
    Peg{.position = {-1.0f, kFloorTop, -3.5f}, .radius = 0.2f, .height = 0.7f},
    Peg{.position = {1.0f, kFloorTop, -3.5f}, .radius = 0.3f, .height = 0.8f},
    Peg{.position = {3.0f, kFloorTop, -3.5f}, .radius = 0.45f, .height = 1.0f},
    Peg{.position = {5.4f, kFloorTop, -3.5f}, .radius = 0.6f, .height = 1.2f},
    Peg{.position = {-3.0f, kFloorTop, -7.0f}, .radius = 0.2f, .height = 0.7f},
    Peg{.position = {-1.0f, kFloorTop, -7.0f}, .radius = 0.2f, .height = 0.7f},
    Peg{.position = {1.0f, kFloorTop, -7.0f}, .radius = 0.2f, .height = 0.7f},
    Peg{.position = {3.0f, kFloorTop, -7.0f}, .radius = 0.2f, .height = 0.7f},
    Peg{.position = {-2.0f, kFloorTop, -9.0f}, .radius = 0.2f, .height = 0.7f},
    Peg{.position = {0.0f, kFloorTop, -9.0f}, .radius = 0.2f, .height = 0.7f},
    Peg{.position = {2.0f, kFloorTop, -9.0f}, .radius = 0.2f, .height = 0.7f},
    Peg{.position = {-3.0f, kFloorTop, -11.0f}, .radius = 0.2f, .height = 0.7f},
    Peg{.position = {-1.0f, kFloorTop, -11.0f}, .radius = 0.2f, .height = 0.7f},
    Peg{.position = {1.0f, kFloorTop, -11.0f}, .radius = 0.2f, .height = 0.7f},
    Peg{.position = {3.0f, kFloorTop, -11.0f}, .radius = 0.2f, .height = 0.7f},
};
// Pegs: dark brushed steel (brushed_steel.frag), which stands out against the planks and the sky.
constexpr glm::vec3 kPegAlbedo{0.05f, 0.05f, 0.052f};
constexpr float kPegRoughness = 0.27f;
// Wire rails: bright polished steel (polished_metal.frag), its reflectance head on.
constexpr glm::vec3 kWireF0{0.62f, 0.615f, 0.605f};
constexpr float kWireRoughness = 0.07f;
// Bumpers: polished brass (polished_metal.frag), a little softer than the wires so that it reads as yellow, not as sky.
constexpr glm::vec3 kBrassF0{0.86f, 0.52f, 0.14f};
constexpr float kBrassRoughness = 0.13f;
constexpr glm::vec3 kBumperBlackF0{0.035f}; // black enamel
// Stars: polished gold, yellower than the brass.
constexpr glm::vec3 kGoldF0{1.0f, 0.55f, 0.09f};
constexpr float kGoldRoughness = 0.07f;
constexpr float kFoundStarRoughness = 0.2f; // ghost.frag
// The race ghost's blue, deeper and less faded: a star hangs in front of the sky, where the ghost's own would be lost.
constexpr glm::vec3 kFoundStarTint{0.10f, 0.28f, 0.95f};
constexpr float kFoundStarOpacity = 0.58f;
// Around a star all the time, this many a second.
constexpr float kGlitterRate = 26.0f;
constexpr kiln::ParticleEffect kStarGlitter{.count = 1,
                                            .radius = 0.55f,
                                            .speed_min = 0.02f,
                                            .speed_max = 0.15f,
                                            .life_min = 0.5f,
                                            .life_max = 1.1f,
                                            .size_start = 0.035f,
                                            .size_end = 0.02f,
                                            .color_start = {9.0f, 5.5f, 1.2f},
                                            .color_end = {7.0f, 3.2f, 0.4f},
                                            .fade_in = 0.3f,
                                            .gravity = -0.25f};
// When it is taken it dissolves, and doesn't burst: dust and twinkles where it was, drifting up and fading.
constexpr kiln::ParticleEffect kStarDust{.count = 26,
                                         .radius = 0.38f,
                                         .speed_min = 0.02f,
                                         .speed_max = 0.3f,
                                         .life_min = 0.5f,
                                         .life_max = 1.3f,
                                         .size_start = 0.035f,
                                         .size_end = 0.015f,
                                         .scale_min = 0.4f,
                                         .scale_max = 1.5f,
                                         .color_start = {6.0f, 3.6f, 0.8f},
                                         .color_end = {4.5f, 1.9f, 0.25f},
                                         .fade_in = 0.1f,
                                         .gravity = -0.7f,
                                         .drag = 1.2f};
constexpr kiln::ParticleEffect kStarTwinkles{.count = 9,
                                             .radius = 0.42f,
                                             .speed_min = 0.02f,
                                             .speed_max = 0.2f,
                                             .life_min = 0.6f,
                                             .life_max = 1.5f,
                                             .size_start = 0.15f,
                                             .size_end = 0.06f,
                                             .scale_min = 0.5f,
                                             .scale_max = 1.4f,
                                             .color_start = {9.0f, 6.0f, 1.8f},
                                             .color_end = {7.0f, 3.4f, 0.6f},
                                             .fade_in = 0.3f,
                                             .gravity = -0.5f,
                                             .drag = 1.2f,
                                             .twinkle = 1.0f};
// The same off a star found before: in the ghost's blue, and fainter.
constexpr kiln::ParticleEffect as_ghost(kiln::ParticleEffect effect) noexcept
{
    effect.color_start = {1.2f, 2.1f, 3.5f};
    effect.color_end = {0.5f, 1.0f, 2.0f};
    return effect;
}
// Where the marble hits a bumper.
constexpr kiln::ParticleEffect kBumperSparks{.count = 28,
                                             .speed_min = 0.5f,
                                             .speed_max = 3.0f,
                                             .life_min = 0.15f,
                                             .life_max = 0.45f,
                                             .size_start = 0.025f,
                                             .size_end = 0.01f,
                                             .color_start = {14.0f, 9.0f, 4.0f},
                                             .color_end = {9.0f, 2.5f, 0.4f},
                                             .gravity = 9.8f,
                                             .stretch = 0.035f};
// The pickup's cue is the checkpoint's chime, higher, until it has a clip of its own.
constexpr float kPickupCueRate = 1.5f;
constexpr glm::vec3 kLampRed{0.80f, 0.003f, 0.002f};
constexpr float kLampFlare = 5.0f; // times its usual light, when hit
// Its ring shoots out this far, this fast, and springs back slowly: only drawn, and slower than the kick, so it never cuts into
// the marble it throws.
constexpr float kBumperPush = 0.1f;          // m
constexpr float kBumperPushSeconds = 0.025f; // out
// The shadow map also covers this much around the level's bounds, so a marble on an edge still casts its shadow.
constexpr float kShadowMargin = 1.0f;
// Around the marble the shadows come from a view of their own (kiln::NearShadow), 1 cm a texel on every course; the
// whole course's map has texels of 2.5 to 6.5 cm.
constexpr float kNearShadowRadius = 10.0f;
// The sun's shadow map covers the test floor and everything on it: the floor's half diagonal is 17.7 m.
constexpr kiln::ShadowBounds kTestShadowBounds{.centre = {kFloorCentre.x, kFloorTop, kFloorCentre.z}, .radius = 18.0f};
// The test scene's reflection-probe parallax box (PLAN 10.2g), like its shadow bounds a constant: the floor
// (x ±12, z -21 to 5, top -0.9, bottom -1.1) and everything on it (tops at 0.3 at most) inside it.
constexpr glm::vec3 kTestProbeBoxCentre{0.0f, -0.4f, kFloorCentre.z};
constexpr glm::vec3 kTestProbeBoxHalfExtents{kFloorHalfExtents.x, 0.7f, kFloorHalfExtents.z};
// The physics step time is logged this often (5 s at 240 Hz).
constexpr std::uint32_t kStepReportTicks = 1200;
struct SphereRow {
    float z;
    glm::vec3 albedo; // linear
    float metallic;
};
constexpr std::array kSphereRows{
    SphereRow{.z = -15.0f, .albedo = {0.02f, 0.10f, 0.50f}, .metallic = 0.0f}, // blue plastic (sRGB ~0.15, 0.35, 0.75)
    SphereRow{.z = -18.5f, .albedo = {1.00f, 0.71f, 0.29f}, .metallic = 1.0f}, // gold (linear F0)
};

// The follow camera for a level with heading `yaw`: the focus stays above `floor`, so a fall is watched from above.
kiln::FollowCamera follow_camera(float yaw, float floor)
{
    return kiln::FollowCamera{{.yaw = yaw,
                               .pitch = kCameraPitch,
                               .offset = kCameraOffset,
                               .horizontal_stiffness = kCameraHorizontalStiffness,
                               .vertical_stiffness = kCameraVerticalStiffness,
                               .floor = floor,
                               .lead_time = kCameraLeadTime,
                               .max_lead = kCameraMaxLead,
                               .back_speed = kCameraBackSpeed,
                               .back_pitch = kCameraBackPitch,
                               .back_offset = kCameraBackOffset,
                               .back_stiffness = kCameraBackStiffness,
                               .velocity_smoothing = kCameraVelocitySmoothing}};
}

} // namespace

TawGame::TawGame(kiln::Renderer& renderer, kiln::Window& window, GameOptions options)
    : renderer_{renderer}, window_{window}, options_{std::move(options)}, marble_seed_{options_.marble_seed.value_or(1U) & kMaxMarbleSeed}
{
    // The menu's Controls screen lists these by hand (Menu::draw_controls()), and so does README: change them together.
    actions_.bind(Action::RollForward, kiln::Key::W);
    actions_.bind(Action::RollBack, kiln::Key::S);
    actions_.bind(Action::RollLeft, kiln::Key::A);
    actions_.bind(Action::RollRight, kiln::Key::D);
    actions_.bind(Action::Jump, kiln::Key::Space);
    actions_.bind(Action::Reset, kiln::Key::R);
    actions_.bind(Action::NewCourse, kiln::Key::N);
    actions_.bind(Action::TurnLeft, kiln::Key::Left);
    actions_.bind(Action::TurnRight, kiln::Key::Right);
    actions_.bind(Action::LookUp, kiln::Key::Up);
    actions_.bind(Action::LookDown, kiln::Key::Down);
    actions_.bind(Action::Recentre, kiln::Key::C);
    actions_.bind(Action::ToggleFly, kiln::Key::F);
    actions_.bind(Action::FlyForward, kiln::Key::W);
    actions_.bind(Action::FlyBack, kiln::Key::S);
    actions_.bind(Action::FlyLeft, kiln::Key::A);
    actions_.bind(Action::FlyRight, kiln::Key::D);
    actions_.bind(Action::FlyDown, kiln::Key::Q);
    actions_.bind(Action::FlyUp, kiln::Key::E);
    actions_.bind(Action::FlyTurnLeft, kiln::Key::Left);
    actions_.bind(Action::FlyTurnRight, kiln::Key::Right);
    actions_.bind(Action::FlyLookUp, kiln::Key::Up);
    actions_.bind(Action::FlyLookDown, kiln::Key::Down);
    actions_.bind(Action::FlyFast, kiln::Key::LeftShift);
    actions_.bind(Action::FlyFast, kiln::Key::RightShift);
    actions_.bind(Action::ToggleFullscreen, kiln::Key::F11);
    actions_.bind(Action::Screenshot, kiln::Key::F12);
    actions_.bind(Action::ToggleDebug, kiln::Key::F1);
    actions_.bind(Action::Menu, kiln::Key::Escape);
    actions_.bind(Action::MenuBack, kiln::Key::Escape); // read first while the menu is open
    actions_.bind(Action::MenuUp, kiln::Key::Up);
    actions_.bind(Action::MenuDown, kiln::Key::Down);
    actions_.bind(Action::MenuPreviousTab, kiln::Key::Left);
    actions_.bind(Action::MenuNextTab, kiln::Key::Right);
    actions_.bind(Action::MenuNextTab, kiln::Key::Tab);
    actions_.bind(Action::MenuDelete, kiln::Key::Delete);
    actions_.bind(Action::Confirm, kiln::Key::Return);
    // The controller (PLAN 14): the left stick rolls and the right one turns the camera too, read in tick().
    actions_.bind(Action::Recentre, kiln::PadButton::RightStick);
    actions_.bind(Action::RollForward, kiln::PadButton::DpadUp);
    actions_.bind(Action::RollBack, kiln::PadButton::DpadDown);
    actions_.bind(Action::RollLeft, kiln::PadButton::DpadLeft);
    actions_.bind(Action::RollRight, kiln::PadButton::DpadRight);
    actions_.bind(Action::FlyTurnLeft, kiln::PadButton::DpadLeft);
    actions_.bind(Action::FlyTurnRight, kiln::PadButton::DpadRight);
    actions_.bind(Action::FlyLookUp, kiln::PadButton::DpadUp);
    actions_.bind(Action::FlyLookDown, kiln::PadButton::DpadDown);
    actions_.bind(Action::Reset, kiln::PadButton::North);
    actions_.bind(Action::NewCourse, kiln::PadButton::Back); // out of the way: it ends the run
    actions_.bind(Action::Menu, kiln::PadButton::Start);
    actions_.bind(Action::MenuUp, kiln::PadButton::DpadUp);
    actions_.bind(Action::MenuUp, kiln::PadButton::StickUp);
    actions_.bind(Action::MenuDown, kiln::PadButton::DpadDown);
    actions_.bind(Action::MenuDown, kiln::PadButton::StickDown);
    actions_.bind(Action::MenuLeft, kiln::PadButton::StickLeft);
    actions_.bind(Action::MenuRight, kiln::PadButton::StickRight);
    // Not the stick: a slanted push down the list would change tabs.
    actions_.bind(Action::MenuPreviousTab, kiln::PadButton::DpadLeft);
    actions_.bind(Action::MenuPreviousTab, kiln::PadButton::LeftShoulder);
    actions_.bind(Action::MenuNextTab, kiln::PadButton::DpadRight);
    actions_.bind(Action::MenuNextTab, kiln::PadButton::RightShoulder);
    actions_.bind(Action::MenuDelete, kiln::PadButton::West);
    actions_.bind(Action::MenuBack, kiln::PadButton::East);
    actions_.bind(Action::Confirm, kiln::PadButton::South);
    actions_.bind(Action::Jump, kiln::PadButton::South); // Confirm only counts in the menu and after the finish

    marble_ = scene_.create(kiln::Transform{.position = spawn_position_, .scale = glm::vec3{kMarbleRadius}});
}

std::expected<void, std::string> TawGame::load()
{
    load_progress();
    // View runs keep their one look, so their pictures compare across machines whatever was picked there.
    if (!options_.marble_seed && !options_.benchmark && !options_.screenshots) {
        marble_seed_ = kNamedMarbleFirst + static_cast<std::uint32_t>(settings_.marble);
    }
    auto world = kiln::physics::World::create();
    if (!world) {
        return std::unexpected("physics: " + world.error());
    }
    physics_ = std::move(*world);

    kiln::UploadBatch upload{renderer_.gpu()};
    auto marble = renderer_.meshes().add(upload, kiln::procgen::icosphere(kMarbleSubdivisions));
    if (!marble) {
        return std::unexpected("marble mesh: " + marble.error());
    }
    auto glass = renderer_.add_material(
        {.fragment_shader = "glass.frag",
         .debug_name = "glass",
         .pass = kiln::MaterialPass::Transparent,
         .sun_transmittance_shader = "glass_shadow.frag"});
    if (!glass) {
        return std::unexpected("glass material: " + glass.error());
    }
    auto wood = renderer_.add_material({.fragment_shader = "wood.frag", .debug_name = "wood"});
    if (!wood) {
        return std::unexpected("wood material: " + wood.error());
    }
    auto brushed_steel = renderer_.add_material({.fragment_shader = "brushed_steel.frag", .debug_name = "brushed steel"});
    if (!brushed_steel) {
        return std::unexpected("brushed steel material: " + brushed_steel.error());
    }
    auto polished_metal = renderer_.add_material({.fragment_shader = "polished_metal.frag", .debug_name = "polished metal"});
    if (!polished_metal) {
        return std::unexpected("polished metal material: " + polished_metal.error());
    }
    auto enamel = renderer_.add_material({.fragment_shader = "enamel.frag", .debug_name = "enamel"});
    if (!enamel) {
        return std::unexpected("enamel material: " + enamel.error());
    }
    auto ghost = renderer_.add_material(
        {.fragment_shader = "ghost.frag", .debug_name = "ghost", .pass = kiln::MaterialPass::Transparent});
    if (!ghost) {
        return std::unexpected("ghost material: " + ghost.error());
    }
    auto lamp = renderer_.add_material({.fragment_shader = "lamp.frag", .debug_name = "lamp"});
    if (!lamp) {
        return std::unexpected("lamp material: " + lamp.error());
    }
    auto line = renderer_.add_material({.fragment_shader = "line.frag", .debug_name = "line"});
    if (!line) {
        return std::unexpected("line material: " + line.error());
    }
    const Materials materials{.wood = *wood, .brushed_steel = *brushed_steel, .polished_metal = *polished_metal, .lamp = *lamp,
                              .enamel = *enamel,
                              .ghost = *ghost,
                              .line = *line};
    materials_ = materials; // course switching rebuilds scenes with these (PLAN 10.3d)
    // Glass casts no shadow map shadow: it shades the sun as a SunOccluder (render()).
    // Dynamic: it moves, so TAA reprojects it by its own motion (PLAN 10.2k slice 3).
    marble_renderer_ =
        kiln::MeshRenderer{.mesh = *marble, .material = *glass, .casts_shadow = false, .dynamic = true};
    apply_marble_seed();

    if (auto scene = options_.test_scene ? load_test_scene(upload, materials) : load_level_scene(upload, materials);
        !scene) {
        return scene;
    }
    motion_history_.resize(scene_.mesh_renderers().size()); // every renderer exists now
    reset_collapse();
    auto uploaded = upload.submit();
    if (!uploaded) {
        return std::unexpected("mesh upload: " + uploaded.error());
    }
    kiln::log::info("Meshes: marble ({} vertices, {} triangles); {} bytes uploaded in {:.2f} ms", marble->vertex_count,
                    marble->index_count / 3, uploaded->bytes,
                    std::chrono::duration<double, std::milli>{uploaded->duration}.count());
    // The marble entity exists from the constructor; place it now that the spawn point is known.
    auto body = add_marble(physics(), spawn_position_);
    if (!body) {
        return std::unexpected("marble body: " + body.error());
    }
    marble_body_ = *body;
    marble_mass_ = physics().mass(marble_body_);
    scene_.teleport(marble_, kiln::Transform{.position = spawn_position_, .scale = glm::vec3{kMarbleRadius}});
    last_marble_centre_ = spawn_position_; // the first tick is swept from the start (review of PR #116)
    follow_camera_.place(spawn_position_);
    probe_anchor_.place(spawn_position_, follow_camera_.settings().yaw);
    probe_force_capture_ = true; // level load: the first rendered frame captures
    taa_reset_ = true;
    kiln::log::info("Marble: {:.0f} kg of glass, radius {} m", marble_mass_, kMarbleRadius);
    if (options_.benchmark || options_.screenshots) {
        if (auto started = start_view_run(); !started) {
            return std::unexpected(std::move(started.error()));
        }
    }
    update_title();
    load_audio();
    if (auto ui = load_ui(); !ui) {
        return ui;
    }
    camera_defaults_ = follow_camera_.settings();
    // A debug tool mustn't keep the game from starting: without it, F1 does nothing.
    if (auto ui = kiln::DebugUi::create(window_, renderer_, kiln::Key::F1); ui) {
        debug_ui_ = std::move(*ui);
        debug_ui_->set_open(options_.debug_menu && !options_.benchmark && !options_.screenshots);
    } else {
        kiln::log::warn("{}; running without the debug panel", ui.error());
    }
    load_menu_courses();
    return {};
}

std::expected<void, std::string> TawGame::load_ui()
{
    auto base = kiln::base_path();
    if (!base) {
        return std::unexpected("UI font: " + base.error());
    }
    auto font = kiln::read_file(*base / "fonts" / kHudFontFile, std::size_t{1} << 24);
    if (!font) {
        return std::unexpected("UI font: " + font.error());
    }
    auto heading_font = kiln::read_file(*base / "fonts" / kHudHeadingFontFile, std::size_t{1} << 24);
    if (!heading_font) {
        return std::unexpected("UI font: " + heading_font.error());
    }
    const auto icons = load_icons(*base / "icons");
    if (!icons) {
        return std::unexpected(icons.error());
    }
    const auto pictures = load_course_pictures(*base / "courses");
    if (!pictures) {
        return std::unexpected(pictures.error());
    }
    auto ui = kiln::Ui::create(renderer_, {.text = *font, .heading = *heading_font},
                               {.icons = *icons, .pictures = *pictures});
    if (!ui) {
        return std::unexpected(ui.error());
    }
    ui_ = std::move(*ui);
    if (options_.ui_preview == UiPreview::MenuSaved) { // its sample course borrows a shipped one's
        if (auto set = ui_->set_extra_picture(pictures->back()); !set) {
            return set;
        }
    }
    hud_visible_ = !(options_.benchmark || options_.screenshots);
    return {};
}

void TawGame::load_audio()
{
    auto device = kiln::AudioDevice::open();
    if (!device) {
        kiln::log::warn("{}; running without sound", device.error());
        return;
    }
    auto base = kiln::base_path();
    if (!base) {
        kiln::log::warn("{}; running without sound", base.error());
        return;
    }
    auto clip = kiln::Sound::load_wav(*base / "audio" / kRollingSoundFile);
    if (!clip) {
        kiln::log::warn("{}; running without sound", clip.error());
        return;
    }
    // The clip's loudest grains are part of the sound: at 12× RMS the soft clip touches at most 0.02% of its
    // samples (measured on the clips tried), so the grain passes essentially untouched.
    kiln::LoopVoice& rolling = device->add_loop(kiln::prepare_loop(*clip, {.rms = 0.08f, .peak_limit = 12.0f}));
    kiln::LoopVoice* rolling_steel = nullptr;
    if (auto steel = kiln::Sound::load_wav(*base / "audio" / kRollingSteelSoundFile)) {
        rolling_steel = &device->add_loop(kiln::prepare_loop(*steel, {.rms = 0.08f, .peak_limit = 12.0f}));
    } else {
        kiln::log::warn("{}; playing without it", steel.error());
    }
    // One clip on several voices, spread over its length so they never sound as one.
    const auto load_spread = [&](std::string_view file, float seam, std::span<kiln::LoopVoice*> voices) {
        const auto sound = kiln::Sound::load_wav(*base / "audio" / file);
        if (!sound) {
            kiln::log::warn("{}; playing without it", sound.error());
            return;
        }
        const kiln::Sound loop = kiln::prepare_loop(*sound, {.rms = 0.08f, .peak_limit = 12.0f, .seam_seconds = seam});
        for (std::size_t i = 0; i < voices.size(); ++i) {
            std::vector<float> samples(loop.samples().begin(), loop.samples().end());
            std::ranges::rotate(samples, samples.begin() + static_cast<std::ptrdiff_t>(samples.size() * i / voices.size()));
            voices[i] = &device->add_loop(kiln::Sound::from_samples(std::move(samples)));
        }
    };
    std::array<kiln::LoopVoice*, kWindLayers.size()> wind{};
    load_spread(kWindSoundFile, kWindSeam, wind);
    std::array<kiln::LoopVoice*, kSpinnerVoices> spinners{};
    load_spread(kSpinnerSoundFile, 0.2f, spinners);
    std::array<kiln::LoopVoice*, kDiskVoices> disks{};
    load_spread(kDiskSoundFile, 0.2f, disks);
    // Without a knock or a cue the rolling still plays.
    // `damping` > 0 damps the clip by that time constant (kiln::damp()); 0 plays it as recorded.
    const auto load_one_shot = [&](std::string_view file, float damping = 0.0f,
                                   kiln::SoundGroup group = kiln::SoundGroup::Main) -> std::optional<kiln::SoundId> {
        auto sound = kiln::Sound::load_wav(*base / "audio" / file);
        if (!sound) {
            kiln::log::warn("{}; playing without it", sound.error());
            return std::nullopt;
        }
        return device->add_sound(damping > 0.0f ? kiln::damp(*sound, damping) : std::move(*sound), group);
    };
    const auto load_takes = [&](std::span<const std::string_view> files, float damping = 0.0f,
                                kiln::SoundGroup group = kiln::SoundGroup::Main) {
        std::vector<kiln::SoundId> takes;
        for (const std::string_view file : files) {
            if (const std::optional<kiln::SoundId> take = load_one_shot(file, damping, group)) {
                takes.push_back(*take);
            }
        }
        return takes;
    };
    std::vector<kiln::SoundId> impact_block = load_takes(kImpactBlockSoundFiles, kImpactWalnutDamping);
    std::vector<kiln::SoundId> impact_steel = load_takes(kImpactSteelSoundFiles, kImpactSteelDamping);
    std::vector<kiln::SoundId> impact_floor = load_takes(kImpactFloorSoundFiles);
    std::vector<kiln::SoundId> impact_brass = load_takes(kImpactBrassSoundFiles);
    std::vector<kiln::SoundId> impact_beam = load_takes(kImpactBeamSoundFiles);
    std::vector<kiln::SoundId> impact_plate = load_takes(kImpactPlateSoundFiles);
    std::vector<kiln::SoundId> impact_wire = load_takes(kImpactWireSoundFiles);
    std::vector<kiln::SoundId> block = load_takes(kBlockSoundFiles, 0.0f, kiln::SoundGroup::Ambient);
    // Ambient, so that however much falls, the marble's own knocks are heard.
    std::vector<kiln::SoundId> collapse = load_takes(kCollapseSoundFiles, 0.0f, kiln::SoundGroup::Ambient);
    std::vector<kiln::SoundId> collapse_steel = load_takes(kCollapseSteelSoundFiles, 0.0f, kiln::SoundGroup::Ambient);
    std::vector<kiln::SoundId> creaks = load_takes(kCreakSoundFiles, 0.0f, kiln::SoundGroup::Ambient);
    const std::optional<kiln::SoundId> short_deck = load_one_shot(kShortDeckSoundFile, 0.0f, kiln::SoundGroup::Ambient);
    const std::optional<kiln::SoundId> long_deck = load_one_shot(kLongDeckSoundFile, 0.0f, kiln::SoundGroup::Ambient);
    const std::optional<kiln::SoundId> checkpoint = load_one_shot(kCheckpointSoundFile);
    const std::optional<kiln::SoundId> finish = load_one_shot(kFinishSoundFile);
    if (auto started = device->start(); !started) {
        kiln::log::warn("{}; running without sound", started.error());
        return;
    }
    kiln::log::info("Audio: '{}' backend, rolling loop {:.2f} s, knock takes: {} block, {} steel, {} floor",
                    device->driver(), static_cast<double>(clip->samples().size()) / kiln::kAudioSampleRate,
                    impact_block.size(), impact_steel.size(), impact_floor.size());
    audio_ = std::move(*device);
    rolling_sound_ = &rolling;
    rolling_steel_sound_ = rolling_steel;
    wind_sounds_ = wind;
    spinner_sounds_ = spinners;
    disk_sounds_ = disks;
    impact_block_sounds_.sounds = std::move(impact_block);
    impact_steel_sounds_.sounds = std::move(impact_steel);
    impact_floor_sounds_.sounds = std::move(impact_floor);
    impact_brass_sounds_.sounds = std::move(impact_brass);
    impact_beam_sounds_.sounds = std::move(impact_beam);
    impact_plate_sounds_.sounds = std::move(impact_plate);
    impact_wire_sounds_.sounds = std::move(impact_wire);
    block_sounds_.sounds = std::move(block);
    creak_sounds_.sounds = std::move(creaks);
    creaks_ = static_cast<std::uint32_t>(std::chrono::system_clock::now().time_since_epoch().count()); // not the same ones every time the game starts
    creak_wait_ = creak(creaks_).wait;
    collapse_sounds_.sounds = std::move(collapse);
    collapse_steel_sounds_.sounds = std::move(collapse_steel);
    short_deck_sound_ = short_deck;
    long_deck_sound_ = long_deck;
    checkpoint_sound_ = checkpoint;
    finish_sound_ = finish;
}

void TawGame::play_cue(std::optional<kiln::SoundId> cue, float gain, float rate) noexcept
{
    if (cue && audio_) {
        audio_->play(*cue, gain, rate); // a full queue drops it
    }
}

std::optional<kiln::SoundId> TawGame::KnockTakes::next() noexcept
{
    if (sounds.empty()) {
        return std::nullopt;
    }
    last = next_take(knocks++, last, static_cast<std::uint32_t>(sounds.size()));
    return sounds[last];
}

void TawGame::update_impact(const glm::vec3& velocity_before, bool kicked, float dt)
{
    // The surface picks the threshold (sounds.hpp) as well as the clip, so it is decided before the detector runs.
    const glm::vec3 position = physics().position(marble_body_);
    walnut_.resize(walnut_blocks_); // the spinners' and gates' steel, where it is now
    for (const ActiveSpinner& s : spinners_) {
        const glm::vec3 pivot = physics().position(s.body);
        const glm::quat turn = physics().rotation(s.body);
        for (const CollisionShape& shape : s.shapes) {
            if (shape.kind == CollisionShape::Kind::Box) {
                walnut_.push_back(walnut_box(shape, pivot, turn));
                walnut_.back().steel = true;
            }
        }
    }
    for (const ActiveMover& m : movers_) {
        if (is_gate(m.mover)) {
            walnut_.push_back(walnut_box(m.shape, physics().position(m.body), physics().rotation(m.body)));
            walnut_.back().steel = true;
        }
    }
    const glm::vec3 after = physics().linear_velocity(marble_body_);
    const glm::vec3 gravity = kiln::physics::WorldConfig{}.gravity;
    const glm::vec3 impulse = after - velocity_before - (gravity * dt);
    ImpactHit hit = impact_surface(position, kMarbleRadius, impulse, pegs_, walnut_);
    // Between the wires, or against a rail from outside. A gentler push is neither heard nor felt.
    const auto struck_wire = [&] {
        return glm::length(impulse) >= kRumbleSteelMinDelta &&
               hits_wire(wires_, position, impulse, kPegContactSlack, kImpactFacing);
    };
    if (hit.surface == ImpactSurface::Floor && (on_wires(wires_, position) || struck_wire())) {
        hit = {.surface = ImpactSurface::Wire};
    }
    const auto on_disk = [&](const ActiveSpinner& s) {
        return s.spinner.arms == 0 && hits_disk(position - s.spinner.position, s.spinner.length, impulse);
    };
    if (hit.surface == ImpactSurface::Floor && std::ranges::any_of(spinners_, on_disk)) {
        hit = {.surface = ImpactSurface::Plate};
    }
    if (kicked) {
        hit = {.surface = ImpactSurface::Brass};
        impact_detector_.rearm();
        rumble_detector_.rearm();
    }
    const ImpactSurface surface = hit.surface;
    const bool metal = is_metal(surface);
    // Felt from a lower strength than heard (rumble.hpp), so it has a detector of its own.
    const float felt_from = rumble_min_delta(surface, air_time_.seconds());
    if (const auto felt = rumble_detector_.update(velocity_before, after, gravity, dt, felt_from)) {
        rumble_.hit(*felt, felt_from, metal);
    }
    air_time_.update(ground_contact(physics(), marble_body_).has_value(), dt);
    const std::optional<float> delta =
        impact_detector_.update(velocity_before, after, gravity, dt,
                                metal ? kImpactSteelMinDelta : kImpactWoodMinDelta);
    if (!delta) {
        return;
    }
    KnockTakes& takes = surface == ImpactSurface::Steel   ? impact_steel_sounds_
                        : surface == ImpactSurface::Brass ? impact_brass_sounds_
                        : surface == ImpactSurface::Beam  ? impact_beam_sounds_
                        : surface == ImpactSurface::Plate ? impact_plate_sounds_
                        : surface == ImpactSurface::Wire  ? impact_wire_sounds_
                        : surface == ImpactSurface::Floor ? impact_floor_sounds_
                                                          : impact_block_sounds_;
    const std::optional<kiln::SoundId> knock = takes.next().or_else([&] { return impact_block_sounds_.next(); });
    if (knock && audio_) {
        const float gain = surface == ImpactSurface::Brass ? sound_tuning_.brass_knock_gain
                           : metal                         ? sound_tuning_.steel_knock_gain
                                                           : sound_tuning_.wood_knock_gain;
        audio_->play(*knock, impact_gain(*delta) * gain,
                     knock_rate(hit)); // a full queue drops it
    }
}

void TawGame::update_rumble(kiln::Gamepad* gamepad, float dt)
{
    const RumbleLevel rumble = rumble_.update(dt, rumble_tuning_);
    // Felt only on the controller being played with: one lying on the table stays quiet.
    if (gamepad != nullptr) {
        const bool on = pad_used_last_ && settings_.rumble;
        gamepad->set_rumble(on ? rumble.low : 0.0f, on ? rumble.high : 0.0f);
    }
}

void TawGame::update_rolling_sound(float dt)
{
    if (rolling_sound_ == nullptr) {
        return;
    }
    const std::optional<float> tie =
        rolling_steel_sound_ != nullptr ? tie_distance(wires_, physics().position(marble_body_)) : std::nullopt;
    const std::optional<Ground> ground = ground_contact(physics(), marble_body_);
    // Up on one wire it isn't between them, and has nothing straight below it.
    const std::optional<WireTouch> touch = rolling_steel_sound_ != nullptr && (!ground || !tie)
                                               ? wire_touch(wires_, physics().position(marble_body_))
                                               : std::nullopt;
    if (touch) {
        rolling_ = {.motion = rolling_motion(physics().linear_velocity(marble_body_), physics().angular_velocity(marble_body_),
                                             touch->normal, kMarbleRadius),
                    .tie = touch->tie,
                    .air = 0.0f,
                    .angle = rolling_.angle,
                    .heard_turning = rolling_.heard_turning};
    } else if (ground) {
        rolling_ = {.motion = rolling_motion(relative_velocity(physics(), marble_body_, ground),
                                             physics().angular_velocity(marble_body_) - ground->angular_velocity,
                                             ground->normal, kMarbleRadius),
                    .tie = tie,
                    .air = 0.0f,
                    .angle = rolling_.angle,
                    .heard_turning = rolling_.heard_turning};
    } else {
        // What it rolled on last sounds on for a moment, as it did.
        rolling_.air += dt;
        if (rolling_.tie && tie) {
            rolling_.tie = tie;
        }
    }
    rolling_.angle = std::fmod(rolling_.angle + (rolling_.motion.turning / kMarbleRadius * dt), 2.0f * std::numbers::pi_v<float>);
    rolling_.heard_turning += (rolling_.motion.turning - rolling_.heard_turning) * (1.0f - std::exp(-dt / kTurningHeard));
    RollingMotion heard = rolling_.motion;
    heard.turning = rolling_.heard_turning;
    const auto play = [&](kiln::LoopVoice& voice, const RollingSound& sound, const SoundTuning::Rolling& tuning, bool on,
                          float pulse, float swells) {
        const RollingMix mix = rolling_mix(sound, heard, rolling_.air);
        const float swell = pulse * turn_swell(rolling_.angle, tuning.turn_swell * swells);
        voice.set_gain(on ? mix.gain * (tuning.max_gain / sound.max_gain) * swell : 0.0f);
        voice.set_cutoff(mix.cutoff * tuning.brightness * swell);
        voice.set_rate(1.0f + ((mix.rate - 1.0f) * tuning.speeding));
    };
    const bool steel = rolling_.tie.has_value();
    play(*rolling_sound_, kRollingOnWood, sound_tuning_.wood, !steel, 1.0f, 1.0f);
    if (rolling_steel_sound_ != nullptr) {
        const float left = swells_left(heard.travelling);
        play(*rolling_steel_sound_, kRollingOnSteel, sound_tuning_.steel, steel,
             tie_pulse(rolling_.tie.value_or(0.0f), sound_tuning_.rolling_tie_pulse * left), left);
    }
}

void TawGame::update_wind(double dt) noexcept
{
    wind_seconds_ += dt;
    for (std::size_t i = 0; i < wind_sounds_.size(); ++i) {
        if (kiln::LoopVoice* voice = wind_sounds_[i]; voice != nullptr) {
            const WindLayer layer = drifting(kWindLayers[i], wind_seconds_);
            voice->set_gain(window_.minimized() ? 0.0f : sound_tuning_.wind_gain * layer.gain);
            voice->set_cutoff(layer.cutoff);
            voice->set_rate(layer.rate);
        }
    }
}

void TawGame::update_creaks(double dt) noexcept
{
    creak_wait_ -= static_cast<float>(dt);
    if (creak_wait_ > 0.0f || window_.minimized()) {
        return;
    }
    const Creak sound = creak(creaks_++);
    play_cue(creak_sounds_.next(), sound_tuning_.creak_gain * sound.gain, sound.rate);
    creak_wait_ = creak(creaks_).wait;
}

void TawGame::update_turning_sounds(double dt) noexcept
{
    const double now = static_cast<double>(mover_ticks_) * dt;
    const glm::vec3 marble = physics().position(marble_body_);
    std::array<TurningSound, kSpinnerVoices> arms{};
    std::array<TurningSound, kDiskVoices> disks{};
    std::size_t arm = 0;
    std::size_t disk = 0;
    float crowd = 0.0f; // how many are near: together they get a little louder, not many times
    for (std::size_t i = 0; i < spinners_.size(); ++i) {
        const Spinner& spinner = spinners_[i].spinner;
        TurningSound& voice = spinner.arms == 0 ? disks[disk++ % disks.size()] : arms[arm++ % arms.size()];
        const float nearness = turning_nearness(spinner, marble);
        const bool fell = !physics().shape_enabled(spinners_[i].body, 0);
        if (fell || nearness < kPieceInaudible) {
            continue;
        }
        crowd += nearness;
        const TurningSound sound =
            turning_sound(spinner, now, marble, static_cast<std::uint32_t>(i), sound_tuning_.spinner_swell);
        voice = sound.gain > voice.gain ? sound : voice;
    }
    const float share = 1.0f / std::sqrt(std::max(crowd, 1.0f));
    const auto play = [&](std::span<kiln::LoopVoice* const> voices, std::span<const TurningSound> sounds, float gain) {
        for (std::size_t i = 0; i < voices.size(); ++i) {
            if (voices[i] != nullptr) {
                voices[i]->set_gain(gain * share * sounds[i].gain);
                voices[i]->set_rate(sounds[i].rate);
            }
        }
    };
    play(spinner_sounds_, arms, sound_tuning_.spinner_gain);
    play(disk_sounds_, disks, sound_tuning_.disk_gain);
}

void TawGame::update_whooshes(double dt) noexcept
{
    const double now = static_cast<double>(mover_ticks_) * dt;
    const glm::vec3 marble = physics().position(marble_body_);
    const auto near = [&](const ActiveMover& mover) {
        const float value = nearness(distance_to_travel(mover.mover, marble));
        const bool fell = !physics().shape_enabled(mover.body, 0);
        return fell || value < kPieceInaudible ? 0.0f : value;
    };
    float crowd = 0.0f; // as for what turns
    for (const ActiveMover& m : movers_) {
        crowd += near(m);
    }
    const float share = 1.0f / std::sqrt(std::max(crowd, 1.0f));
    for (std::size_t i = 0; i < movers_.size(); ++i) {
        const float loudness = near(movers_[i]) * share;
        const Whoosh sound = whoosh(movers_[i].mover, now, dt, static_cast<std::uint32_t>(i));
        if (!sound.starts || loudness == 0.0f) {
            continue;
        }
        if (sound.kind == MoverKind::Block) {
            play_cue(block_sounds_.next(), sound_tuning_.block_gain * sound.gain * loudness, sound.rate);
        } else {
            play_cue(sound.kind == MoverKind::ShortDeck ? short_deck_sound_ : long_deck_sound_,
                     sound_tuning_.deck_gain * sound.gain * loudness, sound.rate);
        }
    }
}

void TawGame::mute_loops() noexcept
{
    rolling_ = {};
    const auto mute = [](std::span<kiln::LoopVoice* const> voices) {
        for (kiln::LoopVoice* voice : voices) {
            if (voice != nullptr) {
                voice->set_gain(0.0f);
            }
        }
    };
    mute(std::array{rolling_sound_, rolling_steel_sound_});
    mute(spinner_sounds_);
    mute(disk_sounds_);
}

std::expected<void, std::string> TawGame::start_view_run()
{
    if (level_id_.empty()) {
        level_id_ = "test-scene";
    }
    if (const std::optional<ShotRequest>& shot = options_.shot; shot.has_value()) {
        views_ = {View{.name = "shot",
                       .camera = shot->camera,
                       .target = shot->target,
                       .marble = shot->marble.value_or(spawn_position_ - glm::vec3{0.0f, kMarbleRadius, 0.0f})}};
    } else if (!options_.only_view.empty()) {
        const auto view = std::ranges::find(views_, options_.only_view, &View::name);
        if (view == views_.end()) {
            std::string names;
            for (const View& v : views_) {
                names += std::format("{}'{}'", names.empty() ? "" : ", ", v.name);
            }
            return std::unexpected(std::format("--view '{}': the level has no such [[view]] (it has: {})",
                                               options_.only_view, names.empty() ? "none" : names));
        }
        views_ = {*view};
    }
    const std::string_view mode = options_.benchmark ? "--benchmark" : "--screenshots";
    if (views_.empty()) {
        return std::unexpected(std::format("{} needs a level with [[view]]s (e.g. benchmark.toml)", mode));
    }
    // The benchmark measures, then captures each view after its measured hold; --screenshots only captures, after a
    // short hold (no settle period to discard, no stall restarts: nothing is measured).
    BenchmarkTimes times{.capture = true};
    if (options_.screenshots) {
        times = BenchmarkTimes{.settle = 0.0,
                               .hold = options_.shot ? options_.shot->at : 1.0,
                               .max_frame = std::numeric_limits<double>::infinity(),
                               .drain_frames = 0,
                               .capture = true};
    }
    const std::filesystem::path level_dir = options_.shots_root / level_id_;
    if (options_.shot) {
        if (is_link(level_dir)) { // shot.png would be overwritten in its target
            return std::unexpected(std::format("screenshots: '{}' is a link; move it away", kiln::to_utf8(level_dir)));
        }
        std::error_code error;
        std::filesystem::create_directories(level_dir, error);
        if (error) {
            return std::unexpected(std::format("Creating '{}' failed: {}", kiln::to_utf8(level_dir), error.message()));
        }
        remove_one_shot_temporaries(level_dir); // leftovers of an interrupted --screenshot write
        view_shots_dir_ = level_dir;
    } else {
        auto dir = start_view_run_directory(level_dir);
        if (!dir && options_.screenshots) {
            return std::unexpected("screenshots: " + dir.error());
        }
        if (!dir) { // a benchmark times its views whether or not images can be published (PLAN 10.2i)
            kiln::log::warn("Benchmark: screenshots unavailable ({}); timings only", dir.error());
        } else {
            view_shots_dir_ = std::move(*dir);
        }
    }
    benchmark_.emplace(views_.size(), times);
    if (options_.benchmark) {
        kiln::log::info("Benchmark: {} views, {:.0f} s each ({:.0f} s settling){}", views_.size(), times.hold,
                        times.settle,
                        view_shots_dir_.empty()
                            ? std::string{" (no screenshots)"}
                            : std::format(", screenshots to '{}'", kiln::to_utf8(view_shots_dir_)));
    } else {
        kiln::log::info("Screenshots: {} view(s) to '{}'", views_.size(), view_shots_dir_.string());
    }
    return {};
}

std::expected<TawGame::PreparedCourse, std::string> TawGame::prepare_course(const std::filesystem::path& path)
{
    auto level = taw::load_level(path);
    if (!level) {
        return std::unexpected("level: " + level.error());
    }
    LevelGeometry geometry = build_level(level->collapse ? cut_for_collapse(*level) : *level);
    return PreparedCourse{.level = std::move(*level), .geometry = std::move(geometry), .file = path};
}

std::expected<void, std::string> TawGame::build_course_scene(kiln::UploadBatch& upload, PreparedCourse& prepared)
{
    const std::uint32_t wood_material = materials_.wood;
    const std::filesystem::path& path = prepared.file;
    level_file_ = path;
    generated_file_ = is_generated_file_name(kiln::to_utf8(level_file_.filename()));
    generated_version_ = generated_version(path);
    course_shot_.reset(); // the previous course's
    course_shot_wait_ = kCourseShotFrames;
    if (capture_for_ == CaptureFor::Course) {
        capture_for_ = CaptureFor::None;
    }
    level_id_ = shot_directory_name(kiln::to_utf8(path.stem())); // a plain name: never ".." or a separator
    const Level* level = &prepared.level;
    const LevelGeometry& geometry = prepared.geometry;
    // A course index only when the file is the shipped course's own (a custom --level file that merely shares its
    // stem stays unindexed, so picking the shipped course still loads the shipped file).
    course_index_.reset();
    if (auto directory = levels_directory(); directory) {
        std::error_code ignored;
        const auto loaded = std::filesystem::weakly_canonical(prepared.file, ignored);
        for (std::size_t i = 0; i < kCourses.size(); ++i) {
            if (loaded == std::filesystem::weakly_canonical(*directory / kCourses[i].file, ignored)) {
                course_index_ = i;
                break;
            }
        }
    }
    // Records are judged against the revisions read at startup (PLAN 10.9): a course file edited since then may be
    // another layout, so its runs save nothing until a restart reads the new revision (review of PR #121). An unknown
    // startup revision (the file didn't load then) isn't a change: a finish still counts, and Progress sets no best.
    layout_changed_ = course_index_.has_value() && progress_.revision(*course_index_).has_value() &&
                      progress_.revision(*course_index_) != level->revision;
    if (layout_changed_) {
        kiln::log::warn("Course '{}' is revision {} now, {} at startup: restart to save records on it", level_id_,
                        level->revision, progress_.revision(*course_index_).value_or(0));
    }
    auto level_body = add_level_body(physics(), geometry);
    if (!level_body) {
        return std::unexpected("level collision: " + level_body.error());
    }
    collapse_tuning_ = level->collapse ? level->collapse->tuning : CollapseTuning{};
    level_collapse_ = collapse_tuning_;
    const kiln::MeshRenderer wood{.material = wood_material, .params = wood_params(0)};
    const FallTimes* times = nullptr;
    if (level->collapse) {
        times = &fall_times_.emplace(*level, *level->collapse);
        if (auto falling = load_falling_track(upload, geometry.mesh, geometry.groups, shape_bounds(geometry), *times, wood, *level_body);
            !falling) {
            return falling;
        }
        checkpoint_falls_.assign(times->checkpoints().begin(), times->checkpoints().end());
        const glm::vec3 around{1.0f, 0.5f, 1.0f};
        collapse_rests_.push_back({.min = level->start - around, .max = level->start + around});
        for (const CourseLine& checkpoint : level->checkpoints) {
            const auto under = std::ranges::find_if(times->safe(), [&](const Bounds& safe) {
                return glm::all(glm::greaterThanEqual(checkpoint.position, safe.min - 0.1f)) &&
                       glm::all(glm::lessThanEqual(checkpoint.position, safe.max + 0.1f));
            });
            collapse_rests_.push_back(under != times->safe().end()
                                          ? *under
                                          : Bounds{.min = checkpoint.position - around, .max = checkpoint.position + around});
        }
    } else {
        // One entity, one draw: the whole level is one merged mesh in level space.
        auto mesh = renderer_.meshes().add(upload, geometry.mesh);
        if (!mesh) {
            return std::unexpected("level mesh: " + mesh.error());
        }
        kiln::MeshRenderer whole = wood;
        whole.mesh = *mesh;
        scene_.set_mesh_renderer(scene_.create(kiln::Transform{}), whole);
    }
    movers_.reserve(level->movers.size());
    for (std::size_t i = 0; i < level->movers.size(); ++i) {
        const Mover& mover = level->movers[i];
        const MoverGeometry& mover_geometry = geometry.movers[i];
        auto mover_mesh = renderer_.meshes().add(upload, mover_geometry.mesh);
        if (!mover_mesh) {
            return std::unexpected(std::format("mover {} mesh: {}", i, mover_mesh.error()));
        }
        auto body = add_mover_body(physics(), mover, mover_geometry);
        if (!body) {
            return std::unexpected(std::format("mover {} collision: {}", i, body.error()));
        }
        const kiln::Entity mover_entity =
            scene_.create(kiln::Transform{.position = mover.position + mover_offset(mover, 0.0)});
        // Draw seeds after the level's (0), so movers sharing a mesh layout still look different.
        const bool gate = is_gate(mover);
        const kiln::MeshRenderer look{.mesh = *mover_mesh, .material = gate ? materials_.enamel : wood_material,
                                      .params = gate ? glm::vec4{0.0f} : wood_params(static_cast<std::uint32_t>(i) + 1), .dynamic = true};
        scene_.set_mesh_renderer(mover_entity, look);
        if (times != nullptr) {
            const glm::vec3 half{mover.size.x * 0.5f, 0.0f, mover.size.z * 0.5f};
            const glm::vec3 low = mover.position - half - glm::vec3{0.0f, mover.size.y, 0.0f};
            const glm::vec3 high = mover.position + half;
            falling_objects_.push_back({.falls = times->of(glm::min(low, low + mover.travel), glm::max(high, high + mover.travel)),
                                        .entity = mover_entity, .renderer = look, .body = *body, .middle = -0.5f * mover.size.y});
        }
        movers_.push_back({.mover = mover, .entity = mover_entity, .body = *body, .shape = mover_geometry.shape});
        const MoverPeaks peaks = mover_peaks(mover);
        kiln::log::info("  mover {}: travel {:.1f} m, period {:.1f} s, dwell {:.1f} s: peak {:.2f} m/s, {:.2f} m/s²",
                        i, glm::length(mover.travel), mover.period, mover.dwell, peaks.speed, peaks.acceleration);
    }
    spinners_.reserve(level->spinners.size());
    for (std::size_t i = 0; i < level->spinners.size(); ++i) {
        const Spinner& spinner = level->spinners[i];
        const SpinnerGeometry& spinner_geometry = geometry.spinners[i];
        auto spinner_mesh = renderer_.meshes().add(upload, spinner_geometry.mesh);
        if (!spinner_mesh) {
            return std::unexpected(std::format("spinner {} mesh: {}", i, spinner_mesh.error()));
        }
        auto body = add_spinner_body(physics(), spinner, spinner_geometry);
        if (!body) {
            return std::unexpected(std::format("spinner {} collision: {}", i, body.error()));
        }
        const kiln::Entity spinner_entity = scene_.create(
            kiln::Transform{.position = spinner.position, .rotation = spinner_rotation(spinner, 0.0)});
        const kiln::MeshRenderer look{.mesh = *spinner_mesh, .material = materials_.enamel,
                                       .params = {spinner.arms == 0 ? spinner.length : 0.0f, 0.0f, 0.0f, 0.0f}, .dynamic = true};
        scene_.set_mesh_renderer(spinner_entity, look);
        if (times != nullptr) {
            // A disk is the track itself; what turns over the track goes with the plank its post stands on.
            const float wide = spinner.arms == 0 ? spinner.length : 0.5f;
            const glm::vec3 reach{wide, 0.0f, wide};
            falling_objects_.push_back(
                {.falls = times->of(spinner.position - reach - glm::vec3{0.0f, kDiskThickness, 0.0f}, spinner.position + reach),
                 .entity = spinner_entity, .renderer = look, .body = *body,
                 .shape_count = static_cast<std::uint32_t>(spinner_geometry.shapes.size()),
                 .spinner = static_cast<std::uint32_t>(i)});
        }
        spinners_.push_back(
            {.spinner = spinner, .entity = spinner_entity, .body = *body, .shapes = spinner_geometry.shapes, .pegs = {},
             .peg_body = {}});
        const SpinnerPeaks peaks = spinner_peaks(spinner);
        kiln::log::info("  spinner {}: {} arm(s) of {:.1f} m at {:.0f} deg/s: tip {:.2f} m/s, a pass every {:.2f} s", i,
                        spinner.arms, spinner.length, spinner.speed, peaks.tip_speed, peaks.pass_interval);
    }
    if (auto pegs = load_pegs(upload, *level, geometry, materials_.brushed_steel, times); !pegs) {
        return pegs;
    }
    if (auto wires = load_wires(upload, *level, geometry, times); !wires) {
        return wires;
    }
    if (auto bumpers = load_bumpers(upload, *level, geometry); !bumpers) {
        return bumpers;
    }
    if (auto pickups = load_pickups(upload, *level); !pickups) {
        return pickups;
    }
    spawn_position_ = level->start + glm::vec3{0.0f, kMarbleRadius, 0.0f};
    views_ = level->views;
    prompts_ = level->prompts;
    lessons_ = {};
    level_name_ = level->name.empty() ? path.stem().string() : level->name;
    goal_ = level->goal;
    if (marble_tuning_ == level_marble_) { // values tuned by hand stay for the next course
        marble_tuning_ = level->marble;
    }
    level_marble_ = level->marble;
    checkpoints_ = level->checkpoints;
    if (auto lines = load_lines(upload, *level, materials_); !lines) {
        return lines;
    }
    kill_height_ = geometry.kill_height;
    // The marble's centre on the level's lowest surface would be about here (the bounds include the pieces' depth).
    follow_camera_ = follow_camera(level->camera_yaw, geometry.bounds.min.y + kMarbleRadius);
    camera_turn_.set_heading(level->camera_yaw);
    const glm::vec3 size = geometry.bounds.max - geometry.bounds.min;
    shadow_bounds_ = {.centre = (geometry.bounds.min + geometry.bounds.max) * 0.5f,
                      .radius = glm::length((size * 0.5f) + glm::vec3{kShadowMargin})};
    // The probe's parallax box is the same bounds, per axis (shadow_bounds_ keeps only centre + radius).
    probe_box_centre_ = shadow_bounds_.centre;
    probe_box_half_extents_ = size * 0.5f;
    kiln::log::info("Level '{}' ({}): {} platforms, {} ramps, {} halfpipes, {} blocks, {} movers, {} spinners, {} pegs, {} "
                    "checkpoints; {} vertices, {} triangles, {} collision shapes; {:.1f} x {:.1f} x {:.1f} m, kill "
                    "height {:.1f} m",
                    level->name, path.string(), level->platforms.size(), level->ramps.size(), level->halfpipes.size(),
                    level->blocks.size(),
                    level->movers.size(), level->spinners.size(), level->pegs.size(), level->checkpoints.size(),
                    geometry.mesh.vertices.size(),
                    geometry.mesh.indices.size() / 3, geometry.shapes.size(), size.x, size.y, size.z, kill_height_);
    if (course_index_.has_value() && !options_.benchmark && !options_.screenshots) {
        progress_.set_last_course(*course_index_); // a shipped course was entered (PLAN 10.3e)
        if (save_progress_now()) {
            reset_pickups(); // another instance may have found some
        }
    }
    if (times != nullptr) {
        kiln::log::info("The track falls away in {} pieces, up to the finish in {:.1f} s", falling_tracks_.front().broken.pieces.size(),
                        times->at(level->goal.position));
    }
    ghost_recorder_.reserve(checkpoints_.size()); // once: later courses reuse the buffer
    load_ghost();
    return {};
}

std::expected<void, std::string> TawGame::load_level_scene(kiln::UploadBatch& upload, const Materials& materials)
{
    (void)materials; // build_course_scene reads materials_
    std::filesystem::path path = options_.level_path;
    if (options_.generate) {
        menu_.generated().difficulty = options_.recipe.difficulty;
        auto file = write_generated_course(generated_directory(), options_.recipe);
        if (!file) {
            return std::unexpected("generated course: " + file.error());
        }
        path = std::move(*file);
    } else if (path.empty()) {
        auto directory = levels_directory();
        if (!directory) {
            return std::unexpected("levels directory: " + directory.error());
        }
        path = *directory / options_.shipped_level;
    }
    auto prepared = prepare_course(path);
    if (!prepared) {
        return std::unexpected(std::move(prepared.error()));
    }
    return build_course_scene(upload, *prepared);
}

bool TawGame::rebuild_course(PreparedCourse& prepared, std::string& error)
{
    if (const VkResult r = vkDeviceWaitIdle(renderer_.gpu().device()); r != VK_SUCCESS) {
        error = std::format("vkDeviceWaitIdle failed ({})", static_cast<int>(r));
        return false;
    }
    // Everything the old course owned goes: bodies, entities, meshes and marble alike. Materials, pipelines,
    // environment, UI and audio stay (PLAN 10.3d).
    movers_.clear();
    spinners_.clear();
    falling_tracks_.clear();
    falling_objects_.clear();
    checkpoint_falls_.clear();
    fall_times_.reset();
    collapse_rests_.clear();
    flags_.clear();
    checkpoint_draws_.clear();
    last_marble_centre_.reset();
    pegs_.clear();
    wires_.clear();
    bumpers_.clear();
    bumper_draws_.clear();
    pickups_.clear();
    particles_.clear();
    walnut_.clear();
    walnut_blocks_ = 0;
    scene_.clear();
    physics_.reset();
    auto world = kiln::physics::World::create();
    if (!world) {
        error = "physics: " + world.error();
        return false;
    }
    physics_ = std::move(*world);
    renderer_.meshes().reset();

    kiln::UploadBatch upload{renderer_.gpu()};
    auto marble_mesh = renderer_.meshes().add(upload, kiln::procgen::icosphere(kMarbleSubdivisions));
    if (!marble_mesh) {
        error = "marble mesh: " + marble_mesh.error();
        return false;
    }
    marble_renderer_.mesh = *marble_mesh;
    marble_ = scene_.create(kiln::Transform{.position = spawn_position_, .scale = glm::vec3{kMarbleRadius}});
    scene_.set_mesh_renderer(marble_, marble_renderer_);
    apply_marble_seed();

    if (auto built = build_course_scene(upload, prepared); !built) {
        error = built.error();
        return false;
    }
    if (auto uploaded = upload.submit(); !uploaded) {
        error = "mesh upload: " + uploaded.error();
        return false;
    }
    motion_history_.resize(scene_.mesh_renderers().size());
    auto body = add_marble(physics(), spawn_position_);
    if (!body) {
        error = "marble body: " + body.error();
        return false;
    }
    marble_body_ = *body;
    marble_mass_ = physics().mass(marble_body_);
    scene_.teleport(marble_, kiln::Transform{.position = spawn_position_, .scale = glm::vec3{kMarbleRadius}});
    last_marble_centre_ = spawn_position_; // the first tick is swept from the start (review of PR #116)
    jump_ = {}; // a press may still wait for the old course's ground
    follow_camera_.place(spawn_position_);
    flying_ = false; // the follow camera is placed for the new course; a fly camera from the old one would keep its pose
    probe_anchor_.place(spawn_position_, follow_camera_.settings().yaw);
    probe_force_capture_ = true;
    taa_reset_ = true;
    run_.restart();
    new_best_ = false;
    new_stars_ = 0;
    run_tuned_ = false;
    previous_best_.reset();
    parked_marble_.reset();
    mover_ticks_ = 0;
    flag_seconds_ = 0.0;
    finish_seconds_ = 0.0;
    reset_movers();
    reset_collapse();
    camera_defaults_ = follow_camera_.settings();
    mute_loops(); // one-shot sounds stop with the course; the loops follow the new marble
    update_title();
    return true;
}

bool TawGame::next_course_open() const noexcept
{
    return course_index_.has_value() && *course_index_ + 1 < kCourses.size() && progress_.unlocked(*course_index_ + 1);
}

bool TawGame::change_course(std::size_t index, kiln::LoopControl& control)
{
    auto directory = levels_directory();
    if (!directory) {
        menu_.set_error("levels directory: " + directory.error());
        return false;
    }
    if (!load_course_file(*directory / kCourses[index].file, control)) {
        return false;
    }
    course_index_ = index;
    return true;
}

bool TawGame::load_course_file(const std::filesystem::path& file, kiln::LoopControl& control)
{
    control.mark_one_off(); // reading, building and uploading a course allocates
    const std::filesystem::path previous_file = level_file_;
    auto prepared = prepare_course(file);
    if (!prepared) {
        // Nothing was torn down: the current course stays exactly as it was.
        menu_.set_error(prepared.error());
        kiln::log::warn("Loading a course: {}", prepared.error());
        return false;
    }
    std::string error;
    if (rebuild_course(*prepared, error)) {
        menu_.clear_error();
        kiln::log::info("Course loaded: '{}'", level_name_);
        return true;
    }
    kiln::log::error("Loading course '{}' failed: {}", kiln::to_utf8(file), error);
    if (!previous_file.empty()) {
        if (auto previous = prepare_course(previous_file); previous) {
            std::string restore_error;
            if (rebuild_course(*previous, restore_error)) {
                menu_.set_error(std::format("Couldn't load that course ({}); back on '{}'", error, level_name_));
                return false;
            }
            kiln::log::error("Restoring the previous course failed: {}", restore_error);
        }
    }
    kiln::log::error("No course could be loaded; quitting");
    control.request_quit();
    return false;
}

std::filesystem::path TawGame::generated_directory() const
{
    std::filesystem::path root = options_.progress_dir;
    if (root.empty()) {
        if (auto prefs = kiln::pref_path("Taw"); prefs) {
            root = std::move(*prefs);
        } else {
            std::error_code error;
            root = std::filesystem::temp_directory_path(error);
            if (error) {
                return {}; // never a path relative to wherever the game was started
            }
            root /= "Taw";
        }
    }
    return root / "generated";
}

std::filesystem::path TawGame::saved_directory() const
{
    const std::filesystem::path generated = generated_directory();
    return generated.empty() ? generated : generated.parent_path() / "courses";
}

bool TawGame::generate_new_course(kiln::LoopControl& control)
{
    control.mark_one_off(); // writing the file allocates, even when it then fails
    // Any seed will do, as long as it is a new one; six digits are easy to read and pass on.
    constexpr std::uint32_t kSeeds = 1'000'000;
    const auto now = static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    const std::uint32_t seed = hash32(static_cast<std::uint32_t>(now ^ (now >> 32U))) % kSeeds;
    options_.recipe = {.difficulty = menu_.generated().difficulty,
                       .seed = seed != options_.recipe.seed ? seed : (seed + 1) % kSeeds};
    const auto file = write_generated_course(generated_directory(), options_.recipe);
    if (!file) {
        menu_.set_error("generated course: " + file.error());
        kiln::log::warn("Generated course: {}", file.error());
        return false;
    }
    return load_course_file(*file, control);
}

bool TawGame::generate_another_course(kiln::LoopControl& control)
{
    // Its own difficulty, not the menu's: it may be a saved course.
    if (const auto recipe = recipe_of_file_name(kiln::to_utf8(level_file_.filename()))) {
        menu_.generated().difficulty = recipe->difficulty;
    }
    return generate_new_course(control);
}

bool TawGame::on_generated_course() const
{
    return !course_index_.has_value() && generated_file_;
}

void TawGame::refresh_menu(kiln::LoopControl& control)
{
    control.mark_one_off(); // reads a directory
    course_shot_new_ = false;
    MenuGenerated& generated = menu_.generated();
    saved_courses_.clear();
    generated.saved.clear();
    generated.playing.reset();
    const std::filesystem::path directory = saved_directory();
    std::error_code error; // no directory yet: nothing saved
    for (std::filesystem::directory_iterator it{directory, error}; !error && it != std::filesystem::directory_iterator{};
         it.increment(error)) {
        if (it->path().extension() == ".toml") {
            saved_courses_.push_back(it->path());
        }
    }
    std::ranges::sort(saved_courses_);
    for (std::size_t i = 0; i < saved_courses_.size(); ++i) {
        // A generated course by its name in the game; one the user renamed by its file's.
        const std::string stem = kiln::to_utf8(saved_courses_[i].stem());
        constexpr std::string_view kPrefix = "random-";
        const auto recipe = stem.starts_with(kPrefix) ? parse_recipe(std::string_view{stem}.substr(kPrefix.size())) : std::nullopt;
        generated.saved.push_back({.name = recipe ? course_name(*recipe, generated_version(saved_courses_[i])) : stem,
                                   .difficulty = recipe ? std::optional{recipe->difficulty} : std::nullopt});
        if (saved_courses_[i] == level_file_) {
            generated.playing = i;
        }
        if (saved_courses_[i] == level_file_ || (on_generated_course() && saved_courses_[i].filename() == level_file_.filename())) {
            write_course_picture(saved_courses_[i]);
        }
    }
    generated.picture.reset(); // the list may have changed, or a picture been added
    pictured_course_.clear();
    const bool saved = std::ranges::any_of(saved_courses_, [&](const std::filesystem::path& file) {
        return file.filename() == level_file_.filename();
    });
    generated.save = !on_generated_course() ? MenuGenerated::Save::Nothing
                     : saved                ? MenuGenerated::Save::Done
                                            : MenuGenerated::Save::Possible;
}

void TawGame::write_course_picture(const std::filesystem::path& course) const
{
    std::filesystem::path path = course;
    path.replace_extension(".png");
    std::error_code error;
    if (!course_shot_ || std::filesystem::exists(std::filesystem::symlink_status(path, error))) {
        return;
    }
    const kiln::LoadedImage picture = kiln::scaled_to_cover({.width = course_shot_->width,
                                                             .height = course_shot_->height,
                                                             .bgra = course_shot_->bgra,
                                                             .pixels = course_shot_->pixels},
                                                            kCoursePictureWidth, kCoursePictureHeight);
    if (auto saved = kiln::save_png(path, {.width = picture.width, .height = picture.height, .pixels = picture.rgba}); !saved) {
        kiln::log::warn("Course picture: {}", saved.error()); // the menu says it has none
    }
}

void TawGame::load_saved_picture(kiln::LoopControl& control)
{
    if (!ui_ || menu_.screen() != Menu::Screen::Saved || menu_.selected() >= saved_courses_.size() ||
        saved_courses_[menu_.selected()] == pictured_course_) {
        return;
    }
    control.mark_one_off(); // reads and uploads an image
    pictured_course_ = saved_courses_[menu_.selected()];
    menu_.generated().picture.reset();
    std::filesystem::path path = pictured_course_;
    path.replace_extension(".png");
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        return;
    }
    auto shown = kiln::load_png(path).and_then([&](const kiln::LoadedImage& picture) { return ui_->set_extra_picture(picture); });
    if (!shown) {
        kiln::log::warn("Course picture: {}", shown.error());
        return;
    }
    menu_.generated().picture = menu_.selected();
}

void TawGame::save_course(kiln::LoopControl& control)
{
    control.mark_one_off();
    const auto kept = keep_course(level_file_, saved_directory());
    if (!kept) {
        menu_.set_error(kept.error());
        kiln::log::warn("Saving the course: {}", kept.error());
        return;
    }
    kiln::log::info("Course saved: '{}'", kiln::to_utf8(*kept));
    refresh_menu(control);
    menu_.move(-1, kCourses.size()); // its entry can't be chosen again
}

void TawGame::delete_saved_course(std::size_t index, kiln::LoopControl& control)
{
    if (index >= saved_courses_.size()) {
        return;
    }
    control.mark_one_off();
    const std::filesystem::path file = saved_courses_[index];
    std::error_code error;
    if (file == level_file_ && on_generated_course()) {
        // It is being played: back among the temporary ones, so it can be saved again and still has a file.
        const std::filesystem::path temporary = generated_directory() / file.filename();
        std::filesystem::create_directories(temporary.parent_path(), error);
        if (!error) {
            std::filesystem::rename(file, temporary, error);
        }
        if (!error) {
            level_file_ = temporary; // the same name, so generated_file_ holds
        }
    } else {
        std::filesystem::remove(file, error);
    }
    if (!error) {
        std::filesystem::path picture = file;
        picture.replace_extension(".png");
        std::error_code ignored; // without its course it is only a stray file
        std::filesystem::remove(picture, ignored);
    }
    if (error) {
        menu_.set_error(std::format("deleting '{}' failed: {}", kiln::to_utf8(file), error.message()));
        kiln::log::warn("Saved course: {}", menu_.error());
    } else {
        kiln::log::info("Saved course deleted: '{}'", kiln::to_utf8(file));
    }
    menu_.back(); // the question is answered
    refresh_menu(control);
    menu_.select(std::min(index, std::max<std::size_t>(saved_courses_.size(), 1) - 1));
}

void TawGame::pick_marble(std::size_t index)
{
    settings_.marble = index;
    save_settings();
    marble_seed_ = kNamedMarbleFirst + static_cast<std::uint32_t>(index);
    apply_marble_seed();
    probe_force_capture_ = true; // the marble in the probe is the old look until recaptured
    taa_reset_ = true;
}

void TawGame::load_menu_courses()
{
    menu_courses_.clear();
    const auto directory = levels_directory();
    for (const Course& course : kCourses) {
        MenuCourse entry{.name = std::string{course.id}};
        if (directory) {
            if (auto level = load_level(*directory / course.file); level) {
                if (!level->name.empty()) {
                    entry.name = level->name;
                }
                entry.difficulty = level->difficulty;
                entry.medals = level->medals;
                entry.stars = static_cast<std::uint32_t>(level->pickups.size());
            }
        }
        menu_courses_.push_back(std::move(entry));
    }
}

void TawGame::restart_run()
{
    run_.restart(); // first: the restarted run has no checkpoint, so the marble goes back to the start
    new_best_ = false;
    new_stars_ = 0;
    run_tuned_ = false;
    lessons_ = {};
    previous_best_.reset();
    camera_turn_.aim(camera_defaults_.yaw);
    face_course();
    respawn(spawn_position_);
    reset_movers();
    reset_collapse();
    reset_pickups();
    restart_ghost();
    kiln::log::info("Run restarted");
}

void TawGame::toggle_ghost()
{
    // Its own file: a display setting never rewrites progress.toml, so it can't race another instance's finish.
    settings_.ghost = !settings_.ghost;
    save_settings();
    kiln::log::info("Ghost {}", settings_.ghost ? "on" : "off");
}

void TawGame::toggle_animations()
{
    settings_.animations = !settings_.animations;
    save_settings();
    kiln::log::info("Animations {}", settings_.animations ? "on" : "off");
}

void TawGame::toggle_rumble()
{
    settings_.rumble = !settings_.rumble;
    save_settings();
    if (settings_.rumble) {
        rumble_.hit(kImpactFullDelta, kImpactWoodMinDelta, false); // what it feels like
    }
    kiln::log::info("Rumble {}", settings_.rumble ? "on" : "off");
}

void TawGame::save_settings()
{
    if (settings_path_.has_value()) {
        if (auto saved = save_settings_file(*settings_path_, settings_); !saved) {
            kiln::log::warn("Settings: {}", saved.error());
        }
    }
}

std::optional<std::filesystem::path> TawGame::ghost_path() const
{
    // No ghost on a course file changed since startup: the saved one is another layout's run, so neither its replay
    // nor its splits apply (review of PR #121).
    if (!progress_path_.has_value() || !course_index_.has_value() || layout_changed_) {
        return std::nullopt;
    }
    // No ghost for a course whose revision is unknown (its level file didn't load at startup): its saved ghost is
    // left alone, like its best.
    const std::optional<std::uint32_t> revision = progress_.revision(*course_index_);
    if (!revision.has_value()) {
        return std::nullopt;
    }
    // One file per revision ("level5-r4.ghost"): a build on another revision of the course, running at the same time
    // on this profile, can then never remove or replace this revision's ghost (review of PR #120).
    return progress_path_->parent_path() / "ghosts" /
           std::format("{}-r{}.ghost", kCourses[*course_index_].id, *revision);
}

void TawGame::load_ghost()
{
    ghost_.reset();
    if (const auto path = ghost_path(); path.has_value() && course_index_.has_value()) {
        const Course& course = kCourses[*course_index_];
        auto loaded = load_ghost_file(*path, course.id, progress_.revision(*course_index_).value_or(0));
        if (!loaded) {
            kiln::log::warn("Ghost: {}; no ghost on this course until a new best", loaded.error());
        } else if (const CourseProgress& best = progress_.course(*course_index_);
                   loaded->has_value() && (!best.best_seconds.has_value() || (*loaded)->seconds != *best.best_seconds ||
                                           (*loaded)->falls != best.best_falls)) {
            // Only the best's own run is its ghost: a failed progress or ghost save left another one there. It is
            // removed, so it can't keep a later best's run from being saved (save_ghost_file() keeps a better one).
            std::error_code removed;
            std::filesystem::remove(*path, removed);
            kiln::log::info("Ghost: the saved ghost isn't the course's best run; removed{}",
                            removed ? std::format(" (failed: {})", removed.message()) : std::string{});
        } else if (loaded->has_value()) {
            ghost_ = std::move(**loaded);
            kiln::log::info("Ghost: best run loaded ({:.2f} s, {} fall(s), {} samples)", ghost_->seconds,
                            ghost_->falls, ghost_->samples.size());
        }
    }
    restart_ghost();
}

void TawGame::reconcile_ghost()
{
    if (!course_index_.has_value()) {
        return;
    }
    const CourseProgress& best = progress_.course(*course_index_);
    const auto matches = [&best](const GhostRun& run) {
        return best.best_seconds.has_value() && run.seconds == *best.best_seconds && run.falls == best.best_falls;
    };
    if (ghost_.has_value() && matches(*ghost_)) {
        return;
    }
    // The shown ghost isn't the saved best's run: race the file's if it is (never removed here), else none.
    ghost_.reset();
    if (const auto path = ghost_path(); path.has_value()) {
        const Course& course = kCourses[*course_index_];
        if (auto loaded = load_ghost_file(*path, course.id, progress_.revision(*course_index_).value_or(0));
            loaded && loaded->has_value() && matches(**loaded)) {
            ghost_ = std::move(**loaded);
        }
    }
}

void TawGame::restart_ghost()
{
    ghost_recorder_.restart(checkpoints_.size());
    ghost_seconds_ = 0.0;
    update_ghost(0.0);
    ghost_previous_pose_ = ghost_pose_;
}

void TawGame::save_ghost()
{
    const auto path = ghost_path();
    if (!path.has_value() || !course_index_.has_value()) {
        return;
    }
    if (ghost_recorder_.overflowed()) {
        kiln::log::info("Ghost: the run was longer than {:.0f} s; not saved", kGhostMaxSeconds);
        return;
    }
    ghost_recorder_.finish(run_.seconds(), run_.falls());
    const Course& course = kCourses[*course_index_];
    // progress_ is what the save just left on disk. Only when this run is that best is it the ghost; otherwise
    // another instance saved a better run (and its ghost): race that one.
    const CourseProgress& best = progress_.course(*course_index_);
    if (best.best_seconds != run_.seconds() || best.best_falls != run_.falls()) {
        auto better = load_ghost_file(*path, course.id, progress_.revision(*course_index_).value_or(0));
        ghost_.reset();
        if (better && better->has_value() && (*better)->seconds == best.best_seconds &&
            (*better)->falls == best.best_falls) {
            ghost_ = std::move(**better);
        }
        kiln::log::info("Ghost: another instance saved a better run; racing that one");
        return;
    }
    if (best.newer.has_value()) {
        // A newer build's best is what the file keeps for this course, so this run's ghost isn't the saved best's
        // run: it stays session-only (review of PR #121).
        ghost_ = ghost_recorder_.run();
        return;
    }
    auto saved = save_ghost_file(*path, ghost_recorder_.run(), course.id, progress_.revision(*course_index_).value_or(0));
    if (!saved) {
        // This session still races the new best; the file no longer matches it, so load_ghost() removes it.
        kiln::log::warn("Ghost: {}", saved.error());
        ghost_ = ghost_recorder_.run();
        return;
    }
    ghost_ = ghost_recorder_.run(); // a copy, once per new best
    if (*saved) {
        kiln::log::info("Ghost: this run is the new ghost ({} samples)", ghost_->samples.size());
    } else {
        kiln::log::info("Ghost: a newer build's ghost is kept on disk; this run is raced this session");
    }
}

void TawGame::update_ghost(double dt)
{
    switch (run_.state()) {
    case RunState::Ready:
        ghost_seconds_ = 0.0;
        break;
    case RunState::Running:
        ghost_seconds_ = run_.seconds();
        break;
    case RunState::Finished:
        ghost_seconds_ += dt; // the ghost finishes its own line after the player's finish
        break;
    }
    ghost_previous_pose_ = ghost_pose_;
    if (!ghost_.has_value()) {
        return;
    }
    if (const std::optional<GhostPose> pose = ghost_pose(ghost_->samples, ghost_seconds_)) {
        ghost_pose_ = *pose;
    }
    // A respawn in the recording is a jump: cut there, never glide or streak across the course.
    constexpr float kJump = 2.0f;
    if (glm::distance(ghost_previous_pose_.position, ghost_pose_.position) > kJump) {
        ghost_previous_pose_ = ghost_pose_;
    }
}

std::optional<kiln::MeshDraw> TawGame::ghost_draw(float alpha)
{
    if (!ghost_.has_value() || !settings_.ghost || benchmark_.has_value()) {
        return std::nullopt;
    }
    const glm::mat4 model = kiln::model_matrix(kiln::Transform{
        .position = glm::mix(ghost_previous_pose_.position, ghost_pose_.position, alpha),
        .rotation = glm::slerp(ghost_previous_pose_.rotation, ghost_pose_.rotation, alpha),
        .scale = glm::vec3{kMarbleRadius}});
    return kiln::MeshDraw{.model = model,
                          .mesh = marble_renderer_.mesh,
                          .color = glm::vec4{glm::vec3{marble_renderer_.color} * kGhostTint, kGhostOpacity},
                          .roughness = marble_renderer_.roughness,
                          .metallic = marble_renderer_.metallic,
                          .material = marble_renderer_.material,
                          .params = marble_renderer_.params,
                          .casts_shadow = false,
                          // Not in the motion pass: it writes the nearer object's motion, and where the ghost is in
                          // front of the marble (the player leading) the marble's pixels would get the ghost's,
                          // smearing the marble under TAA. The faint ghost takes camera reprojection instead.
                          .dynamic = false};
}

void TawGame::load_progress()
{
    if (options_.benchmark || options_.screenshots) {
        return; // view runs neither show nor save progress, so never read (or rename a corrupt) progress.toml
    }
    // The courses' revisions come from their level files (PLAN 10.9), read once here: the bests are judged against
    // them on load, before any course loads. Read even when nothing is saved, so the session still keeps its bests.
    CourseRevisions revisions{};
    if (auto levels = levels_directory(); levels) {
        revisions = read_course_revisions(*levels);
    } else {
        kiln::log::warn("Progress: {}; every course's revision is unknown, so no best is kept", levels.error());
    }
    progress_ = Progress{revisions};
    std::filesystem::path dir = options_.progress_dir;
    if (dir.empty()) {
        auto prefs = kiln::pref_path("Taw");
        if (!prefs) {
            kiln::log::warn("Progress: {}; progress won't be saved", prefs.error());
            return;
        }
        dir = *prefs;
    }
    settings_path_ = dir / "settings.toml";
    if (auto settings = load_settings_file(*settings_path_); settings) {
        settings_ = *settings;
    } else {
        kiln::log::warn("Settings: {}; using the defaults", settings.error());
    }
    progress_path_ = dir / "progress.toml";
    auto loaded = load_progress_file(*progress_path_, revisions);
    if (!loaded) {
        kiln::log::warn("Progress: {}; starting fresh, progress won't be saved", loaded.error());
        progress_path_.reset();
        return;
    }
    progress_ = *loaded;
    // Start on the last course played (a shipped course start only: --level, --playground, the test scene and
    // view runs start where they say).
    if (options_.level_path.empty() && !options_.test_scene && !options_.benchmark && !options_.screenshots &&
        find_course(kiln::to_utf8(std::filesystem::path{options_.shipped_level}.stem())).has_value()) {
        options_.shipped_level = std::string{starting_level(progress_, options_.tutorial)};
    }
}

bool TawGame::save_progress_now()
{
    if (!progress_path_.has_value()) {
        return false;
    }
    auto saved = save_progress_file(*progress_path_, progress_);
    if (!saved) {
        kiln::log::warn("Progress: {}", saved.error());
        return false;
    }
    progress_ = std::move(*saved); // what is on disk now, another instance's bests merged in
    return true;
}

std::expected<void, std::string> TawGame::load_lines(kiln::UploadBatch& upload, const Level& level,
                                                    const Materials& materials)
{
    const std::uint32_t wood_material = materials.wood;
    auto checkered = renderer_.meshes().add(upload, checkered_flag_mesh());
    auto pennant = renderer_.meshes().add(upload, pennant_mesh());
    auto pole = renderer_.meshes().add(upload, line_pole_mesh());
    auto cap = renderer_.meshes().add(upload, line_pole_cap_mesh());
    if (!checkered || !pennant || !pole || !cap) {
        return std::unexpected("flag or pole mesh: " + (!checkered ? checkered.error()
                                                        : !pennant ? pennant.error()
                                                        : !pole    ? pole.error()
                                                                   : cap.error()));
    }
    // Draw seeds after the movers' and spinners', so the poles' grain differs from theirs and each other's.
    auto seed = static_cast<std::uint32_t>(level.movers.size() + level.spinners.size()) + 1;
    flags_.reserve(2 * (level.checkpoints.size() + 1));
    checkpoint_draws_.reserve(kCheckpointDraws * level.checkpoints.size());
    // One line: its band (one mesh each: its length is its platform's width), and a pole at each end with a flag hanging
    // from its top, pointing along the line to the middle. Returns the band's draw, the two flags' entities.
    const auto add_line = [&](const CourseLine& line, bool finish, const kiln::MeshRenderer& flag)
        -> std::expected<std::pair<ChangingDraw, std::array<kiln::Entity, 2>>, std::string> {
        auto band = renderer_.meshes().add(upload, line_band_mesh(line, finish));
        if (!band) {
            return std::unexpected("line band mesh: " + band.error());
        }
        // Painted, matte. No shadow: the mesh is wider than its paint.
        const kiln::MeshRenderer band_renderer{.mesh = *band,
                                               .color = glm::vec4{finish ? glm::vec3{1.0f} : kFlagRed, 1.0f},
                                               .roughness = 0.6f,
                                               .material = materials.line,
                                               .params = line_band_params(line, finish),
                                               .casts_shadow = false};
        const kiln::Entity band_entity = scene_.create(kiln::Transform{.position = line.position});
        scene_.set_mesh_renderer(band_entity, band_renderer);
        std::array<kiln::Entity, 2> flags{};
        const std::array<glm::vec3, 2> bases = line_poles(line);
        for (std::size_t i = 0; i < bases.size(); ++i) {
            // A thin wooden pole: it has no body, so the marble rolls through it, and it must not look like a steel peg
            // that would stop it (its cap is matte, not metal).
            scene_.set_mesh_renderer(
                scene_.create(kiln::Transform{.position = bases[i]}),
                kiln::MeshRenderer{.mesh = *pole, .material = wood_material, .params = wood_params(seed++)});
            scene_.set_mesh_renderer(
                scene_.create(kiln::Transform{.position = bases[i]}),
                kiln::MeshRenderer{.mesh = *cap, .color = glm::vec4{kLineCapColor, 1.0f}, .roughness = 0.45f});
            // Flags sway (sway_flags()), so they are dynamic draws: TAA reprojects them by their motion.
            const glm::quat rest = line_flag_rotation(line, bases[i]);
            flags[i] = scene_.create(kiln::Transform{.position = bases[i] + glm::vec3{0.0f, kFlagPoleHeight, 0.0f},
                                                     .rotation = rest});
            scene_.set_mesh_renderer(flags[i], flag);
            flags_.push_back({.entity = flags[i], .facing = rest, .phase = 1.7f * static_cast<float>(flags_.size())});
        }
        return std::pair{ChangingDraw{.entity = band_entity, .renderer = band_renderer}, flags};
    };
    // Cloth: rough, not metallic. The checkered flag's colors are in its vertices; a pennant's is the draw's.
    auto finish = add_line(level.goal, true,
                           kiln::MeshRenderer{
                               .mesh = *checkered, .roughness = 0.8f, .dynamic = true, .ripple = kFlagRipple});
    if (!finish) {
        return std::unexpected(std::move(finish.error()));
    }
    for (const CourseLine& checkpoint : level.checkpoints) {
        const kiln::MeshRenderer flag{.mesh = *pennant,
                                      .color = glm::vec4{kFlagRed, 1.0f},
                                      .roughness = 0.8f,
                                      .dynamic = true,
                                      .ripple = kFlagRipple};
        auto added = add_line(checkpoint, false, flag);
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
        checkpoint_draws_.push_back(added->first);
        for (const kiln::Entity entity : added->second) {
            checkpoint_draws_.push_back({.entity = entity, .renderer = flag});
        }
    }
    return {};
}

std::expected<void, std::string> TawGame::load_pegs(kiln::UploadBatch& upload, const Level& level,
                                                    const LevelGeometry& geometry, std::uint32_t steel,
                                                    const FallTimes* times)
{
    const auto body = add_peg_body(physics(), geometry);
    if (!body) {
        return std::unexpected("peg collision: " + body.error());
    }
    pegs_ = level.pegs;
    walnut_.clear();
    std::size_t spinner_boxes = 0;
    for (const ActiveSpinner& s : spinners_) {
        spinner_boxes += static_cast<std::size_t>(std::ranges::count(s.shapes, CollisionShape::Kind::Box, &CollisionShape::kind));
    }
    const auto static_walnut = static_cast<std::size_t>(std::ranges::count_if(geometry.shapes, &CollisionShape::walnut));
    walnut_.reserve(static_walnut + spinner_boxes + level.movers.size());
    for (const CollisionShape& shape : geometry.shapes) {
        if (shape.walnut) { // the blocks and rails, where the level body (at the origin, unturned) holds them
            walnut_.push_back(walnut_box(shape, glm::vec3{0.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}));
        }
    }
    walnut_blocks_ = walnut_.size();
    std::uint32_t standing_pegs = 0; // so far: the index of the next one in their body
    for (std::size_t i = 0; i < level.pegs.size(); ++i) {
        auto mesh = renderer_.meshes().add(upload, geometry.pegs[i].mesh);
        if (!mesh) {
            return std::unexpected(std::format("peg {} mesh: {}", i, mesh.error()));
        }
        const std::optional<std::size_t> disk = geometry.pegs[i].disk;
        const kiln::Entity entity = scene_.create(kiln::Transform{.position = level.pegs[i].position});
        const kiln::MeshRenderer look{.mesh = *mesh,
                                      .color = glm::vec4{kPegAlbedo, 1.0f},
                                      .roughness = kPegRoughness,
                                      .material = steel,
                                      .params = {static_cast<float>(i), 0.0f, 0.0f, 0.0f},
                                      .dynamic = disk.has_value() || times != nullptr};
        scene_.set_mesh_renderer(entity, look);
        if (times != nullptr && !disk && *body) {
            const Peg& peg = level.pegs[i];
            const glm::vec3 around{peg.radius, 0.0f, peg.radius};
            falling_objects_.push_back({.falls = times->of(peg.position - around, peg.position + around), .entity = entity,
                                        .renderer = look, .body = **body, .first_shape = standing_pegs++,
                                        .stands = peg.position, .middle = 0.5f * peg.height});
        }
        if (disk) {
            ActiveSpinner& under = spinners_[*disk];
            under.pegs.push_back(
                {.entity = entity, .place = place_on_disk(under.spinner, level.pegs[i].position), .index = i});
            scene_.teleport(entity, riding_pose(under, under.pegs.back(), spinner_rotation(under.spinner, 0.0)));
        }
    }
    for (std::size_t i = 0; i < spinners_.size(); ++i) {
        auto riding = add_disk_peg_body(physics(), spinners_[i].spinner, i, geometry);
        if (!riding) {
            return std::unexpected("collision of the pegs on a disk: " + riding.error());
        }
        spinners_[i].peg_body = *riding;
        for (std::uint32_t peg = 0; times != nullptr && *riding && peg < spinners_[i].pegs.size(); ++peg) {
            const kiln::Entity entity = spinners_[i].pegs[peg].entity;
            const auto disk = std::ranges::find(falling_objects_, spinners_[i].entity, &FallingObject::entity);
            const auto drawn = std::ranges::find(scene_.mesh_renderer_entities(), entity);
            falling_objects_.push_back(
                {.falls = disk->falls, .entity = entity,
                 .renderer = scene_.mesh_renderers()[static_cast<std::size_t>(drawn - scene_.mesh_renderer_entities().begin())],
                 .body = **riding, .first_shape = peg, .spinner = static_cast<std::uint32_t>(i)});
        }
    }
    return {};
}

std::expected<void, std::string> TawGame::load_bumpers(kiln::UploadBatch& upload, const Level& level,
                                                       const LevelGeometry& geometry)
{
    if (const auto body = add_bumper_body(physics(), geometry); !body) {
        return std::unexpected("bumper collision: " + body.error());
    }
    bumpers_ = level.bumpers;
    for (std::size_t i = 0; i < bumpers_.size(); ++i) {
        const BumperGeometry& built = geometry.bumpers[i];
        const glm::vec3 stands = bumpers_[i].position;
        const auto add = [&](const kiln::MeshData& part,
                             kiln::MeshRenderer look) -> std::expected<std::pair<kiln::Entity, kiln::MeshRenderer>, std::string> {
            auto mesh = renderer_.meshes().add(upload, part);
            if (!mesh) {
                return std::unexpected(std::format("bumper {} mesh: {}", i, mesh.error()));
            }
            look.mesh = *mesh;
            const kiln::Entity entity = scene_.create(kiln::Transform{.position = stands});
            scene_.set_mesh_renderer(entity, look);
            return std::pair{entity, look};
        };
        const kiln::MeshRenderer brass{.color = glm::vec4{kBrassF0, 1.0f},
                                       .roughness = kBrassRoughness,
                                       .material = materials_.polished_metal,
                                       .params = {1.0f, 0.85f, 1.0f, 0.0f}};
        kiln::MeshRenderer enamel = brass;
        enamel.color = glm::vec4{kBumperBlackF0, 1.0f};
        const auto black = add(built.black, enamel);
        const auto fittings = add(built.brass, brass);
        kiln::MeshRenderer moving = brass;
        moving.dynamic = true;
        const auto ring = add(built.ring, moving);
        const auto lamp = add(built.lamp, {.color = glm::vec4{kLampRed, 1.0f},
                                           .material = materials_.lamp,
                                           .params = {0.0f, 1.3f * static_cast<float>(i), 0.0f, 0.0f}}); // not all in step
        for (const auto* part : {&black, &fittings, &ring, &lamp}) {
            if (!*part) {
                return std::unexpected(part->error());
            }
        }
        bumper_draws_.push_back(
            {.ring = ring->first, .lamp = lamp->first, .lamp_look = lamp->second, .radius = bumpers_[i].radius});
        // On its top it knocks as a steel peg does. After the level's pegs, which are found by their place in the list.
        pegs_.push_back({.position = stands, .radius = bumpers_[i].radius, .height = kBumperHeight});
    }
    return {};
}

void TawGame::update_bumpers(float dt)
{
    for (BumperDraw& bumper : bumper_draws_) {
        if (bumper.since_hit >= kBumperHitSeconds) {
            continue;
        }
        bumper.since_hit = std::min(bumper.since_hit + dt, kBumperHitSeconds);
        // Out at once, then back, slowing down: none of it is left at kBumperHitSeconds.
        const float back = (kBumperHitSeconds - bumper.since_hit) / (kBumperHitSeconds - kBumperPushSeconds);
        const float out = std::min(bumper.since_hit / kBumperPushSeconds, back * back);
        kiln::MeshRenderer look = bumper.lamp_look;
        look.params.x = kLampFlare * out;
        scene_.set_mesh_renderer(bumper.lamp, look);
        const float wider = 1.0f + (out * kBumperPush / bumper.radius);
        scene_.transform(bumper.ring).scale = {wider, 1.0f, wider};
    }
}

std::expected<void, std::string> TawGame::load_pickups(kiln::UploadBatch& upload, const Level& level)
{
    if (level.pickups.empty()) {
        return {};
    }
    const auto star = renderer_.meshes().add(upload, build_star()); // one for all
    if (!star) {
        return std::unexpected("star mesh: " + star.error());
    }
    for (const Pickup& pickup : level.pickups) {
        const kiln::Entity entity = scene_.create(pickup_pose(pickup, pickups_.size(), 0.0));
        pickups_.push_back({.pickup = pickup, .entity = entity});
    }
    star_mesh_ = *star;
    reset_pickups(); // gives them their look
    return {};
}

kiln::MeshRenderer TawGame::star_look(bool found) const noexcept
{
    if (found) {
        // Not in the motion pass, and no shadow: as ghost_draw().
        return {.mesh = star_mesh_,
                .color = glm::vec4{kFoundStarTint, kFoundStarOpacity},
                .roughness = kFoundStarRoughness,
                .material = materials_.ghost,
                .casts_shadow = false};
    }
    return {.mesh = star_mesh_,
            .color = glm::vec4{kGoldF0, 1.0f},
            .roughness = kGoldRoughness,
            .material = materials_.polished_metal,
            .params = {1.0f, 1.0f, 1.0f, 0.85f}, // no blue sky in it, or it looks olive
            .dynamic = true};
}

void TawGame::update_pickups(double dt)
{
    pickup_seconds_ += dt;
    glitter_due_ += kGlitterRate * static_cast<float>(dt);
    const bool glitters = glitter_due_ >= 1.0f;
    glitter_due_ -= glitters ? 1.0f : 0.0f;
    for (std::size_t i = 0; i < pickups_.size(); ++i) {
        const ActivePickup& star = pickups_[i];
        if (star.taken) {
            continue;
        }
        scene_.transform(star.entity) = pickup_pose(star.pickup, i, pickup_seconds_);
        if (glitters && !star.found) {
            particles_.emit(kStarGlitter, star.pickup.position);
        }
    }
}

void TawGame::reset_pickups()
{
    pickup_seconds_ = 0.0;
    glitter_due_ = 0.0f;
    particles_.clear();
    const std::uint32_t found = course_index_ ? progress_.course(*course_index_).stars : 0U;
    for (std::size_t i = 0; i < pickups_.size(); ++i) {
        pickups_[i].taken = false;
        pickups_[i].kept = false;
        pickups_[i].found = (found >> i & 1U) != 0;
        scene_.set_mesh_renderer(pickups_[i].entity, star_look(pickups_[i].found)); // in place after the first time
        scene_.teleport(pickups_[i].entity, pickup_pose(pickups_[i].pickup, i, 0.0));
    }
}

HudStars TawGame::hud_stars() const noexcept
{
    const auto collected = [](const ActivePickup& star) { return star.taken || star.found; };
    return {.taken = static_cast<std::size_t>(std::ranges::count_if(pickups_, collected)), .total = pickups_.size()};
}

std::uint32_t TawGame::taken_stars() const noexcept
{
    std::uint32_t stars = 0;
    for (std::size_t i = 0; i < pickups_.size(); ++i) { // kMaxPickups: 32
        stars |= pickups_[i].taken ? 1U << i : 0U;
    }
    return stars;
}

void TawGame::keep_pickups() noexcept
{
    for (ActivePickup& star : pickups_) {
        star.kept = star.taken;
    }
}

void TawGame::lose_pickups()
{
    for (std::size_t i = 0; i < pickups_.size(); ++i) {
        ActivePickup& star = pickups_[i];
        if (star.taken && !star.kept) {
            star.taken = false;
            scene_.teleport(star.entity, pickup_pose(star.pickup, i, pickup_seconds_));
        }
    }
}

void TawGame::take_pickups(const glm::vec3& marble)
{
    if (!last_marble_centre_ || run_.state() == RunState::Finished) {
        return;
    }
    const glm::vec3 from = *last_marble_centre_;
    for (ActivePickup& star : pickups_) {
        if (star.taken || !takes_pickup(star.pickup, from, marble)) {
            continue;
        }
        star.taken = true;
        scene_.teleport(star.entity, {.position = star.pickup.position, .scale = glm::vec3{0.0f}}); // not drawn
        const glm::vec3 carried = 0.1f * physics().linear_velocity(marble_body_);
        particles_.emit(star.found ? as_ghost(kStarDust) : kStarDust, star.pickup.position, carried);
        particles_.emit(star.found ? as_ghost(kStarTwinkles) : kStarTwinkles, star.pickup.position, carried);
        play_cue(checkpoint_sound_, sound_tuning_.checkpoint_gain, kPickupCueRate);
        const HudStars stars = hud_stars();
        kiln::log::info("Star taken: {} of {}", stars.taken, stars.total);
    }
}

std::expected<void, std::string> TawGame::load_wires(kiln::UploadBatch& upload, const Level& level,
                                                     const LevelGeometry& geometry, const FallTimes* times)
{
    wires_ = level.wires;
    if (level.wires.empty()) {
        return {};
    }
    auto body = add_wire_body(physics(), level.wires);
    if (!body) {
        return std::unexpected("wire rail collision: " + body.error());
    }
    const kiln::MeshRenderer steel{
        .color = glm::vec4{kWireF0, 1.0f}, .roughness = kWireRoughness, .material = materials_.polished_metal};
    if (times != nullptr) {
        using kiln::physics::Shape;
        const WireShapes built = wire_shapes(level.wires);
        std::vector<Bounds> shapes;
        shapes.reserve(built.shapes.size());
        for (const Shape& shape : built.shapes) {
            Bounds& bounds = shapes.emplace_back(kEmptyBounds);
            const glm::vec3 along = shape.kind == Shape::Kind::Cylinder
                                        ? glm::abs(shape.rotation * glm::vec3{0.0f, shape.half_height, 0.0f}) : glm::vec3{0.0f};
            if (shape.points.empty()) {
                bounds = {.min = shape.position - along, .max = shape.position + along};
            }
            for (const glm::vec3& point : shape.points) {
                bounds.min = glm::min(bounds.min, point);
                bounds.max = glm::max(bounds.max, point);
            }
        }
        kiln::MeshData all; // one mesh for every rail, as one body
        std::vector<PieceGroup> groups;
        for (std::size_t i = 0; i < geometry.wires.size(); ++i) {
            const std::size_t first = all.indices.size();
            const std::size_t end = i + 1 < built.first.size() ? built.first[i + 1] : built.shapes.size();
            kiln::procgen::append(all, geometry.wires[i], glm::mat4{1.0f});
            groups.push_back({.first_index = static_cast<std::uint32_t>(first),
                              .index_count = static_cast<std::uint32_t>(all.indices.size() - first),
                              .first_shape = static_cast<std::uint32_t>(built.first[i]),
                              .shape_count = static_cast<std::uint32_t>(end - built.first[i]),
                              .long_way = true});
        }
        return load_falling_track(upload, std::move(all), groups, shapes, *times, steel, *body);
    }
    for (std::size_t i = 0; i < geometry.wires.size(); ++i) {
        auto mesh = renderer_.meshes().add(upload, geometry.wires[i]);
        if (!mesh) {
            return std::unexpected(std::format("wire rail {} mesh: {}", i, mesh.error()));
        }
        kiln::MeshRenderer look = steel;
        look.mesh = *mesh;
        scene_.set_mesh_renderer(scene_.create(kiln::Transform{}), look);
    }
    return {};
}

std::expected<void, std::string> TawGame::load_falling_track(kiln::UploadBatch& upload, kiln::MeshData mesh,
                                                             std::span<const PieceGroup> groups, std::span<const Bounds> shapes,
                                                             const FallTimes& times, kiln::MeshRenderer look,
                                                             kiln::physics::BodyId body)
{
    FallingTrack track{.broken = break_up(mesh, groups, shapes, times), .renderer = look, .body = body};
    auto range = renderer_.meshes().add(upload, mesh);
    if (!range) {
        return std::unexpected("level mesh: " + range.error());
    }
    track.renderer.mesh = *range;
    track.standing = scene_.create(kiln::Transform{});
    scene_.set_mesh_renderer(track.standing, track.renderer);
    kiln::MeshRenderer hidden = track.renderer;
    hidden.visible = false;
    hidden.dynamic = true;
    track.pieces.reserve(track.broken.pieces.size());
    for (std::size_t i = 0; i < track.broken.pieces.size(); ++i) {
        track.pieces.push_back(scene_.create(kiln::Transform{}));
        scene_.set_mesh_renderer(track.pieces.back(), hidden);
    }
    track.fallen.resize(track.broken.pieces.size());
    falling_tracks_.push_back(std::move(track));
    return {};
}

void TawGame::show_standing(FallingTrack& track)
{
    kiln::MeshRenderer look = track.renderer;
    const std::vector<FallingPiece>& pieces = track.broken.pieces;
    const std::uint32_t first = track.stirred < pieces.size() ? pieces[track.stirred].first_index : look.mesh.index_count;
    look.mesh.first_index += first;
    look.mesh.index_count -= first;
    scene_.set_mesh_renderer(track.standing, look);
}

void TawGame::reset_collapse()
{
    if (!collapses()) {
        return;
    }
    const std::optional<std::uint32_t> checkpoint = run_.checkpoint();
    const std::size_t next = checkpoint ? *checkpoint + 1 : 0;
    collapse_clock_.rest_at(checkpoint ? checkpoint_falls_[*checkpoint] : 0.0f,
                            next < checkpoint_falls_.size() ? checkpoint_falls_[next] : kNeverFalls);
    crack_wait_ = 0.0f;
    rattles_ = 0;
    const float now = collapse_clock_.seconds();
    for (FallingTrack& track : falling_tracks_) {
        const std::vector<FallingPiece>& pieces = track.broken.pieces;
        kiln::MeshRenderer hidden = track.renderer;
        hidden.visible = false;
        hidden.dynamic = true;
        const auto gone = static_cast<std::size_t>(std::ranges::count_if(pieces, [&](const FallingPiece& p) { return p.falls <= now; }));
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            for (const std::uint32_t shape : std::span{track.broken.shapes}.subspan(pieces[i].first_shape, pieces[i].shape_count)) {
                physics().set_shape_enabled(track.body, shape, i >= gone);
            }
            if (i < track.stirred) {
                scene_.set_mesh_renderer(track.pieces[i], hidden);
                scene_.teleport(track.pieces[i], {});
            }
            track.fallen[i] = 0.0f;
        }
        track.stirred = gone;
        track.gone = gone;
        track.hidden = gone;
        show_standing(track);
    }
    for (FallingObject& object : falling_objects_) {
        const bool gone = object.falls <= now;
        for (std::uint32_t i = 0; i < object.shape_count; ++i) {
            physics().set_shape_enabled(object.body, object.first_shape + i, !gone);
        }
        kiln::MeshRenderer look = object.renderer;
        if (gone) {
            look.visible = false;
        }
        scene_.set_mesh_renderer(object.entity, look);
        if (const std::optional<glm::vec3> stands = object.stands) {
            scene_.teleport(object.entity, {.position = *stands});
        }
        object.fallen = gone ? std::optional{kFallVisible} : std::nullopt;
    }
    draw_movers_in_place(); // they may have been drawn falling
}

void TawGame::update_collapse(float dt)
{
    if (!fall_times_) {
        return;
    }
    const glm::vec3 marble = physics().position(marble_body_);
    const auto checkpoint = run_.checkpoint();
    const Bounds& rest = collapse_rests_[checkpoint ? *checkpoint + 1U : 0U];
    const bool left = marble.x < rest.min.x || marble.x > rest.max.x || marble.z < rest.min.z || marble.z > rest.max.z;
    collapse_clock_.tick(dt, left, fall_times_->at(marble - glm::vec3{0.0f, kMarbleRadius, 0.0f}), collapse_tuning_);
    const float now = collapse_clock_.seconds();
    const float until = collapse_clock_.until();
    const float shakes_from = std::min(now + (kFallShake * collapse_clock_.rate()), until);
    crack_wait_ -= dt;
    for (std::size_t i = 0; i < rattles_;) {
        Rattle& knock = rattling_[i];
        knock.wait -= dt;
        if (knock.wait > 0.0f) {
            ++i;
            continue;
        }
        play_cue(collapse_sounds_.next(), knock.gain, knock.rate);
        knock = rattling_[--rattles_];
    }
    for (std::size_t which = 0; which < falling_tracks_.size(); ++which) {
        FallingTrack& track = falling_tracks_[which];
        const std::vector<FallingPiece>& pieces = track.broken.pieces;
        const std::size_t stood = track.stirred;
        while (track.stirred < pieces.size() && pieces[track.stirred].falls <= shakes_from) {
            const FallingPiece& piece = pieces[track.stirred];
            kiln::MeshRenderer look = track.renderer;
            look.mesh.first_index += piece.first_index;
            look.mesh.index_count = piece.index_count;
            look.dynamic = true;
            scene_.set_mesh_renderer(track.pieces[track.stirred], look);
            ++track.stirred;
        }
        if (track.stirred != stood) {
            show_standing(track);
        }
        while (track.gone < track.stirred && pieces[track.gone].falls <= now) {
            const FallingPiece& piece = pieces[track.gone];
            for (const std::uint32_t shape : std::span{track.broken.shapes}.subspan(piece.first_shape, piece.shape_count)) {
                physics().set_shape_enabled(track.body, shape, false);
            }
            ++track.gone;
            // Heard from further off than a moving piece: it is mostly out of sight.
            constexpr float kHeardFrom = 12.0f;  // m, half as loud there
            constexpr float kCrackEvery = 0.08f; // s: a board of many short planks would drown the rest
            if (crack_wait_ <= 0.0f && piece.index_count > 0) {
                const float far = glm::distance(piece.centre, marble) / kHeardFrom;
                const auto seed = static_cast<std::uint32_t>(track.gone);
                const bool wood = which == 0;
                const float loud = (wood ? sound_tuning_.crack_gain : sound_tuning_.rail_gain) *
                                   (0.7f + (0.3f * hash01(seed, 8))) / (1.0f + (far * far));
                play_cue((wood ? collapse_sounds_ : collapse_steel_sounds_).next(), loud, 0.75f + (0.45f * hash01(seed, 7)));
                for (int knock = 0; wood && knock < kRattles && rattles_ < rattling_.size(); ++knock) {
                    Rattle next = rattle(seed, knock);
                    next.gain *= loud;
                    rattling_[rattles_++] = next;
                }
                crack_wait_ = kCrackEvery;
            }
        }
        for (std::size_t i = track.hidden; i < track.stirred; ++i) {
            const auto seed = static_cast<std::uint32_t>((which << 16U) + i);
            if (i >= track.gone) {
                scene_.transform(track.pieces[i]) =
                    fall_pose((now - pieces[i].falls) / collapse_clock_.rate(), pieces[i].centre, seed);
                continue;
            }
            track.fallen[i] += dt;
            scene_.transform(track.pieces[i]) = fall_pose(track.fallen[i], pieces[i].centre, seed);
        }
        while (track.hidden < track.gone && track.fallen[track.hidden] >= kFallVisible) {
            kiln::MeshRenderer hidden = track.renderer;
            hidden.visible = false;
            hidden.dynamic = true;
            scene_.set_mesh_renderer(track.pieces[track.hidden], hidden);
            ++track.hidden;
        }
    }
    for (std::uint32_t i = 0; i < falling_objects_.size(); ++i) {
        FallingObject& object = falling_objects_[i];
        if (object.falls > shakes_from || object.fallen.value_or(0.0f) >= kFallVisible) {
            continue;
        }
        kiln::Transform& drawn = scene_.transform(object.entity);
        if (object.falls <= now && !object.fallen) {
            for (std::uint32_t shape = 0; shape < object.shape_count; ++shape) {
                physics().set_shape_enabled(object.body, object.first_shape + shape, false);
            }
            object.fallen = 0.0f;
            object.from = {.position = object.stands.value_or(drawn.position), .rotation = drawn.rotation};
            object.velocity = object.stands ? glm::vec3{0.0f} : physics().linear_velocity(object.body);
        }
        if (!object.fallen) { // shaking, with the track below
            const kiln::Transform still{.position = object.stands.value_or(drawn.position), .rotation = drawn.rotation};
            drawn = tumble_pose((now - object.falls) / collapse_clock_.rate(), still, still.position, 0.0f, i);
            continue;
        }
        const float fallen = *object.fallen + dt;
        object.fallen = fallen;
        if (object.spinner) { // what turned it broke: it stays at the angle it had
            const Spinner& spinner = spinners_[*object.spinner].spinner;
            drawn = tumble_pose(fallen, object.from, spinner.position, spinner.arms == 0 ? 0.15f : 0.7f, *object.spinner);
        } else {
            const glm::vec3 place = object.from.position + (object.velocity * fallen);
            drawn = spin_pose(fallen, {.position = place}, place + glm::vec3{0.0f, object.middle, 0.0f}, i);
        }
        if (fallen >= kFallVisible) {
            kiln::MeshRenderer hidden = object.renderer;
            hidden.visible = false;
            scene_.set_mesh_renderer(object.entity, hidden);
        }
    }
}

std::expected<void, std::string> TawGame::load_test_scene(kiln::UploadBatch& upload, const Materials& materials)
{
    const std::uint32_t wood_material = materials.wood;
    auto sphere = renderer_.meshes().add(upload, kiln::procgen::icosphere(kSphereSubdivisions));
    if (!sphere) {
        return std::unexpected("sphere mesh: " + sphere.error());
    }
    std::array<kiln::MeshRange, 3> planks{}; // [n - 1]: n thirds of a plank long
    for (std::size_t i = 0; i < planks.size(); ++i) {
        const float half_length = kPlankLength * static_cast<float>(i + 1) / 6.0f;
        kiln::MeshData plank_data =
            kiln::procgen::bevelled_box({kPlankHalfWidth, kFloorHalfExtents.y, half_length}, kBevelRadius);
        paint_wood(plank_data, WoodSpecies::Maple, GrainAxis::Z, static_cast<std::uint32_t>(i));
        auto plank = renderer_.meshes().add(upload, plank_data);
        if (!plank) {
            return std::unexpected("plank mesh: " + plank.error());
        }
        planks[i] = *plank;
    }
    std::array<kiln::MeshRange, kTestBlocks.size()> blocks{};
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        kiln::MeshData block_data = kiln::procgen::bevelled_box(kBlockHalfExtents, 2.0f * kBevelRadius);
        paint_wood(block_data, kTestBlocks[i].species, GrainAxis::X, static_cast<std::uint32_t>(i) + 1);
        auto block = renderer_.meshes().add(upload, block_data);
        if (!block) {
            return std::unexpected("block mesh: " + block.error());
        }
        blocks[i] = *block;
    }
    kiln::MeshData ramp_data = kiln::procgen::ramp(kRamp);
    paint_wood(ramp_data, WoodSpecies::Maple, GrainAxis::Z, 2);
    auto ramp = renderer_.meshes().add(upload, ramp_data);
    if (!ramp) {
        return std::unexpected("ramp mesh: " + ramp.error());
    }
    kiln::log::info("Test scene: sphere ({} vertices, {} triangles), full plank ({} vertices, {} triangles), blocks, "
                    "ramp", sphere->vertex_count, sphere->index_count / 3, planks[2].vertex_count,
                    planks[2].index_count / 3);
    if (auto body = add_test_scene_body(); !body) {
        return body;
    }
    // The pegs, as a level's.
    Level pegs;
    LevelGeometry peg_geometry;
    for (const Peg& peg : kTestPegs) {
        pegs.pegs.push_back(peg);
        peg_geometry.pegs.push_back(build_peg(peg));
    }
    if (auto loaded = load_pegs(upload, pegs, peg_geometry, materials.brushed_steel); !loaded) {
        return std::unexpected("test scene pegs: " + loaded.error());
    }
    spawn_position_ = {0.0f, kFloorTop + kMarbleRadius, 0.0f};
    level_name_ = "lighting test scene"; // no goal: a run never finishes
    kill_height_ = kFloorTop - kKillDepth;
    follow_camera_ = follow_camera(0.0f, spawn_position_.y);
    camera_turn_.set_heading(0.0f);
    shadow_bounds_ = kTestShadowBounds;
    probe_box_centre_ = kTestProbeBoxCentre;
    probe_box_half_extents_ = kTestProbeBoxHalfExtents;
    // Wood takes its color and roughness from the shader; the draws only pick the material and seed.
    std::uint32_t plank_seed = 0;
    for (int row = 0; row < kPlankRows; ++row) {
        const float x = -kFloorHalfExtents.x + ((2.0f * static_cast<float>(row) + 1.0f) * kPlankHalfWidth);
        const int shift = kRowShiftThirds[static_cast<std::size_t>(row) % kRowShiftThirds.size()];
        // Pieces from the floor's near end (+z) back, in thirds: shift, then full planks, then the remainder.
        int start = 0; // thirds from the near end
        while (start < 3 * kPlanksPerRow) {
            const int thirds = std::min(start == 0 && shift > 0 ? shift : 3, (3 * kPlanksPerRow) - start);
            const float centre_thirds = static_cast<float>(start) + (0.5f * static_cast<float>(thirds));
            const float centre_z = kFloorHalfExtents.z - (kPlankLength * centre_thirds / 3.0f);
            const kiln::Entity entity =
                scene_.create(kiln::Transform{.position = kFloorCentre + glm::vec3{x, 0.0f, centre_z}});
            scene_.set_mesh_renderer(entity, kiln::MeshRenderer{.mesh = planks[static_cast<std::size_t>(thirds - 1)],
                                                                .material = wood_material,
                                                                .params = wood_params(plank_seed++)});
            start += thirds;
        }
    }
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const kiln::Entity block_entity = scene_.create(kiln::Transform{.position = kTestBlocks[i].centre});
        scene_.set_mesh_renderer(block_entity,
                                 kiln::MeshRenderer{.mesh = blocks[i], .material = wood_material,
                                                    .params = wood_params(100 + static_cast<std::uint32_t>(i))});
    }
    const kiln::Entity ramp_entity = scene_.create(kiln::Transform{.position = kRampCentre});
    scene_.set_mesh_renderer(ramp_entity, kiln::MeshRenderer{.mesh = *ramp, .material = wood_material,
                                                             .params = wood_params(200)});
    for (const SphereRow& row : kSphereRows) {
        for (int i = 0; i < kSpheresPerRow; ++i) {
            const float x = (static_cast<float>(i) - (static_cast<float>(kSpheresPerRow - 1) * 0.5f)) * kSphereSpacing;
            const kiln::Entity entity = scene_.create(kiln::Transform{
                .position = {x, kFloorTop + kSphereRadius, row.z},
                .scale = glm::vec3{kSphereRadius},
            });
            scene_.set_mesh_renderer(entity, kiln::MeshRenderer{
                                                 .mesh = *sphere,
                                                 .color = glm::vec4{row.albedo, 1.0f},
                                                 .roughness = static_cast<float>(i) / static_cast<float>(kSpheresPerRow - 1),
                                                 .metallic = row.metallic,
                                             });
        }
    }
    return {};
}

std::expected<void, std::string> TawGame::add_test_scene_body()
{
    using kiln::physics::Shape;
    const std::array ramp_corners = kiln::procgen::ramp_corners(kRamp);
    std::vector<Shape> shapes{
        // The planks are one collision box: their grooves are far narrower than the marble.
        {.kind = Shape::Kind::Box, .position = kFloorCentre, .half_extents = kFloorHalfExtents,
         .convex_radius = kBevelRadius},
        {.kind = Shape::Kind::ConvexHull, .position = kRampCentre, .points = ramp_corners,
         .convex_radius = kRamp.radius},
    };
    for (const TestBlock& block : kTestBlocks) {
        shapes.push_back({.kind = Shape::Kind::Box, .position = block.centre, .half_extents = kBlockHalfExtents,
                          .convex_radius = 2.0f * kBevelRadius});
    }
    for (const SphereRow& row : kSphereRows) {
        for (int i = 0; i < kSpheresPerRow; ++i) {
            const float x = (static_cast<float>(i) - (static_cast<float>(kSpheresPerRow - 1) * 0.5f)) * kSphereSpacing;
            shapes.push_back({.kind = Shape::Kind::Sphere, .position = {x, kFloorTop + kSphereRadius, row.z},
                              .radius = kSphereRadius});
        }
    }
    if (auto body = physics().add_static_body(shapes, kWoodMaterial); !body) {
        return std::unexpected("test scene collision: " + body.error());
    }
    return {};
}

kiln::physics::World& TawGame::physics() noexcept
{
    KILN_ASSERT(physics_.has_value(), "the physics world is created by load()");
    return *physics_;
}

glm::vec3 TawGame::respawn_position() const noexcept
{
    return respawn_point(spawn_position_ - glm::vec3{0.0f, kMarbleRadius, 0.0f}, checkpoints_, run_) +
           glm::vec3{0.0f, kMarbleRadius, 0.0f};
}

void TawGame::face_course() noexcept
{
    camera_turn_.reset();
    follow_camera_.settings().yaw = camera_turn_.yaw();
    follow_camera_.settings().tilt = camera_turn_.tilt();
}

void TawGame::respawn(const glm::vec3& position)
{
    const glm::quat upright{1.0f, 0.0f, 0.0f, 0.0f};
    physics().reset(marble_body_, position, upright);
    parked_marble_.reset();
    jump_ = {};
    scene_.teleport(marble_, kiln::Transform{.position = position, .scale = glm::vec3{kMarbleRadius}});
    follow_camera_.place(position); // a cut, not a sweep across the level
    probe_anchor_.place(position, follow_camera_.settings().yaw); // likewise: no sweep, fresh capture
    last_marble_centre_ = position; // the teleport crosses no line; the next tick sweeps from here
    probe_force_capture_ = true;
    taa_reset_ = true;
}

void TawGame::move_movers(double dt)
{
    // Where each mover is at the end of this tick: Jolt gives it the velocity to get there, so the marble on it is
    // carried. Every tick, dwelling or not: a kinematic body not moved keeps its velocity (A-051).
    const double end_time = static_cast<double>(mover_ticks_ + 1) * dt;
    const glm::quat upright{1.0f, 0.0f, 0.0f, 0.0f};
    for (const ActiveMover& m : movers_) {
        const glm::vec3 position = m.mover.position + mover_offset(m.mover, end_time);
        physics().move_kinematic(m.body, position, upright, static_cast<float>(dt));
        scene_.transform(m.entity) = {.position = position}; // whole: it may have been drawn falling (update_collapse())
    }
    for (const ActiveSpinner& s : spinners_) {
        const glm::quat rotation = spinner_rotation(s.spinner, end_time);
        physics().move_kinematic(s.body, s.spinner.position, rotation, static_cast<float>(dt));
        scene_.transform(s.entity) = {.position = s.spinner.position, .rotation = rotation}; // whole, as above
        if (s.peg_body) {
            physics().move_kinematic(*s.peg_body, s.spinner.position, rotation, static_cast<float>(dt));
        }
        for (const ActiveSpinner::RidingPeg& peg : s.pegs) {
            const kiln::Transform pose = riding_pose(s, peg, rotation);
            scene_.transform(peg.entity) = pose;
            pegs_[peg.index].position = pose.position; // for the sound of an impact
        }
    }
    ++mover_ticks_;
}

void TawGame::reset_movers()
{
    mover_ticks_ = 0;
    for (const ActiveMover& m : movers_) {
        physics().reset(m.body, m.mover.position + mover_offset(m.mover, 0.0), glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    }
    for (const ActiveSpinner& s : spinners_) {
        const glm::quat start = spinner_rotation(s.spinner, 0.0);
        physics().reset(s.body, s.spinner.position, start);
        if (s.peg_body) {
            physics().reset(*s.peg_body, s.spinner.position, start);
        }
    }
    draw_movers_in_place();
}

void TawGame::draw_movers_in_place()
{
    for (const ActiveMover& m : movers_) {
        scene_.teleport(m.entity, {.position = physics().position(m.body)});
    }
    for (const ActiveSpinner& s : spinners_) {
        const glm::quat rotation = physics().rotation(s.body);
        scene_.teleport(s.entity, {.position = s.spinner.position, .rotation = rotation});
        for (const ActiveSpinner::RidingPeg& peg : s.pegs) {
            const kiln::Transform pose = riding_pose(s, peg, rotation);
            scene_.teleport(peg.entity, pose);
            pegs_[peg.index].position = pose.position;
        }
    }
}

void TawGame::sync_marble()
{
    kiln::Transform& transform = scene_.transform(marble_);
    transform.position = physics().position(marble_body_);
    transform.rotation = physics().rotation(marble_body_);
}

void TawGame::tick(const kiln::TickContext& ctx)
{
    scene_.begin_tick();
    update_wind(ctx.dt);
    if (!menu_.open()) {
        update_creaks(ctx.dt);
    }

    // A benchmark or screenshot run takes no input but Esc: its views and the marble's rest must not be disturbed.
    const bool view_run = benchmark_.has_value();
    const kiln::Input in{.keyboard = ctx.keyboard, .gamepad = view_run ? nullptr : ctx.gamepad};
    // The controller in use was unplugged during a run: pause, under the menu.
    if (pad_used_last_ && in.gamepad != nullptr && in.gamepad->disconnected() && run_.state() == RunState::Running &&
        !menu_.open()) {
        menu_.open_menu();
        refresh_menu(ctx.control);
        rumble_.stop(); // not on to another controller
    }
    update_input_hints(in);
    // The mouse turns the camera in play; everywhere else it is free to point.
    const bool mouse_looks = options_.mouse_camera && !view_run && !menu_.open() && !flying_ &&
                             run_.state() != RunState::Finished && !(debug_ui_ && debug_ui_->open());
    window_.capture_pointer(mouse_looks);
    // Esc: in a view run it quits (as before); in play it opens/resumes the course menu instead (PLAN 10.3d).
    if (actions_.pressed(in, Action::Menu)) {
        if (view_run) {
            ctx.control.request_quit();
            return;
        }
        if (!menu_.open()) {
            menu_.open_menu();
            refresh_menu(ctx.control);
            rumble_.stop(); // a hit just before the pause doesn't shake on in the menu
        } else if (actions_.pressed(in, Action::MenuBack)) {
            menu_.back(); // Esc
        } else {
            menu_.close(); // Start
        }
    } else if (menu_.open() && actions_.pressed(in, Action::MenuBack)) {
        menu_.back();
        if (!menu_.open()) {
            return; // the button is used up: nothing below reads it this tick
        }
    }
    // Paused under the menu: no physics, movers or clock tick, and the rolling loop is muted. Only the menu (and
    // the debug panel's F1) reads input here.
    if (menu_.open()) {
        if (debug_ui_ && actions_.pressed(in, Action::ToggleDebug)) {
            debug_ui_->set_open(!debug_ui_->open());
        }
        // Alt+Enter is the fullscreen chord, latched the same tick its Return press lands: it must toggle fullscreen
        // here too, never activate the selected entry.
        if ((actions_.pressed(in, Action::ToggleFullscreen) || ctx.keyboard.alt_enter_pressed()) &&
            !window_.set_fullscreen(!window_.fullscreen_wanted())) {
            kiln::log::warn("Fullscreen toggle failed");
        }
        if (actions_.pressed(in, Action::MenuUp)) {
            menu_.move(-1, kCourses.size());
        }
        if (actions_.pressed(in, Action::MenuDown)) {
            menu_.move(1, kCourses.size());
        }
        if (actions_.pressed(in, Action::MenuPreviousTab)) {
            menu_.move_sideways(-1);
        }
        if (actions_.pressed(in, Action::MenuNextTab)) {
            menu_.move_sideways(1);
        }
        if (menu_.screen() == Menu::Screen::Marbles && actions_.pressed(in, Action::MenuLeft)) {
            menu_.move_sideways(-1);
        }
        if (menu_.screen() == Menu::Screen::Marbles && actions_.pressed(in, Action::MenuRight)) {
            menu_.move_sideways(1);
        }
        if (actions_.pressed(in, Action::MenuDelete)) {
            menu_.ask_delete();
        }
        // The mouse selects only when it moves (or a screen opens under it), so one lying still doesn't undo the keys.
        constexpr std::array kMenuActions{Action::MenuUp,      Action::MenuDown,   Action::MenuPreviousTab,
                                          Action::MenuNextTab, Action::MenuDelete, Action::Confirm,
                                          Action::MenuLeft,    Action::MenuRight};
        if (std::ranges::any_of(kMenuActions, [&](Action action) { return actions_.pressed(in, action); })) {
            menu_.forget_pointer();
        }
        const kiln::Pointer& pointer = window_.pointer();
        if (pointer.moved || pointer.clicked) {
            menu_.point(pointer.x, pointer.y);
        }
        const bool on_entry =
            (pointer.moved || pointer.clicked) && menu_.select_at(pointer.x, pointer.y, kCourses.size());
        const bool confirmed =
            pointer.clicked && !on_entry && menu_.click_at(pointer.x, pointer.y) == Menu::Kind::Delete;
        const bool entered = actions_.pressed(in, Action::Confirm) && !ctx.keyboard.alt_enter_pressed();
        if (entered || confirmed || (pointer.clicked && on_entry)) {
            const Menu::Choice choice = menu_.activate(kCourses.size(), progress_);
            switch (choice.kind) {
            case Menu::Kind::Resume:
                menu_.close();
                break;
            case Menu::Kind::Courses:
                menu_.enter_courses(course_index_);
                if (on_tutorial()) {
                    menu_.select(0);
                }
                break;
            case Menu::Kind::Controls:
                menu_.enter(Menu::Screen::Controls);
                break;
            case Menu::Kind::Tutorial: {
                const auto directory = levels_directory();
                if (!directory) {
                    menu_.set_error("levels directory: " + directory.error());
                } else if (on_tutorial() || load_course_file(*directory / kTutorialFile, ctx.control)) {
                    menu_.close();
                }
                break;
            }
            case Menu::Kind::Settings:
                menu_.enter(Menu::Screen::Settings);
                break;
            case Menu::Kind::Restart:
                menu_.close();
                restart_run();
                break;
            case Menu::Kind::Ghost:
                toggle_ghost(); // the menu stays open on the flipped entry
                break;
            case Menu::Kind::Animations:
                toggle_animations();
                break;
            case Menu::Kind::Rumble:
                toggle_rumble(); // likewise
                break;
            case Menu::Kind::Marbles:
                menu_.enter(Menu::Screen::Marbles);
                if (const NamedMarble* named = named_marble(marble_seed_)) {
                    menu_.select(static_cast<std::size_t>(named - kNamedMarbles.data()));
                }
                break;
            case Menu::Kind::Marble:
                pick_marble(choice.index); // the menu stays open on it, now marked
                break;
            case Menu::Kind::Random:
                menu_.generated().difficulty = static_cast<std::uint8_t>(choice.index + 1);
                if (generate_new_course(ctx.control)) {
                    menu_.close();
                }
                break;
            case Menu::Kind::Saved:
                if (choice.index < saved_courses_.size() && load_course_file(saved_courses_[choice.index], ctx.control)) {
                    menu_.close();
                }
                break;
            case Menu::Kind::Delete:
                delete_saved_course(choice.index, ctx.control);
                break;
            case Menu::Kind::None: // a locked course: only looked at
                break;
            case Menu::Kind::Save:
                save_course(ctx.control);
                break;
            case Menu::Kind::Quit:
                ctx.control.request_quit();
                return;
            case Menu::Kind::Course: {
                const bool already = course_index_.has_value() && *course_index_ == choice.index;
                if (already || change_course(choice.index, ctx.control)) {
                    menu_.close();
                }
                break;
            }
            }
        }
        if (menu_.open()) {
            if (course_shot_new_) {
                refresh_menu(ctx.control);
            }
            load_saved_picture(ctx.control);
        }
        mute_loops();
        update_rumble(ctx.gamepad, static_cast<float>(ctx.dt)); // only the Rumble entry's sample thump
        return;
    }
    // Finished: Enter loads the next course (after the last, the menu is for picking one; PLAN 10.3d). A failed
    // load opens the menu on its error instead of failing silently.
    if (!view_run && run_.state() == RunState::Finished && actions_.pressed(in, Action::Confirm) &&
        !ctx.keyboard.alt_enter_pressed() && (on_tutorial() || next_course_open())) {
        if (!change_course(on_tutorial() ? 0 : *course_index_ + 1, ctx.control)) {
            menu_.open_keep_error(Menu::Screen::Courses);
            refresh_menu(ctx.control);
        }
        return;
    }
    // On a generated course, another one: at any time with its own key, after the finish with Enter too.
    const bool enter_next = run_.state() == RunState::Finished && actions_.pressed(in, Action::Confirm) &&
                            !ctx.keyboard.alt_enter_pressed();
    if (!view_run && on_generated_course() && (enter_next || actions_.pressed(in, Action::NewCourse))) {
        if (!generate_another_course(ctx.control)) {
            menu_.open_keep_error(Menu::Screen::Random);
            refresh_menu(ctx.control);
        }
        return;
    }
    const bool input = !view_run;
    if (input && actions_.pressed(in, Action::ToggleFly)) {
        flying_ = !flying_;
        if (flying_) {
            // Start where the follow camera is, so toggling doesn't jump.
            const kiln::Camera follow = follow_camera_.interpolated(1.0f);
            fly_camera_.place(follow.position, follow_camera_.settings().yaw, follow_camera_.pitch());
        }
        taa_reset_ = true; // back to the follow camera is a cut
        kiln::log::info("{} camera", flying_ ? "Fly" : "Follow");
    }
    // Alt+Enter arrives latched from the event pump (Alt may be up again by tick time); F11 takes the same path.
    // Toggle from fullscreen_wanted(): the pending target during an async configure, else the reported state
    // (so a window-manager exit fullscreen is picked up on the next press instead of toggling the wrong way).
    if (input && (actions_.pressed(in, Action::ToggleFullscreen) || ctx.keyboard.alt_enter_pressed()) &&
        !window_.set_fullscreen(!window_.fullscreen_wanted())) {
        kiln::log::warn("Fullscreen toggle failed");
    }
    if (flying_ && input) {
        const kiln::FlyInput fly{
            .move = {actions_.axis(in, Action::FlyLeft, Action::FlyRight),
                     actions_.axis(in, Action::FlyDown, Action::FlyUp),
                     actions_.axis(in, Action::FlyBack, Action::FlyForward)},
            .turn = actions_.axis(in, Action::FlyTurnRight, Action::FlyTurnLeft),
            .look = actions_.axis(in, Action::FlyLookDown, Action::FlyLookUp),
            .fast = actions_.held(in, Action::FlyFast),
        };
        fly_camera_.update(fly, static_cast<float>(ctx.dt));
    }
    if (input && debug_ui_ && actions_.pressed(in, Action::ToggleDebug)) {
        debug_ui_->set_open(!debug_ui_->open());
    }
    if (input && actions_.pressed(in, Action::Screenshot)) {
        manual_shot_wanted_ = true; // the next rendered frame is captured (render())
    }
    if (input && actions_.pressed(in, Action::Reset)) {
        restart_run();
    }
    // After a restart, before the step: every tick that steps with tuned dynamics marks the run, a value tuned while
    // the menu was open included (G-108).
    if (marble_tuning_ != level_marble_ && run_.state() != RunState::Finished) {
        run_tuned_ = true;
    }

    // WASD, the D-pad and the stick roll the marble in screen directions (G-014), together no harder than one of them
    // (camera_relative()). Not while flying: then the keys move and turn the camera.
    // Not after the finish either: the marble coasts to rest under the locked camera until R or Enter.
    const bool finished = run_.state() == RunState::Finished;
    // Turned before the push, so both use the same heading. While flying, the arrows are the fly camera's.
    if (!flying_ && input && !finished) {
        const glm::vec2 stick = in.gamepad != nullptr ? in.gamepad->right_stick() : glm::vec2{0.0f};
        const kiln::Pointer& mouse = window_.pointer();
        camera_turn_.update({.turn = stick.x + actions_.axis(in, Action::TurnLeft, Action::TurnRight),
                             .tilt = stick.y + actions_.axis(in, Action::LookDown, Action::LookUp),
                             .look_right = mouse_looks ? mouse.dx * kMouseTurn : 0.0f,
                             .look_up = mouse_looks ? -mouse.dy * kMouseTurn : 0.0f,
                             .recentre = actions_.pressed(in, Action::Recentre)},
                            static_cast<float>(ctx.dt));
        follow_camera_.settings().yaw = camera_turn_.yaw();
        follow_camera_.settings().tilt = camera_turn_.tilt();
        constexpr float kTurned = 0.5f; // radians: more than a mouse brushed by accident
        lessons_.recentred = lessons_.recentred || (lessons_.turned && actions_.pressed(in, Action::Recentre));
        lessons_.turned = lessons_.turned || std::abs(camera_turn_.yaw() - camera_defaults_.yaw) > kTurned;
    }
    bool pushing = false;
    if (!flying_ && input && !finished) {
        glm::vec2 roll{actions_.axis(in, Action::RollLeft, Action::RollRight),
                       actions_.axis(in, Action::RollBack, Action::RollForward)};
        if (in.gamepad != nullptr) {
            roll += in.gamepad->stick();
        }
        if (roll != glm::vec2{0.0f}) {
            pushing = true;
            run_.pushed();
            constexpr float kRolled = 1.5f; // metres
            lessons_.rolled =
                lessons_.rolled || glm::distance(physics().position(marble_body_), spawn_position_) > kRolled;
            const glm::vec2 direction =
                guided_push(wires_, physics().position(marble_body_), camera_relative(roll, follow_camera_.settings().yaw));
            const std::optional<Ground> ground = ground_contact(physics(), marble_body_);
            const Push p = push(direction, marble_mass_, relative_velocity(physics(), marble_body_, ground),
                                physics().angular_velocity(marble_body_), ground.has_value(), marble_tuning_);
            physics().add_force(marble_body_, p.force);
            physics().add_torque(marble_body_, p.torque);
        }
    }
    // A press waits only while jumping is possible: flying, or with the jump off, drops it.
    if (flying_ || !input || finished || marble_tuning_.jump_height <= 0.0f) {
        jump_.block();
    } else if (jump_.update(physics(), marble_body_, actions_.pressed(in, Action::Jump), static_cast<float>(ctx.dt),
                            marble_tuning_.jump_height)) {
        run_.pushed();
        lessons_.jumped = true;
    }

    // Letting go brakes the marble on the flat (G-013).
    apply_rolling_resistance(physics(), marble_body_, marble_mass_, static_cast<float>(ctx.dt), !pushing,
                             marble_tuning_);
    drag_round(physics(), marble_body_, static_cast<float>(ctx.dt), marble_tuning_.disk_drag);
    move_movers(ctx.dt);
    update_collapse(static_cast<float>(ctx.dt));
    const glm::vec3 velocity_before = physics().linear_velocity(marble_body_); // after a respawn: no false knock
    const auto step_start = std::chrono::steady_clock::now();
    physics().step(static_cast<float>(ctx.dt));
    if (const std::optional<glm::vec3> held = held_marble_ ? held_marble_ : parked_marble_; held.has_value()) {
        // Benchmark views keep the marble on its spot (a view on a slope would roll away); movers still move.
        physics().reset(marble_body_, *held, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    }
    const auto step_time = std::chrono::steady_clock::now() - step_start;
    const std::optional<std::size_t> kicked =
        kick_off_bumpers(physics(), marble_body_, velocity_before, bumpers_, marble_tuning_.bumper_kick);
    if (kicked) {
        bumper_draws_[*kicked].since_hit = 0.0f;
        const glm::vec3 centre = physics().position(marble_body_);
        const glm::vec3 post = bumpers_[*kicked].position;
        const glm::vec3 off = glm::normalize(glm::vec3{centre.x - post.x, 0.0f, centre.z - post.z}); // never on its axis
        particles_.emit(kBumperSparks, centre - (kMarbleRadius * off), 1.5f * off + glm::vec3{0.0f, 1.0f, 0.0f});
    }
    update_bumpers(static_cast<float>(ctx.dt));
    particles_.update(static_cast<float>(ctx.dt));
    update_pickups(ctx.dt);
    step_time_total_ += step_time;
    step_time_max_ = std::max(step_time_max_, step_time);
    if (++step_count_ == kStepReportTicks) {
        using Micro = std::chrono::duration<double, std::micro>;
        kiln::log::info("Physics: {:.1f} us per step on average, {:.1f} us at most",
                        Micro{step_time_total_}.count() / step_count_, Micro{step_time_max_}.count());
        step_time_total_ = {};
        step_time_max_ = {};
        step_count_ = 0;
    }
    sync_marble();
    update_rolling_sound(static_cast<float>(ctx.dt));
    update_turning_sounds(ctx.dt);
    update_whooshes(ctx.dt);
    update_impact(velocity_before, kicked.has_value(), static_cast<float>(ctx.dt));
    update_rumble(view_run ? nullptr : ctx.gamepad, static_cast<float>(ctx.dt));
    run_.tick(ctx.dt);

    const glm::vec3 position = scene_.transform(marble_).position;
    bool respawned = false;
    if (run_.state() == RunState::Running && course_index_.has_value()) {
        // Only shipped courses have ghosts (and a recorder reserved at their load). Before the fall check: a fall's last samples show the marble dropping, the respawn's first is a cut.
        ghost_recorder_.record(run_.seconds(), position, scene_.transform(marble_).rotation);
    }
    update_ghost(ctx.dt);
    // A benchmark view holds the marble where the view puts it, even below the kill height: no respawn.
    if (!held_marble_.has_value() && (position.y < kill_height_ || parked_marble_.has_value())) {
        if (finished) {
            // After the finish the marble isn't respawned (R restarts, Enter goes on): it is parked below the course,
            // out of the locked camera's view, instead of falling forever.
            if (!parked_marble_) {
                parked_marble_ = position;
                physics().reset(marble_body_, position, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
            }
        } else {
            kiln::log::info("Marble fell off at ({:.2f}, {:.2f}, {:.2f}): respawn", position.x, position.y,
                            position.z);
            run_.fell();
            face_course();
            respawn(respawn_position());
            reset_collapse();
            lose_pickups();
            ghost_recorder_.cut();
            respawned = true;
        }
    } else {
        if (!finished) {
            // Once finished the follow camera stays where it was on the finishing tick (render() draws it at
            // alpha 1): locked on the goal, no further framing or zoom.
            follow_camera_.update(position, static_cast<float>(ctx.dt), physics().linear_velocity(marble_body_));
        }
        probe_anchor_.update(position, follow_camera_.settings().yaw, static_cast<float>(ctx.dt));
        take_pickups(position); // before the checkpoints, which keep what is taken by then
        // Swept from the last tick's centre (PLAN 10.8a): no speed skips a line. A held marble (a view) crosses none.
        for (std::size_t i = 0; i < checkpoints_.size() && last_marble_centre_.has_value(); ++i) {
            const auto index = static_cast<std::uint32_t>(i);
            if (!crosses_line(checkpoints_[i], *last_marble_centre_, position, kMarbleRadius) ||
                run_.state() == RunState::Finished) {
                continue;
            }
            if (run_.reach_checkpoint(index, may_skip_checkpoints())) {
                if (collapses()) {
                    collapse_clock_.reach(checkpoint_falls_[i],
                                          i + 1 < checkpoint_falls_.size() ? checkpoint_falls_[i + 1] : kNeverFalls);
                }
                camera_turn_.aim(heading_over(checkpoints_[i], *last_marble_centre_, position));
                keep_pickups();
                play_cue(checkpoint_sound_, sound_tuning_.checkpoint_gain);
                ghost_recorder_.reach_checkpoint(index, run_.seconds());
                kiln::log::info("Checkpoint {} of {}", i + 1, checkpoints_.size());
            }
        }
        // The finish is a line too, swept like the checkpoints (PLAN 10.8a).
        if (goal_ && last_marble_centre_ &&
            crosses_line(*goal_, *last_marble_centre_, position, kMarbleRadius) &&
            run_.finish(may_skip_checkpoints() ? 0 : checkpoints_.size())) {
            finish_seconds_ = 0.0;
            finish_stars_ = hud_stars();
            play_cue(finish_sound_, sound_tuning_.finish_gain);
            if (run_tuned_ || layout_changed_) {
                // previous_best_ stays empty: a tuned run's card shows no split, and a changed file's saved best is
                // another layout's.
                kiln::log::info("Finish not saved: {}", run_tuned_ ? "the marble was tuned (debug panel) during the run"
                                                                   : "the course file changed since startup");
            } else if (course_index_.has_value() && !options_.benchmark && !options_.screenshots) {
                previous_best_ = progress_.course(*course_index_).best_seconds;
                new_best_ = progress_.record_finish(*course_index_, run_.seconds(), run_.falls());
                progress_.record_stars(*course_index_, taken_stars());
                new_stars_ = static_cast<std::size_t>(
                    std::ranges::count_if(pickups_, [](const ActivePickup& star) { return star.taken && !star.found; }));
                // On the finishing tick (PLAN 10.3e). A best that didn't reach the disk gets no ghost either: the
                // ghost on disk stays the saved best's run (PLAN 10.7).
                if (save_progress_now()) {
                    if (new_best_) {
                        save_ghost();
                    } else {
                        reconcile_ghost(); // the save may have recovered a best (or merged another instance's)
                    }
                }
            }
            kiln::log::info("Level complete: '{}' in {:.2f} s, {} fall(s)", level_name_, run_.seconds(), run_.falls());
        }
    }
    // After a fall, respawn() already put the last centre on the respawn point; a held view marble has none.
    if (held_marble_.has_value()) {
        last_marble_centre_.reset();
    } else if (!respawned) {
        last_marble_centre_ = position;
    }
    update_lines(ctx.dt);
    flag_seconds_ += ctx.dt;
    sway_flags();
    update_title();
}

void TawGame::sway_flags()
{
    // Only about the pole's axis: the flag's edge stays on the pole. (Tilting it about any other axis slides that edge
    // off the pole; the cloth's own bend is its ripple, in the vertex shader.)
    for (const SwayingFlag& flag : flags_) {
        scene_.transform(flag.entity).rotation =
            flag.facing * glm::angleAxis(flag_sway(flag_seconds_, flag.phase), glm::vec3{0.0f, 1.0f, 0.0f});
    }
}

void TawGame::update_lines(double dt)
{
    for (std::size_t i = 0; i < checkpoint_draws_.size(); ++i) {
        ChangingDraw& draw = checkpoint_draws_[i];
        const glm::vec3 color = run_.taken(i / kCheckpointDraws) ? kFlagGreen : kFlagRed;
        if (glm::vec3{draw.renderer.color} != color) {
            draw.renderer.color = glm::vec4{color, 1.0f};
            scene_.set_mesh_renderer(draw.entity, draw.renderer); // in place: no allocation
        }
    }
    finish_seconds_ += dt;
}

void TawGame::update_input_hints(const kiln::Input& input) noexcept
{
    // Asked for only where they show.
    const bool used = input.gamepad != nullptr && input.gamepad->used();
    if (input.gamepad == nullptr || !input.gamepad->connected()) {
        pad_hints_ = kAnyPadHints;
    } else if (used || menu_.open()) {
        pad_hints_ = {.roll = kAnyPadHints.roll,
                      .jump = input.gamepad->button_name(kiln::PadButton::South),
                      .look = kAnyPadHints.look,
                      .recentre = kAnyPadHints.recentre,
                      .restart = input.gamepad->button_name(kiln::PadButton::North),
                      .next = input.gamepad->button_name(kiln::PadButton::South),
                      .menu = input.gamepad->button_name(kiln::PadButton::Start),
                      .back = input.gamepad->button_name(kiln::PadButton::East),
                      .next_tab = input.gamepad->button_name(kiln::PadButton::RightShoulder),
                      .remove = input.gamepad->button_name(kiln::PadButton::West)};
    }
    if (used) {
        pad_used_last_ = true;
        input_hints_ = pad_hints_;
    } else if (pad_used_last_ &&
               (input.keyboard.any_pressed() || input.gamepad == nullptr || input.gamepad->disconnected())) {
        pad_used_last_ = false;
        input_hints_ = {};
    }
}

void TawGame::update_title()
{
    std::array<char, std::tuple_size_v<decltype(title_)>> text{};
    // The tutorial has no clock to show.
    const std::string_view title = on_tutorial() ? std::string_view{"Taw · Tutorial"}
                                                 : format_run_title(text, level_name_, run_, input_hints_);
    if (title == std::string_view{title_.data(), title_length_}) {
        return;
    }
    std::ranges::copy(title, title_.begin());
    title_length_ = title.size();
    window_.set_title(title);
}

void TawGame::draw_tutorial(glm::vec3 marble)
{
    if (menu_.open()) {
        return;
    }
    if (run_.state() == RunState::Finished) {
        draw_tutorial_finish(*ui_, input_hints_);
        return;
    }
    const auto distance = [&](const Prompt& prompt) { return glm::distance(marble, prompt.position); };
    const Prompt& nearest = *std::ranges::min_element(prompts_, {}, distance);
    if (distance(nearest) < nearest.radius) {
        draw_prompt(*ui_, nearest.teaches, lessons_, input_hints_);
    }
}

bool TawGame::render(const kiln::FrameContext& ctx)
{
    const bool drawn = render_frame(ctx);
    // Wherever render_frame() returned: the renderer's capture work (readback buffer, pixel copy) may have run in
    // begin_frame() of a frame that then drew nothing, so it is read here, once per call.
    if (renderer_.take_capture_work()) {
        ctx.control.mark_one_off();
    }
    return drawn;
}

bool TawGame::render_frame(const kiln::FrameContext& ctx)
{
    if (renderer_.failed()) {
        ctx.control.request_quit();
        return false;
    }
    const std::optional<kiln::GpuFrameTimes> gpu = renderer_.take_gpu_times();
    if (gpu) {
        ctx.stats.set_gpu_pass_names(kiln::Renderer::kGpuPassNames); // two string_views: cheap per frame
        ctx.stats.record_gpu_time(std::chrono::duration<double>{gpu->total});
        ctx.stats.record_gpu_pass_times(gpu->passes);
    }
    if (benchmark_) {
        Benchmark& benchmark = *benchmark_;
        step_benchmark(benchmark, ctx, gpu ? &*gpu : nullptr);
        if (benchmark.finished()) {
            return false; // the report is out and quit requested: no further frame can change it, or fail it
        }
    }

    time_ += ctx.frame_dt; // before begin_frame(): a skipped frame's time still counts
    // Tagged so the benchmark knows which of its frames each GPU measurement describes when it arrives.
    auto frame = renderer_.begin_frame(benchmark_ ? benchmark_->frame_tag() : 0);
    if (!frame) {
        benchmark_interrupted_ = benchmark_.has_value(); // the frame just counted was never rendered
        return false;
    }

    const glm::vec3 marble = scene_.interpolated(marble_, ctx.alpha).position;
    // After the finish and under the menu the follow camera no longer ticks (tick()): its current state, not a blend, is
    // the view.
    const float follow_alpha = run_.state() == RunState::Finished || menu_.open() ? 1.0f : ctx.alpha;
    const kiln::Camera camera =
        flying_ ? fly_camera_.interpolated(ctx.alpha) : follow_camera_.interpolated(follow_alpha);
    if (handle_captures(camera, marble)) {
        ctx.control.mark_one_off(); // the PNG write, its path and log line allocate; a frame now and then, not each one
    }
    const float aspect = static_cast<float>(frame->extent.width) / static_cast<float>(frame->extent.height);
    last_width_ = frame->extent.width;
    last_height_ = frame->extent.height;
    const std::array occluders{kiln::SunOccluder{.centre = marble,
                                                 .radius = kMarbleRadius,
                                                 .transmittance = marble_tint_,
                                                 .ior = kGlassIor,
                                                 .softness = kMarbleShadowSoftness,
                                                 .contents = marble_contents_}};
    // The reflection probe (PLAN 10.2g), which the marble's glass shows where the screen can't: captured at the desc's
    // cadence (every 3rd frame by default, main.cpp), forced on level load, respawn/teleport and marble look change.
    // The frame data carries the fixed parallax box every frame, and the anchor of the cube the main view samples: on a
    // capture frame that of the capture being recorded, on other frames the last one's. Before the first capture the
    // probe is disabled, for a single frame at most.
    const kiln::ReflectionProbe& probe = renderer_.reflection_probe();
    ++frames_since_probe_capture_;
    const bool capture_probe =
        probe_capture_due(frames_since_probe_capture_, probe.capture_interval_frames(), probe_force_capture_);
    kiln::FrameData frame_data =
        kiln::make_frame_data(camera, aspect, kSun, static_cast<float>(time_), shadow_bounds_, occluders,
                              {.centre = marble,
                               .radius = kNearShadowRadius,
                               .map_size = renderer_.shadow_map_size()});
    // Temporal anti-aliasing (PLAN 10.2k): once per rendered frame (not per set_frame_data(), which the probe
    // failure path below repeats), jitter the projection and reproject from the last frame's unjittered matrix.
    if (std::exchange(taa_reset_, false)) {
        renderer_.reset_temporal_history();
        previous_view_projection_.reset();
        previous_jitter_.reset();
        previous_ripple_clock_.reset();
        motion_history_.reset(); // teleports never streak: every object's previous model is its current one
        taa_frame_ = 0;
    }
    const float ripple_clock = flag_ripple_clock(flag_seconds_);
    frame_data.time.y = ripple_clock;
    frame_data.time.z = previous_ripple_clock_.value_or(ripple_clock);
    const glm::mat4 unjittered_view_projection = frame_data.view_projection;
    if (renderer_.taa_samples() > 1) {
        const glm::vec2 jitter = kiln::temporal_jitter(taa_frame_++, frame->extent.width, frame->extent.height);
        kiln::apply_temporal_jitter(frame_data, jitter, previous_view_projection_.value_or(unjittered_view_projection),
                                    previous_jitter_.value_or(jitter));
        previous_jitter_ = jitter;
    }
    previous_view_projection_ = unjittered_view_projection;
    frame_data.probe_box_centre =
        glm::vec4{probe_box_centre_, static_cast<float>(std::max(probe.mip_levels(), 1u) - 1u)};
    frame_data.probe_box_half_extents = glm::vec4{probe_box_half_extents_, 0.0f};
    frame_data.probe_position = capture_probe
                                    ? glm::vec4{probe_anchor_.interpolated(ctx.alpha), kiln::kProbeFlagEnabled}
                                    : probe_last_capture(probe.captured(), probe.capture_position());
    renderer_.set_frame_data(*frame, frame_data);

    // The draw list lives in the frame arena: no heap allocation once warmed up. The glass marble is left out of the
    // shadow map (it's the sun occluder above).
    std::pmr::vector<kiln::MeshDraw> draws{ctx.arena.resource()};
    kiln::append_mesh_draws(scene_, ctx.alpha, draws, &motion_history_);
    renderer_.draw_shadows(*frame, draws);
    // After the shadow map (the capture reuses it), before the scene.
    if (capture_probe) {
        if (renderer_.capture_reflection_probe(*frame, draws, glm::vec3{frame_data.probe_position})) {
            frames_since_probe_capture_ = 0;
            probe_force_capture_ = false;
        } else {
            // The capture did not happen (face frame-data upload failed), but the frame data already describes it:
            // restore the last completed one's anchor, or disable the probe if there is none, so the main view never
            // samples the previous cube from the wrong place. The capture stays due (and forced, if it was).
            frame_data.probe_position = probe_last_capture(probe.captured(), probe.capture_position());
            renderer_.set_frame_data(*frame, frame_data);
        }
    }
    // The ghost joins after the shadow map and the probe, so it casts no shadow, tints no sun transmittance and
    // shows in no reflection; first in the list, so the marble's transparent draw (no depth write) covers it.
    if (const std::optional<kiln::MeshDraw> ghost = ghost_draw(ctx.alpha)) {
        draws.insert(draws.begin(), *ghost);
    }
    if (options_.ambient_occlusion) {
        renderer_.draw_ambient_occlusion(*frame, draws);
    }
    renderer_.begin_scene(*frame, glm::vec4{0.0f, 0.0f, 0.0f, 1.0f}); // fully covered by the sky
    renderer_.draw_sky(*frame);
    renderer_.draw_meshes(*frame, draws); // opaque: wood, steel pegs, spheres
    renderer_.capture_scene_color(*frame);
    renderer_.draw_meshes(*frame, draws); // transparent: the glass marble, refracting the copy
    renderer_.end_scene(*frame);
    renderer_.draw_motion_vectors(*frame, draws); // the marble, movers and spinners: TAA by their own motion
    renderer_.draw_particles(*frame, particles_.sprites());
    // Overlays in the order they stack: the game's own UI (HUD) first, then the debug panel on top (PLAN 10.3b/c).
    std::array<kiln::OverlayDraw, 2> overlays{};
    std::size_t overlay_count = 0;
    if (ui_) {
        const bool atlas_rebuilt = ui_->begin_frame(frame->extent);
        if (atlas_rebuilt) {
            ctx.control.mark_one_off(); // rare height change: the font atlas rebuild allocates
        }
        // The finish card and the menu both sit in the middle: the open menu replaces the card.
        const bool card_under_menu = menu_.open() && run_.state() == RunState::Finished;
        if (hud_visible_ && !card_under_menu) {
            const HudFinish finish{
                .enter_next = next_course_open() || on_generated_course(),
                .previous_best = previous_best_,
                .new_best = new_best_,
                .tuned = run_tuned_,
                // Only a run that counts earns one: not tuned, on the layout read at startup.
                .medals = course_index_ && *course_index_ < menu_courses_.size() && !run_tuned_ && !layout_changed_
                              ? menu_courses_[*course_index_].medals
                              : std::nullopt,
                .stars = finish_stars_,
                .new_stars = new_stars_,
                .seconds = settings_.animations ? finish_seconds_ : kConfettiSeconds,
                .keys = input_hints_,
            };
            std::array<HudSplit, kGhostMaxCheckpoints + 1> splits{};
            if (on_tutorial()) {
                draw_tutorial(marble);
            } else {
                draw_hud(*ui_, level_name_, run_, finish, hud_splits(splits), hud_stars());
            }
        }
        if (menu_.open()) {
            menu_.draw(*ui_, {.courses = menu_courses_,
                              .current = course_index_,
                              .tutorial = on_tutorial(),
                              .progress = progress_,
                              .ghost = settings_.ghost,
                              .rumble = settings_.rumble,
                              .animations = settings_.animations,
                              .dt = settings_.animations ? std::optional{static_cast<float>(ctx.frame_dt)} : std::nullopt,
                              .marble = named_marble(marble_seed_) != nullptr
                                            ? std::optional<std::size_t>{marble_seed_ - kNamedMarbleFirst}
                                            : std::nullopt,
                              .keys = input_hints_,
                              .pad = pad_hints_});
        }
        if (options_.ui_preview && (options_.screenshots || options_.benchmark)) {
            draw_ui_preview(*ui_, *options_.ui_preview, level_name_, menu_courses_);
        }
        if (!ui_->empty()) {
            overlays[overlay_count++] = ui_->overlay();
        }
    }
    const std::span<const kiln::OverlayDraw> debug_overlays = build_debug_panel(ctx, marble);
    if (!debug_overlays.empty()) { // the array has room for both
        overlays[overlay_count++] = debug_overlays[0];
    }
    renderer_.end_frame(*frame, std::span{overlays}.first(overlay_count));
    if (renderer_.failed()) {
        return false; // a failed submit drew nothing
    }
    motion_history_.commit(); // this frame was submitted: its models are the next frame's previous ones
    previous_ripple_clock_ = ripple_clock;
    return true;
}

std::span<const kiln::OverlayDraw> TawGame::build_debug_panel(const kiln::FrameContext& ctx, glm::vec3 marble_centre)
{
    if (!debug_ui_ || !debug_ui_->open()) {
        return {};
    }
    debug_ui_->begin_frame();
    const DebugReadout readout{.frame = ctx.stats.last(),
                               .gpu_passes = ctx.stats.gpu_pass_names(),
                               .level = level_name_,
                               .marble_position = marble_centre,
                               .marble_velocity = physics().linear_velocity(marble_body_),
                               .grounded = ground_contact(physics(), marble_body_).has_value(),
                               .marble_seed = marble_seed_,
                               .run_seconds = run_.seconds(),
                               .falls = run_.falls(),
                               .checkpoint = run_.checkpoint(),
                               .flying = flying_};
    draw_debug_panel(readout, DebugTunables{.marble = &marble_tuning_,
                                            .marble_defaults = level_marble_,
                                            .sound = &sound_tuning_,
                                            .rumble = &rumble_tuning_,
                                            .collapse = collapses() ? &collapse_tuning_ : nullptr,
                                            .collapse_defaults = level_collapse_,
                                            .camera = &follow_camera_.settings(),
                                            .camera_defaults = camera_defaults_,
                                            .ambient_occlusion = &options_.ambient_occlusion,
                                            .hud = &hud_visible_});
    debug_ui_->end_frame();
    overlays_[0] = debug_ui_->overlay();
    return overlays_;
}

std::span<const HudSplit> TawGame::hud_splits(std::span<HudSplit, kGhostMaxCheckpoints + 1> buffer) const noexcept
{
    // The recorder keeps the first crossing of each checkpoint this run, as the ghost does (negative: never).
    const auto time_at = [](std::span<const double> times, std::size_t i) {
        return i < times.size() && times[i] >= 0.0 ? std::optional{times[i]} : std::nullopt;
    };
    // One run's pace: a ghost kept from before a best that couldn't be saved gives no times beside that best.
    const CourseProgress best = course_index_ ? progress_.course(*course_index_) : CourseProgress{}; // else no best to pace against
    const bool ghost_is_best = course_index_ && ghost_ && best.best_seconds == ghost_->seconds && best.best_falls == ghost_->falls;
    const std::size_t count = std::min(checkpoints_.size(), kGhostMaxCheckpoints);
    for (std::size_t i = 0; i < count; ++i) {
        const bool taken = run_.taken(i);
        buffer[i] = {.taken = taken,
                     .best = ghost_is_best ? time_at(ghost_->checkpoint_seconds, i) : std::nullopt,
                     .run = taken ? time_at(ghost_recorder_.run().checkpoint_seconds, i) : std::nullopt};
    }
    // A best from before the course's file changed is another layout's: no pace to follow (as the ghost, ghost_path()).
    buffer[count] = {.best = layout_changed_ ? std::nullopt : best.best_seconds,
                     .run = std::nullopt};
    return buffer.first(count + 1);
}

void TawGame::show_view(const View& view)
{
    // Like respawn(), at the view's spot: the marble at rest, every camera and the probe cut there, not swept.
    const glm::vec3 marble = view.marble + glm::vec3{0.0f, kMarbleRadius, 0.0f};
    physics().reset(marble_body_, marble, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    held_marble_ = marble;
    parked_marble_.reset();
    scene_.teleport(marble_, kiln::Transform{.position = marble, .scale = glm::vec3{kMarbleRadius}});
    follow_camera_.place(marble);
    probe_anchor_.place(marble, follow_camera_.settings().yaw);
    probe_force_capture_ = true;
    taa_reset_ = true;
    reset_movers(); // movers and spinners start each view from their run-time-0 pose
    // And from a fresh run: no checkpoint flag left green by an earlier view, so a view looks the same run alone
    // (--view) or after others. A held marble never crosses a checkpoint line, so every flag stays red.
    run_.restart();
    reset_collapse();
    reset_pickups();
    last_marble_centre_.reset();
    update_lines(0.0); // now, not on the next tick: a frame rendered before it must not show the old flags
    flag_seconds_ = 0.0; // the flags sway from the same start in every view, like the movers
    sway_flags();
    // FlyCamera angles: yaw 0 looks along -Z and positive turns left (towards -X); positive pitch looks up.
    const glm::vec3 direction = glm::normalize(view.target - view.camera);
    flying_ = true;
    fly_camera_.place(view.camera, std::atan2(-direction.x, -direction.z), std::asin(direction.y));
}

void TawGame::drop_view_capture() noexcept
{
    if (capture_for_ == CaptureFor::View) {
        capture_for_ = CaptureFor::None;
    }
    shots_written_ = 0;
    shots_missing_ = 0;
}

bool TawGame::handle_captures(const kiln::Camera& camera, glm::vec3 marble_centre)
{
    // A capture arrives kFramesInFlight frames after the frame it copies; this many frames without one means it
    // failed (logged by the renderer) and won't come.
    constexpr std::uint32_t kCaptureWaitFrames = 2 * kiln::Renderer::kFramesInFlight + 4;
    std::optional<kiln::CapturedImage> image = renderer_.take_capture(); // taken even unawaited: frees it
    bool one_off = false; // the renderer's own capture work is reported by render() (take_capture_work())
    if (image && capture_for_ == CaptureFor::View && image->tag != capture_tag_) {
        image.reset(); // begun before a restart: not this view's image
    }
    const bool gave_up = capture_for_ != CaptureFor::None && !image && ++capture_wait_frames_ > kCaptureWaitFrames;
    if (gave_up) {
        kiln::log::warn("Screenshot: the capture never arrived");
    }
    if (capture_for_ == CaptureFor::Course && (image || gave_up)) {
        capture_for_ = CaptureFor::None;
        course_shot_new_ = image.has_value();
        course_shot_ = std::move(image); // kept whole: shrinking it now would be felt in play
        return true;
    }
    if (capture_for_ != CaptureFor::None && (image || gave_up)) {
        one_off = true;
        const CaptureFor what = std::exchange(capture_for_, CaptureFor::None);
        std::filesystem::path path;
        if (what == CaptureFor::Manual) {
            path = options_.shots_root / "manual" / manual_shot_name(std::chrono::system_clock::now());
        } else if (benchmark_ && !view_shots_dir_.empty()) { // a view capture comes only from a view run (empty: timing only)
            const std::size_t view = benchmark_->view();
            path = view_shots_dir_ / (options_.shot ? std::string{"shot.png"} : view_shot_name(view, views_[view].name));
        }
        bool saved = false;
        if (image && !path.empty()) {
            const kiln::PixelsView pixels{
                .width = image->width, .height = image->height, .bgra = image->bgra, .pixels = image->pixels};
            if (what == CaptureFor::Manual && is_link(path.parent_path())) {
                // saving (and then pruning) would happen in the link's target, which may hold the user's own shots
                kiln::log::warn("Screenshot: '{}' is a link; move it away", kiln::to_utf8(path.parent_path()));
            } else if (auto written = kiln::save_png(path, pixels); written) {
                saved = true;
                kiln::log::info("Screenshot: '{}' ({}x{})", path.string(), image->width, image->height);
                if (what == CaptureFor::Manual) {
                    prune_shots(path.parent_path(), kMaxManualShots); // after the save: a failed one deletes nothing
                }
            } else {
                kiln::log::warn("Screenshot: {}", written.error());
            }
        }
        if (what == CaptureFor::View && benchmark_) {
            ++(saved ? shots_written_ : shots_missing_);
            benchmark_->capture_done();
        }
    }
    if (manual_shot_wanted_ && capture_for_ == CaptureFor::None) {
        manual_shot_wanted_ = false;
        one_off = true;
        if (renderer_.request_capture()) {
            capture_for_ = CaptureFor::Manual;
            capture_wait_frames_ = 0;
            log_shot_pose(camera, marble_centre);
        } else {
            kiln::log::warn("Screenshot skipped: this display's swapchain images can't be copied");
        }
    }
    // The course just loaded, once the image has settled: only one that is saved, or can be, needs a picture.
    if (course_shot_wait_ == 1 && capture_for_ == CaptureFor::None) { // else after the capture in flight
        course_shot_wait_ = 0;
        one_off = true; // the paths compared here allocate too
        const bool wanted = !benchmark_ && (on_generated_course() || level_file_.parent_path() == saved_directory());
        if (wanted && renderer_.request_capture(kiln::CaptureStage::BeforeOverlays)) {
            capture_for_ = CaptureFor::Course;
            capture_wait_frames_ = 0;
        }
    } else if (course_shot_wait_ > 1) {
        --course_shot_wait_;
    }
    return one_off;
}

void TawGame::log_shot_pose(const kiln::Camera& camera, glm::vec3 marble_centre) const
{
    // The camera looks along its -Z; a target 10 m ahead gives the same direction to --screenshot and [[view]].
    const glm::vec3 eye = camera.position;
    const glm::vec3 target = eye + camera.orientation * glm::vec3{0.0f, 0.0f, -10.0f};
    // The interpolated centre of the frame being captured (not the latest tick's): --marble takes the resting point.
    const glm::vec3 marble = marble_centre - glm::vec3{0.0f, kMarbleRadius, 0.0f};
    // Single quotes keep the path one literal argument in POSIX shells and PowerShell alike; a path with a quote in
    // it is logged on its own line instead of in the command.
    const std::string file = kiln::to_utf8(level_file_);
    const bool quotable = !file.contains('\'');
    std::string level = "--test-scene";
    if (!level_file_.empty()) {
        level = quotable ? std::format("--level '{}'", file) : std::string{"--level <the level file below>"};
    }
    const auto vec = [](const glm::vec3& v, std::string_view separator) {
        return std::format("{:.3f}{}{:.3f}{}{:.3f}", v.x, separator, v.y, separator, v.z);
    };
    kiln::log::info("Screenshot pose: taw --screenshot {} --marble-seed {} --camera {} --target {} --marble {}", level,
                    marble_seed_, vec(eye, ","), vec(target, ","), vec(marble, ","));
    if (!level_file_.empty() && !quotable) {
        kiln::log::info("Screenshot pose: level file {}", file);
    }
    kiln::log::info("Screenshot pose as a view:\n[[view]]\nname = \"shot\"\ncamera = [{}]\ntarget = [{}]\nmarble = [{}]",
                    vec(eye, ", "), vec(target, ", "), vec(marble, ", "));
}

void TawGame::step_benchmark(Benchmark& benchmark, const kiln::FrameContext& ctx, const kiln::GpuFrameTimes* gpu)
{
    if (benchmark.finished()) {
        return;
    }
    // Restarts come in bursts (a resize drag changes the size every few frames, a hidden window restarts every frame):
    // one warning when a burst starts, one line when the run has gone on undisturbed for a moment.
    constexpr double kQuietSeconds = 0.5;
    const auto start_over = [&](std::string_view why) {
        benchmark.restart();
        drop_view_capture();
        if (!benchmark_restarting_) {
            kiln::log::warn("{}: {}; starting over", run_label(), why);
        }
        benchmark_restarting_ = true;
        benchmark_last_restart_ = time_;
        show_view(views_[benchmark.view()]);
    };
    // A resize (the window manager, a display change) would mix render sizes within and across rows: the whole run
    // starts over, from each view's run-time-zero setup, so every row is measured at the size the report names.
    const glm::uvec2 size{last_width_, last_height_};
    if (benchmark_size_ != size) {
        const bool resized = benchmark_size_ != glm::uvec2{0};
        benchmark_size_ = size;
        if (resized && size != glm::uvec2{0}) {
            start_over("the render size changed");
            return;
        }
    }
    // Hidden or minimized now or at any point since the last frame, however briefly (on Wayland a minimized window is
    // only "occluded", F-048), or a frame the renderer refused (swapchain out of date, a failed rebuild): what renders
    // meanwhile isn't a visible window's timing, so the run starts over from its setup, and keeps doing so until the
    // window is visible again.
    // Only the benchmark measures: --screenshots keeps going (what renders while hidden is still the image).
    const bool hidden = window_.consume_hidden();
    const bool interrupted = std::exchange(benchmark_interrupted_, false);
    if (options_.benchmark && (hidden || interrupted || window_.minimized() || window_.occluded())) {
        start_over("rendering was interrupted (hidden, minimized or a frame refused)");
        return;
    }
    if (benchmark_restarting_ && time_ - benchmark_last_restart_ > kQuietSeconds) {
        benchmark_restarting_ = false;
        kiln::log::info("{}: running again at {}x{}", run_label(), last_width_, last_height_);
    }
    std::optional<BenchmarkGpuSample> sample;
    if (gpu != nullptr) {
        sample = BenchmarkGpuSample{.total = gpu->total, .passes = gpu->passes, .tag = gpu->tag};
    }
    switch (benchmark.frame(ctx.frame_dt, sample ? &*sample : nullptr)) {
    case Benchmark::Step::Hold: break;
    case Benchmark::Step::Restart: // a stall: Benchmark::frame() restarted the run itself
        drop_view_capture();
        kiln::log::warn("Benchmark: rendering stalled (a {:.2f} s frame); starting over", ctx.frame_dt);
        benchmark_restarting_ = true;
        benchmark_last_restart_ = time_;
        show_view(views_[benchmark.view()]);
        break;
    case Benchmark::Step::Capture:
        // This frame is the view's image: requested before begin_frame(), copied by its end_frame().
        if (renderer_.request_capture()) {
            capture_for_ = CaptureFor::View;
            capture_wait_frames_ = 0;
            capture_tag_ = benchmark.frame_tag(); // this frame's: an image from before a restart doesn't match
        } else {
            kiln::log::warn("Screenshot of '{}' skipped: this display's swapchain images can't be copied",
                            views_[benchmark.view()].name);
            ++shots_missing_;
            benchmark.capture_done();
        }
        break;
    case Benchmark::Step::NextView: {
        const View& view = views_[benchmark.view()];
        kiln::log::info("{} view {}/{}: {}", run_label(), benchmark.view() + 1, views_.size(), view.name);
        show_view(view);
        break;
    }
    case Benchmark::Step::Finished: {
        ctx.control.request_quit();
        ctx.control.mark_one_off(); // the report's strings and table
        const std::string images =
            std::format("{} screenshot(s){}{}", shots_written_,
                        view_shots_dir_.empty() ? std::string{}
                                                : std::format(" in '{}'", kiln::to_utf8(view_shots_dir_)),
                        shots_missing_ > 0 ? std::format(", {} missing", shots_missing_) : "");
        if (options_.screenshots) {
            if (shots_missing_ > 0) {
                kiln::log::error("Screenshots: {}", images);
            } else {
                kiln::log::info("Screenshots: {}", images);
            }
            break;
        }
        // Once, at the end: the allocations here don't matter.
        std::vector<std::string> names;
        names.reserve(views_.size());
        for (const View& view : views_) {
            names.push_back(view.name);
        }
        const kiln::ReflectionProbe& probe = renderer_.reflection_probe();
#ifdef NDEBUG
        constexpr std::string_view kBuild = "Release";
#else
        constexpr std::string_view kBuild = "Debug";
#endif
        kiln::log::info(
            "Benchmark results: '{}', {}x{}, {} build, probe {}² every {} frame(s), marble seed {}; {}\n{}", level_name_,
            last_width_, last_height_, kBuild, probe.face_size(), probe.capture_interval_frames(), marble_seed_, images,
            format_benchmark_table(names, benchmark.results(), kiln::Renderer::kGpuPassNames));
        break;
    }
    }
}

void TawGame::apply_marble_seed()
{
    marble_renderer_.params = glass_params(marble_seed_);
    scene_.set_mesh_renderer(marble_, marble_renderer_);
    const MarbleLook look = marble_look(marble_seed_);
    marble_tint_ = marble_tint(look);
    marble_contents_ = marble_contents(look);
    if (const NamedMarble* named = named_marble(marble_seed_)) {
        kiln::log::info("Marble '{}' (seed {}): {} ribbons, twist {:.2f}, {} core, {} outer strands", named->name,
                        marble_seed_, look.ribbons, look.twist, kMarbleCores[look.core], look.threads);
        return;
    }
    kiln::log::info("Marble seed {}: {} ribbons, {} palette, twist {:.2f}, thickness {:.3f}, {} glass, {} core, "
                    "{} outer strands",
                    marble_seed_, look.ribbons, kMarblePalettes[look.palette].name, look.twist, look.thickness,
                    kMarbleTints[look.tint].name, kMarbleCores[look.core], look.threads);
}

} // namespace taw
