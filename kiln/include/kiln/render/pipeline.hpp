#pragma once

// Shaders and pipelines (HANDBOOK A-029).
//
// ShaderModule loads compiled SPIR-V from the "shaders" directory next to the executable (kiln_add_shaders puts
// "<source>.spv" there). PipelineCache is a VkPipelineCache persisted to a file between runs. GraphicsPipeline
// owns a pipeline and its layout, built from a GraphicsPipelineDesc for dynamic rendering, with dynamic viewport
// and scissor; ComputePipeline is the compute equivalent. DescriptorSetLayout describes push-descriptor sets
// (textures bound per pass, no descriptor pools); Sampler owns a VkSampler.
// All of these are created at load time, never in the frame loop.

#include "kiln/render/vulkan.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace kiln {

class GpuContext;

class ShaderModule {
public:
    // Loads "<base path>/shaders/<name>.spv", e.g. load(gpu, "fullscreen.vert").
    [[nodiscard]] static std::expected<ShaderModule, std::string> load(const GpuContext& gpu, std::string_view name);

    ShaderModule() = default;
    ShaderModule(ShaderModule&& other) noexcept;
    ShaderModule& operator=(ShaderModule&& other) noexcept;
    ShaderModule(const ShaderModule&) = delete;
    ShaderModule& operator=(const ShaderModule&) = delete;
    ~ShaderModule();

    [[nodiscard]] VkShaderModule handle() const noexcept { return module_; }

private:
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkShaderModule module_ = VK_NULL_HANDLE;
};

class PipelineCache {
public:
    // Loads the cache from `path` if it exists and was written by the same GPU and driver (header check); starts
    // empty otherwise. An empty path makes a cache that is never saved.
    [[nodiscard]] static std::expected<PipelineCache, std::string> create(const GpuContext& gpu,
                                                                         std::filesystem::path path);

    PipelineCache() = default;
    PipelineCache(PipelineCache&& other) noexcept;
    PipelineCache& operator=(PipelineCache&& other) noexcept;
    PipelineCache(const PipelineCache&) = delete;
    PipelineCache& operator=(const PipelineCache&) = delete;
    ~PipelineCache();

    [[nodiscard]] VkPipelineCache handle() const noexcept { return cache_; }

    // Writes the cache to its file (atomically). A no-op without a path.
    [[nodiscard]] std::expected<void, std::string> save() const;

private:
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkPipelineCache cache_ = VK_NULL_HANDLE;
    std::filesystem::path path_;
};

class DescriptorSetLayout {
public:
    // A layout for vkCmdPushDescriptorSetKHR (VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR).
    [[nodiscard]] static std::expected<DescriptorSetLayout, std::string> create_push(
        const GpuContext& gpu, std::span<const VkDescriptorSetLayoutBinding> bindings, std::string_view debug_name);

    DescriptorSetLayout() = default;
    DescriptorSetLayout(DescriptorSetLayout&& other) noexcept;
    DescriptorSetLayout& operator=(DescriptorSetLayout&& other) noexcept;
    DescriptorSetLayout(const DescriptorSetLayout&) = delete;
    DescriptorSetLayout& operator=(const DescriptorSetLayout&) = delete;
    ~DescriptorSetLayout();

    [[nodiscard]] VkDescriptorSetLayout handle() const noexcept { return layout_; }

private:
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
};

struct SamplerDesc {
    VkFilter filter = VK_FILTER_LINEAR;                         // magnification and minification
    VkSamplerMipmapMode mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    VkSamplerAddressMode address = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; // all three axes
    VkBorderColor border = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;       // for CLAMP_TO_BORDER
    // Depth comparison (sampler2DShadow): texture() returns the fraction of texels for which `reference op texel`.
    bool compare = false;
    VkCompareOp compare_op = VK_COMPARE_OP_GREATER_OR_EQUAL;
    // Anisotropic filtering ratio (1: off); clamped to the device limit at creation.
    float max_anisotropy = 1.0f;
    std::string_view debug_name;
};

class Sampler {
public:
    [[nodiscard]] static std::expected<Sampler, std::string> create(const GpuContext& gpu, const SamplerDesc& desc);

    Sampler() = default;
    Sampler(Sampler&& other) noexcept;
    Sampler& operator=(Sampler&& other) noexcept;
    Sampler(const Sampler&) = delete;
    Sampler& operator=(const Sampler&) = delete;
    ~Sampler();

    [[nodiscard]] VkSampler handle() const noexcept { return sampler_; }

private:
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
};

struct VertexLayout {
    std::uint32_t stride = 0; // one interleaved binding (0); stride 0 = no vertex input (e.g. fullscreen triangle)
    std::span<const VkVertexInputAttributeDescription> attributes;
};

enum class BlendMode : std::uint8_t {
    None,
    PremultipliedAlpha, // src + dst * (1 - src.a): shaders output color already multiplied by alpha
    Multiply,           // src * dst: e.g. light passing through several filters (sun transmittance map)
};

struct GraphicsPipelineDesc {
    VkShaderModule vertex = VK_NULL_HANDLE;
    VkShaderModule fragment = VK_NULL_HANDLE; // none: depth-only (e.g. shadow maps)
    VertexLayout vertex_layout;
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkCullModeFlags cull_mode = VK_CULL_MODE_BACK_BIT;
    VkFrontFace front_face = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    // Depth, reverse-Z by default (cleared to 0, nearer is greater). Used when depth_format is set.
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    bool depth_test = true;
    bool depth_write = true;
    VkCompareOp depth_compare = VK_COMPARE_OP_GREATER;
    // Rasterizer depth bias (enabled when either is non-zero): depth += constant × r + slope × max depth slope, r the
    // format's smallest step. Negative moves surfaces away in reverse-Z.
    float depth_bias_constant = 0.0f;
    float depth_bias_slope = 0.0f;
    std::span<const VkFormat> color_formats;
    BlendMode blend = BlendMode::None; // on every color attachment
    std::uint32_t view_mask = 0; // multiview: the layers drawn, a bit each (VkRenderingInfo::viewMask); 0: off
    std::uint32_t push_constant_size = 0; // bytes, one range visible to the vertex and fragment stages
    std::span<const VkDescriptorSetLayout> set_layouts; // set 0, 1, ...; must outlive only the create() call
    std::string_view debug_name;
};

class GraphicsPipeline {
public:
    // Creates the layout and pipeline, logging the creation time and whether the cache supplied it.
    [[nodiscard]] static std::expected<GraphicsPipeline, std::string> create(const GpuContext& gpu,
                                                                            const PipelineCache& cache,
                                                                            const GraphicsPipelineDesc& desc);

    GraphicsPipeline() = default;
    GraphicsPipeline(GraphicsPipeline&& other) noexcept;
    GraphicsPipeline& operator=(GraphicsPipeline&& other) noexcept;
    GraphicsPipeline(const GraphicsPipeline&) = delete;
    GraphicsPipeline& operator=(const GraphicsPipeline&) = delete;
    ~GraphicsPipeline();

    [[nodiscard]] VkPipeline handle() const noexcept { return pipeline_; }
    [[nodiscard]] VkPipelineLayout layout() const noexcept { return layout_; }
    [[nodiscard]] explicit operator bool() const noexcept { return pipeline_ != VK_NULL_HANDLE; }

private:
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

struct ComputePipelineDesc {
    VkShaderModule shader = VK_NULL_HANDLE;
    std::uint32_t push_constant_size = 0; // bytes, one range visible to the compute stage
    std::span<const VkDescriptorSetLayout> set_layouts; // set 0, 1, ...; must outlive only the create() call
    std::string_view debug_name;
};

class ComputePipeline {
public:
    // Creates the layout and pipeline, logging the creation time and whether the cache supplied it.
    [[nodiscard]] static std::expected<ComputePipeline, std::string> create(const GpuContext& gpu,
                                                                           const PipelineCache& cache,
                                                                           const ComputePipelineDesc& desc);

    ComputePipeline() = default;
    ComputePipeline(ComputePipeline&& other) noexcept;
    ComputePipeline& operator=(ComputePipeline&& other) noexcept;
    ComputePipeline(const ComputePipeline&) = delete;
    ComputePipeline& operator=(const ComputePipeline&) = delete;
    ~ComputePipeline();

    [[nodiscard]] VkPipeline handle() const noexcept { return pipeline_; }
    [[nodiscard]] VkPipelineLayout layout() const noexcept { return layout_; }
    [[nodiscard]] explicit operator bool() const noexcept { return pipeline_ != VK_NULL_HANDLE; }

private:
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

} // namespace kiln
