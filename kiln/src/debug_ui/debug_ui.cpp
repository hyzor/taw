#include "kiln/debug_ui/debug_ui.hpp"

#include "kiln/core/log.hpp"
#include "kiln/platform/window.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/renderer.hpp"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>

#include <SDL3/SDL_events.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <utility>

namespace kiln {
namespace {

// The logical window height ImGui's default style reads at its authored size (13 px font): 1080p-class windows keep
// it; taller ones scale up (4K doubles), shorter ones stay at 1.
constexpr float kBaseHeight = 1080.0f;

void check_vk_result(VkResult result)
{
    if (result != VK_SUCCESS) {
        log::error("Debug UI: Vulkan call failed ({})", static_cast<int>(result));
        // Init records the first failure while it runs (io.UserData points here only around Init/CreateMainPipeline).
        if (auto* status = static_cast<VkResult*>(ImGui::GetIO().UserData);
            status != nullptr && *status == VK_SUCCESS) {
            *status = result;
        }
    }
}

// sRGB-encoded to linear: ImGui's colours are authored for an image that stores what it is given, but the swapchain is
// sRGB and encodes what is written to it, so the style is given in linear values to look as designed.
float to_linear(float encoded) noexcept
{
    return encoded <= 0.04045f ? encoded / 12.92f : std::pow((encoded + 0.055f) / 1.055f, 2.4f);
}

} // namespace

float DebugUi::ui_scale_for(float logical_height) noexcept
{
    return std::max(1.0f, std::round(logical_height / kBaseHeight * 4.0f) / 4.0f);
}

std::expected<std::unique_ptr<DebugUi>, std::string> DebugUi::create(Window& window, Renderer& renderer,
                                                                      Key toggle_key)
{
    const GpuContext& gpu = renderer.gpu();
    std::unique_ptr<DebugUi> ui{new DebugUi{window, renderer, gpu.device(), toggle_key}};

    IMGUI_CHECKVERSION();
    ui->context_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // nothing is saved (PLAN 10.3b): no imgui.ini in the working directory
    io.LogFilename = nullptr;

    if (!ImGui_ImplSDL3_InitForVulkan(window.native())) {
        return std::unexpected(std::string{"Debug UI: the SDL3 backend failed to start"});
    }
    ui->sdl_backend_ = true;
    // Controllers belong to the game (kiln::Gamepad): ImGui opens none.
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, nullptr, 0);

    const VkFormat format = renderer.swapchain().format();
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = VK_API_VERSION_1_3;
    info.Instance = gpu.instance();
    info.PhysicalDevice = gpu.physical_device();
    info.Device = gpu.device();
    info.QueueFamily = gpu.graphics_family();
    info.Queue = gpu.graphics_queue();
    info.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE; // its own pool, for the font atlas
    // Its vertex and index buffers rotate over this many frames. With one set per frame in flight, a set is reused
    // only after begin_frame() has waited for the frame that last used it (each slot's fence, two frames later).
    info.MinImageCount = Renderer::kFramesInFlight;
    info.ImageCount = Renderer::kFramesInFlight;
    info.UseDynamicRendering = true;
    info.PipelineInfoMain.PipelineRenderingCreateInfo = VkPipelineRenderingCreateInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &format, // deep-copied by ImGui
    };
    info.CheckVkResultFn = &check_vk_result;
    VkResult init_error = VK_SUCCESS;
    io.UserData = &init_error;
    const bool initialized = ImGui_ImplVulkan_Init(&info);
    io.UserData = nullptr;
    // The backend allocates its data before creating device objects, so a failed call still needs its shutdown.
    ui->vulkan_backend_ = io.BackendRendererUserData != nullptr;
    if (!initialized || init_error != VK_SUCCESS) {
        return std::unexpected(
            init_error != VK_SUCCESS
                ? std::format("Debug UI: the Vulkan backend failed to start (Vulkan error {})",
                              static_cast<int>(init_error))
                : std::string{"Debug UI: the Vulkan backend failed to start"});
    }
    ui->swapchain_format_ = format;
    ui->apply_scale(1.0f);

    window.set_event_listener(EventListener{.on_event = &DebugUi::on_event, .user = ui.get()});
    return ui;
}

DebugUi::~DebugUi()
{
    window_.set_event_listener({});
    if (context_ == nullptr) {
        return;
    }
    if (vulkan_backend_) {
        // The last frames that drew it may still be in flight.
        if (const VkResult r = vkDeviceWaitIdle(device_); r != VK_SUCCESS) {
            log::error("Debug UI: vkDeviceWaitIdle failed ({})", static_cast<int>(r));
        }
        ImGui_ImplVulkan_Shutdown();
    }
    if (sdl_backend_) {
        ImGui_ImplSDL3_Shutdown();
    }
    ImGui::DestroyContext(context_);
}

void DebugUi::set_open(bool open) noexcept
{
    if (open && !open_) {
        // Events stopped reaching ImGui when it closed: a key held then may have been released since.
        ImGuiIO& io = ImGui::GetIO();
        io.ClearEventsQueue();
        io.ClearInputKeys();
        io.ClearInputMouse();
    }
    open_ = open;
    frame_built_ = frame_built_ && open;
}

void DebugUi::begin_frame() noexcept
{
    drawable_ = refresh_pipeline_format();
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame(); // sets the display size
    apply_scale(ui_scale_for(ImGui::GetIO().DisplaySize.y));
    ImGui::NewFrame();
}

bool DebugUi::refresh_pipeline_format() noexcept
{
    const VkFormat format = renderer_.swapchain().format();
    if (format == swapchain_format_) {
        return true;
    }
    if (!vulkan_backend_) {
        return false;
    }
    ImGui_ImplVulkan_PipelineInfo info{};
    info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    info.PipelineRenderingCreateInfo = VkPipelineRenderingCreateInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &format, // deep-copied by ImGui
    };
    ImGuiIO& io = ImGui::GetIO();
    VkResult error = VK_SUCCESS;
    io.UserData = &error;
    ImGui_ImplVulkan_CreateMainPipeline(&info);
    io.UserData = nullptr;
    if (error != VK_SUCCESS) {
        // ImGui destroyed the old pipeline before trying the replacement; forget the cached format so a later return
        // to the old format recreates a pipeline too instead of drawing with none.
        swapchain_format_ = VK_FORMAT_UNDEFINED;
        log::error("Debug UI: recreating the pipeline for the new swapchain format failed ({})",
                   static_cast<int>(error));
        return false;
    }
    swapchain_format_ = format;
    return true;
}

void DebugUi::end_frame() noexcept
{
    ImGui::Render();
    frame_built_ = true;
}

void DebugUi::apply_scale(float scale) noexcept
{
    if (scale == scale_) {
        return;
    }
    // Rebuilt from the default each time: ScaleAllSizes() multiplies what is there.
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    style.ScaleAllSizes(scale);
    style.FontScaleMain = scale;
    for (ImVec4& color : style.Colors) {
        color = ImVec4{to_linear(color.x), to_linear(color.y), to_linear(color.z), color.w};
    }
    ImGui::GetStyle() = style;
    scale_ = scale;
}

bool DebugUi::on_event(void* user, const SDL_Event& event) noexcept
{
    const auto* ui = static_cast<const DebugUi*>(user);
    if (!ui->open_) {
        return false; // ImGui queues every event until its next frame: none while closed
    }
    ImGui_ImplSDL3_ProcessEvent(&event);
    const ImGuiIO& io = ImGui::GetIO();
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
        // The panel's toggle key must reach the game even while an ImGui field holds the keyboard, or the panel
        // couldn't be closed while editing.
        if (!event.key.repeat && static_cast<std::uint16_t>(event.key.scancode) == ui->toggle_scancode_) {
            return false;
        }
        return io.WantCaptureKeyboard;
    case SDL_EVENT_TEXT_INPUT:
        return io.WantCaptureKeyboard;
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:
        return io.WantCaptureMouse;
    default:
        return false;
    }
}

void DebugUi::record(void* user, VkCommandBuffer cmd) noexcept
{
    auto* ui = static_cast<DebugUi*>(user);
    const bool frame_built = std::exchange(ui->frame_built_, false);
    if (!ui->open_ || !frame_built || !ui->drawable_) {
        return;
    }
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
}

} // namespace kiln
