#include "kiln/render/pipeline.hpp"

#include "kiln/core/file.hpp"
#include "kiln/core/log.hpp"
#include "kiln/platform/platform.hpp"
#include "kiln/render/gpu_context.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <utility>
#include <vector>

namespace kiln {
namespace {

// Larger files are ignored, not read: a real cache for Kiln's few pipelines is a few hundred KiB at most.
constexpr std::size_t kMaxPipelineCacheSize = std::size_t{64} << 20;

// True if `data` starts with a cache header written by this GPU and driver. Drivers check this too, but some have
// crashed on foreign or corrupt caches, and the check is cheap.
bool cache_matches_device(std::span<const std::byte> data, VkPhysicalDevice physical_device) noexcept
{
    // Explicit enum value: zero isn't a valid VkPipelineCacheHeaderVersion. memcpy overwrites all of it below.
    VkPipelineCacheHeaderVersionOne header{.headerVersion = VK_PIPELINE_CACHE_HEADER_VERSION_ONE};
    if (data.size() < sizeof(header)) {
        return false;
    }
    std::memcpy(&header, data.data(), sizeof(header));
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical_device, &properties);
    // The declared header must be at least version one's size and fit in the data actually read.
    return header.headerSize >= sizeof(header) && header.headerSize <= data.size() &&
           header.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE && header.vendorID == properties.vendorID && header.deviceID == properties.deviceID &&
           std::ranges::equal(header.pipelineCacheUUID, properties.pipelineCacheUUID);
}

// Logs how long a pipeline took to create and whether the pipeline cache supplied it.
void log_pipeline_created(std::string_view name, std::chrono::steady_clock::time_point start,
                          const VkPipelineCreationFeedback& feedback)
{
    const bool valid = (feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT) != 0;
    const bool hit = (feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT) != 0;
    const std::string_view cache_result = !valid ? "cache use unknown" : hit ? "cache hit" : "cache miss";
    log::info("Pipeline '{}': created in {:.3f} ms ({}; driver reports {:.3f} ms)", name,
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
              cache_result, static_cast<double>(feedback.duration) / 1e6);
}

} // namespace

// --- ShaderModule ------------------------------------------------------------------------------------------

std::expected<ShaderModule, std::string> ShaderModule::load(const GpuContext& gpu, std::string_view name)
{
    auto base = base_path();
    if (!base) {
        return std::unexpected(std::move(base.error()));
    }
    std::filesystem::path path = *base / "shaders" / name;
    path += ".spv";
    auto bytes = read_file(path);
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    if (bytes->empty() || bytes->size() % sizeof(std::uint32_t) != 0) {
        return std::unexpected(std::format("'{}' is not SPIR-V ({} bytes)", path.string(), bytes->size()));
    }
    // pCode must be 4-byte aligned: copy into words rather than relying on the byte vector's alignment.
    std::vector<std::uint32_t> words(bytes->size() / sizeof(std::uint32_t));
    std::memcpy(words.data(), bytes->data(), bytes->size());

    ShaderModule shader;
    shader.device_ = gpu.device();
    const VkShaderModuleCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = bytes->size(),
        .pCode = words.data(),
    };
    if (const VkResult r = vkCreateShaderModule(shader.device_, &info, nullptr, &shader.module_); r != VK_SUCCESS) {
        return std::unexpected(vk_error(std::format("Creating shader module '{}'", name), r));
    }
    gpu.set_debug_name(VK_OBJECT_TYPE_SHADER_MODULE, reinterpret_cast<std::uint64_t>(shader.module_), name);
    return shader;
}

ShaderModule::ShaderModule(ShaderModule&& other) noexcept
    : device_{std::exchange(other.device_, VK_NULL_HANDLE)},
      module_{std::exchange(other.module_, VK_NULL_HANDLE)}
{
}

ShaderModule& ShaderModule::operator=(ShaderModule&& other) noexcept
{
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        module_ = std::exchange(other.module_, VK_NULL_HANDLE);
    }
    return *this;
}

ShaderModule::~ShaderModule()
{
    destroy();
}

void ShaderModule::destroy() noexcept
{
    if (module_ != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device_, module_, nullptr);
        module_ = VK_NULL_HANDLE;
    }
}

// --- PipelineCache -----------------------------------------------------------------------------------------

std::expected<PipelineCache, std::string> PipelineCache::create(const GpuContext& gpu, std::filesystem::path path)
{
    std::vector<std::byte> initial;
    if (!path.empty()) {
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) {
            log::info("Pipeline cache: none yet at '{}'; starting empty", path.string());
        } else if (auto data = read_file(path, kMaxPipelineCacheSize); !data) {
            log::warn("Pipeline cache: {}; starting empty", data.error());
        } else if (!cache_matches_device(*data, gpu.physical_device())) {
            log::info("Pipeline cache: '{}' is invalid or from another GPU or driver; starting empty", path.string());
        } else {
            initial = std::move(*data);
            log::info("Pipeline cache: loaded {:.1f} KiB from '{}'", static_cast<double>(initial.size()) / 1024.0,
                      path.string());
        }
    }

    PipelineCache cache;
    cache.device_ = gpu.device();
    cache.path_ = std::move(path);
    const VkPipelineCacheCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
        .initialDataSize = initial.size(),
        .pInitialData = initial.empty() ? nullptr : initial.data(),
    };
    if (const VkResult r = vkCreatePipelineCache(cache.device_, &info, nullptr, &cache.cache_); r != VK_SUCCESS) {
        return std::unexpected(vk_error("vkCreatePipelineCache", r));
    }
    return cache;
}

PipelineCache::PipelineCache(PipelineCache&& other) noexcept
    : device_{std::exchange(other.device_, VK_NULL_HANDLE)},
      cache_{std::exchange(other.cache_, VK_NULL_HANDLE)},
      path_{std::exchange(other.path_, {})}
{
}

PipelineCache& PipelineCache::operator=(PipelineCache&& other) noexcept
{
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        cache_ = std::exchange(other.cache_, VK_NULL_HANDLE);
        path_ = std::exchange(other.path_, {});
    }
    return *this;
}

PipelineCache::~PipelineCache()
{
    destroy();
}

void PipelineCache::destroy() noexcept
{
    if (cache_ != VK_NULL_HANDLE) {
        vkDestroyPipelineCache(device_, cache_, nullptr);
        cache_ = VK_NULL_HANDLE;
    }
}

std::expected<void, std::string> PipelineCache::save() const
{
    if (path_.empty() || cache_ == VK_NULL_HANDLE) {
        return {};
    }
    std::size_t size = 0;
    if (const VkResult r = vkGetPipelineCacheData(device_, cache_, &size, nullptr); r != VK_SUCCESS) {
        return std::unexpected(vk_error("vkGetPipelineCacheData (size)", r));
    }
    std::vector<std::byte> data(size);
    // VK_INCOMPLETE can't happen here (the size was just queried), but would only mean a truncated, still valid cache.
    if (const VkResult r = vkGetPipelineCacheData(device_, cache_, &size, data.data());
        r != VK_SUCCESS && r != VK_INCOMPLETE) {
        return std::unexpected(vk_error("vkGetPipelineCacheData", r));
    }
    data.resize(size);
    if (auto written = write_file_atomic(path_, data); !written) {
        return std::unexpected(std::move(written.error()));
    }
    log::info("Pipeline cache: saved {:.1f} KiB to '{}'", static_cast<double>(size) / 1024.0, path_.string());
    return {};
}

// --- DescriptorSetLayout -----------------------------------------------------------------------------------

std::expected<DescriptorSetLayout, std::string> DescriptorSetLayout::create_push(
    const GpuContext& gpu, std::span<const VkDescriptorSetLayoutBinding> bindings, std::string_view debug_name)
{
    DescriptorSetLayout layout;
    layout.device_ = gpu.device();
    const VkDescriptorSetLayoutCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
        .bindingCount = static_cast<std::uint32_t>(bindings.size()),
        .pBindings = bindings.data(),
    };
    if (const VkResult r = vkCreateDescriptorSetLayout(layout.device_, &info, nullptr, &layout.layout_);
        r != VK_SUCCESS) {
        return std::unexpected(vk_error(std::format("Creating descriptor set layout '{}'", debug_name), r));
    }
    gpu.set_debug_name(VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT, reinterpret_cast<std::uint64_t>(layout.layout_),
                       debug_name);
    return layout;
}

DescriptorSetLayout::DescriptorSetLayout(DescriptorSetLayout&& other) noexcept
    : device_{std::exchange(other.device_, VK_NULL_HANDLE)},
      layout_{std::exchange(other.layout_, VK_NULL_HANDLE)}
{
}

DescriptorSetLayout& DescriptorSetLayout::operator=(DescriptorSetLayout&& other) noexcept
{
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        layout_ = std::exchange(other.layout_, VK_NULL_HANDLE);
    }
    return *this;
}

DescriptorSetLayout::~DescriptorSetLayout()
{
    destroy();
}

void DescriptorSetLayout::destroy() noexcept
{
    if (layout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device_, layout_, nullptr);
        layout_ = VK_NULL_HANDLE;
    }
}

// --- Sampler -----------------------------------------------------------------------------------------------

std::expected<Sampler, std::string> Sampler::create(const GpuContext& gpu, const SamplerDesc& desc)
{
    Sampler sampler;
    sampler.device_ = gpu.device();
    const VkSamplerCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = desc.filter,
        .minFilter = desc.filter,
        .mipmapMode = desc.mipmap,
        .addressModeU = desc.address,
        .addressModeV = desc.address,
        .addressModeW = desc.address,
        .anisotropyEnable = desc.max_anisotropy > 1.0f ? VK_TRUE : VK_FALSE,
        .maxAnisotropy = std::clamp(desc.max_anisotropy, 1.0f, gpu.max_sampler_anisotropy()),
        .compareEnable = desc.compare ? VK_TRUE : VK_FALSE,
        .compareOp = desc.compare_op,
        .maxLod = VK_LOD_CLAMP_NONE,
        .borderColor = desc.border,
    };
    if (const VkResult r = vkCreateSampler(sampler.device_, &info, nullptr, &sampler.sampler_); r != VK_SUCCESS) {
        return std::unexpected(vk_error(std::format("Creating sampler '{}'", desc.debug_name), r));
    }
    gpu.set_debug_name(VK_OBJECT_TYPE_SAMPLER, reinterpret_cast<std::uint64_t>(sampler.sampler_), desc.debug_name);
    return sampler;
}

Sampler::Sampler(Sampler&& other) noexcept
    : device_{std::exchange(other.device_, VK_NULL_HANDLE)},
      sampler_{std::exchange(other.sampler_, VK_NULL_HANDLE)}
{
}

Sampler& Sampler::operator=(Sampler&& other) noexcept
{
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        sampler_ = std::exchange(other.sampler_, VK_NULL_HANDLE);
    }
    return *this;
}

Sampler::~Sampler()
{
    destroy();
}

void Sampler::destroy() noexcept
{
    if (sampler_ != VK_NULL_HANDLE) {
        vkDestroySampler(device_, sampler_, nullptr);
        sampler_ = VK_NULL_HANDLE;
    }
}

// --- GraphicsPipeline --------------------------------------------------------------------------------------

std::expected<GraphicsPipeline, std::string> GraphicsPipeline::create(const GpuContext& gpu,
                                                                      const PipelineCache& cache,
                                                                      const GraphicsPipelineDesc& desc)
{
    const auto start = std::chrono::steady_clock::now();

    GraphicsPipeline pipeline; // its destructor releases the layout if pipeline creation fails below
    pipeline.device_ = gpu.device();

    // Layout: the caller's descriptor set layouts (push descriptors) and one push-constant range.
    const VkPushConstantRange push_range{
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0,
        .size = desc.push_constant_size,
    };
    const VkPipelineLayoutCreateInfo layout_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = static_cast<std::uint32_t>(desc.set_layouts.size()),
        .pSetLayouts = desc.set_layouts.data(),
        .pushConstantRangeCount = desc.push_constant_size > 0 ? 1u : 0u,
        .pPushConstantRanges = &push_range,
    };
    if (const VkResult r = vkCreatePipelineLayout(pipeline.device_, &layout_info, nullptr, &pipeline.layout_);
        r != VK_SUCCESS) {
        return std::unexpected(vk_error(std::format("Creating pipeline layout '{}'", desc.debug_name), r));
    }

    const std::array stages{
        VkPipelineShaderStageCreateInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                        .stage = VK_SHADER_STAGE_VERTEX_BIT,
                                        .module = desc.vertex,
                                        .pName = "main"},
        VkPipelineShaderStageCreateInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                        .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
                                        .module = desc.fragment,
                                        .pName = "main"},
    };

    // Vertex input: a single interleaved binding (Step 4 decision), or none for generated geometry.
    const VkVertexInputBindingDescription binding{
        .binding = 0,
        .stride = desc.vertex_layout.stride,
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    const bool has_vertices = desc.vertex_layout.stride > 0;
    const VkPipelineVertexInputStateCreateInfo vertex_input{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = has_vertices ? 1u : 0u,
        .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount =
            has_vertices ? static_cast<std::uint32_t>(desc.vertex_layout.attributes.size()) : 0u,
        .pVertexAttributeDescriptions = desc.vertex_layout.attributes.data(),
    };
    const VkPipelineInputAssemblyStateCreateInfo input_assembly{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = desc.topology,
    };
    // Viewport and scissor are dynamic, so pipelines survive swapchain resizes; only their counts are fixed here.
    const VkPipelineViewportStateCreateInfo viewport{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    const bool depth_bias = desc.depth_bias_constant != 0.0f || desc.depth_bias_slope != 0.0f;
    const VkPipelineRasterizationStateCreateInfo rasterization{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = desc.cull_mode,
        .frontFace = desc.front_face,
        .depthBiasEnable = depth_bias ? VK_TRUE : VK_FALSE,
        .depthBiasConstantFactor = desc.depth_bias_constant,
        .depthBiasSlopeFactor = desc.depth_bias_slope,
        .lineWidth = 1.0f,
    };
    const VkPipelineMultisampleStateCreateInfo multisample{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    // Depth state only applies with a depth attachment; without one, test and write must be off.
    const bool has_depth = desc.depth_format != VK_FORMAT_UNDEFINED;
    const VkPipelineDepthStencilStateCreateInfo depth_stencil{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = has_depth && desc.depth_test ? VK_TRUE : VK_FALSE,
        .depthWriteEnable = has_depth && desc.depth_write ? VK_TRUE : VK_FALSE,
        .depthCompareOp = desc.depth_compare,
    };

    constexpr VkColorComponentFlags kRgba = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    // Premultiplied alpha blends correctly under filtering; multiply (src × dst) filters what is already there.
    const bool multiply = desc.blend == BlendMode::Multiply;
    const VkBlendFactor dst_factor = multiply ? VK_BLEND_FACTOR_SRC_COLOR : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    const VkBlendFactor dst_alpha_factor = multiply ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    const VkPipelineColorBlendAttachmentState blend_attachment{
        .blendEnable = desc.blend != BlendMode::None ? VK_TRUE : VK_FALSE,
        .srcColorBlendFactor = multiply ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = dst_factor,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = multiply ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = dst_alpha_factor,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = kRgba,
    };
    // Load-time only: a small vector is fine here.
    const std::vector<VkPipelineColorBlendAttachmentState> blend_attachments(desc.color_formats.size(),
                                                                             blend_attachment);
    const VkPipelineColorBlendStateCreateInfo color_blend{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = static_cast<std::uint32_t>(blend_attachments.size()),
        .pAttachments = blend_attachments.data(),
    };
    constexpr std::array kDynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamic{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = static_cast<std::uint32_t>(kDynamicStates.size()),
        .pDynamicStates = kDynamicStates.data(),
    };

    // Core in Vulkan 1.3: tells whether the cache supplied the pipeline.
    VkPipelineCreationFeedback feedback{};
    // Depth-only pipelines have no fragment stage.
    const auto stage_count = static_cast<std::uint32_t>(desc.fragment != VK_NULL_HANDLE ? stages.size() : 1);
    std::array<VkPipelineCreationFeedback, stages.size()> stage_feedback{};
    const VkPipelineCreationFeedbackCreateInfo feedback_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO,
        .pPipelineCreationFeedback = &feedback,
        .pipelineStageCreationFeedbackCount = stage_count,
        .pPipelineStageCreationFeedbacks = stage_feedback.data(),
    };
    // Dynamic rendering: attachment formats replace a render pass object.
    const VkPipelineRenderingCreateInfo rendering{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .pNext = &feedback_info,
        .viewMask = desc.view_mask,
        .colorAttachmentCount = static_cast<std::uint32_t>(desc.color_formats.size()),
        .pColorAttachmentFormats = desc.color_formats.data(),
        .depthAttachmentFormat = desc.depth_format,
    };
    const VkGraphicsPipelineCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = &rendering,
        .stageCount = stage_count,
        .pStages = stages.data(),
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport,
        .pRasterizationState = &rasterization,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &color_blend,
        .pDynamicState = &dynamic,
        .layout = pipeline.layout_,
    };
    if (const VkResult r =
            vkCreateGraphicsPipelines(pipeline.device_, cache.handle(), 1, &info, nullptr, &pipeline.pipeline_);
        r != VK_SUCCESS) {
        return std::unexpected(vk_error(std::format("Creating graphics pipeline '{}'", desc.debug_name), r));
    }

    if (!desc.debug_name.empty()) {
        gpu.set_debug_name(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<std::uint64_t>(pipeline.pipeline_),
                           desc.debug_name);
        gpu.set_debug_name(VK_OBJECT_TYPE_PIPELINE_LAYOUT, reinterpret_cast<std::uint64_t>(pipeline.layout_),
                           desc.debug_name);
    }
    log_pipeline_created(desc.debug_name, start, feedback);
    return pipeline;
}

GraphicsPipeline::GraphicsPipeline(GraphicsPipeline&& other) noexcept
    : device_{std::exchange(other.device_, VK_NULL_HANDLE)},
      layout_{std::exchange(other.layout_, VK_NULL_HANDLE)},
      pipeline_{std::exchange(other.pipeline_, VK_NULL_HANDLE)}
{
}

GraphicsPipeline& GraphicsPipeline::operator=(GraphicsPipeline&& other) noexcept
{
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        layout_ = std::exchange(other.layout_, VK_NULL_HANDLE);
        pipeline_ = std::exchange(other.pipeline_, VK_NULL_HANDLE);
    }
    return *this;
}

GraphicsPipeline::~GraphicsPipeline()
{
    destroy();
}

void GraphicsPipeline::destroy() noexcept
{
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    vkDestroyPipeline(device_, pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, layout_, nullptr);
    device_ = VK_NULL_HANDLE;
    pipeline_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
}

// --- ComputePipeline ---------------------------------------------------------------------------------------

std::expected<ComputePipeline, std::string> ComputePipeline::create(const GpuContext& gpu,
                                                                    const PipelineCache& cache,
                                                                    const ComputePipelineDesc& desc)
{
    const auto start = std::chrono::steady_clock::now();

    ComputePipeline pipeline; // its destructor releases the layout if pipeline creation fails below
    pipeline.device_ = gpu.device();
    const VkPushConstantRange push_range{
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0,
        .size = desc.push_constant_size,
    };
    const VkPipelineLayoutCreateInfo layout_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = static_cast<std::uint32_t>(desc.set_layouts.size()),
        .pSetLayouts = desc.set_layouts.data(),
        .pushConstantRangeCount = desc.push_constant_size > 0 ? 1u : 0u,
        .pPushConstantRanges = &push_range,
    };
    if (const VkResult r = vkCreatePipelineLayout(pipeline.device_, &layout_info, nullptr, &pipeline.layout_);
        r != VK_SUCCESS) {
        return std::unexpected(vk_error(std::format("Creating pipeline layout '{}'", desc.debug_name), r));
    }

    VkPipelineCreationFeedback feedback{};
    VkPipelineCreationFeedback stage_feedback{};
    const VkPipelineCreationFeedbackCreateInfo feedback_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO,
        .pPipelineCreationFeedback = &feedback,
        .pipelineStageCreationFeedbackCount = 1,
        .pPipelineStageCreationFeedbacks = &stage_feedback,
    };
    const VkComputePipelineCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .pNext = &feedback_info,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = desc.shader,
                  .pName = "main"},
        .layout = pipeline.layout_,
    };
    if (const VkResult r =
            vkCreateComputePipelines(pipeline.device_, cache.handle(), 1, &info, nullptr, &pipeline.pipeline_);
        r != VK_SUCCESS) {
        return std::unexpected(vk_error(std::format("Creating compute pipeline '{}'", desc.debug_name), r));
    }

    if (!desc.debug_name.empty()) {
        gpu.set_debug_name(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<std::uint64_t>(pipeline.pipeline_),
                           desc.debug_name);
        gpu.set_debug_name(VK_OBJECT_TYPE_PIPELINE_LAYOUT, reinterpret_cast<std::uint64_t>(pipeline.layout_),
                           desc.debug_name);
    }
    log_pipeline_created(desc.debug_name, start, feedback);
    return pipeline;
}

ComputePipeline::ComputePipeline(ComputePipeline&& other) noexcept
    : device_{std::exchange(other.device_, VK_NULL_HANDLE)},
      layout_{std::exchange(other.layout_, VK_NULL_HANDLE)},
      pipeline_{std::exchange(other.pipeline_, VK_NULL_HANDLE)}
{
}

ComputePipeline& ComputePipeline::operator=(ComputePipeline&& other) noexcept
{
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        layout_ = std::exchange(other.layout_, VK_NULL_HANDLE);
        pipeline_ = std::exchange(other.pipeline_, VK_NULL_HANDLE);
    }
    return *this;
}

ComputePipeline::~ComputePipeline()
{
    destroy();
}

void ComputePipeline::destroy() noexcept
{
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    vkDestroyPipeline(device_, pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, layout_, nullptr);
    device_ = VK_NULL_HANDLE;
    pipeline_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
}

} // namespace kiln
