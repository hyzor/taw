#pragma once

// Private include for the Vulkan Memory Allocator: volk first (so VMA uses volk's function pointers and
// offers vmaImportVulkanFunctionsFromVolk), no statically linked Vulkan functions.

#include "kiln/render/vulkan.hpp"

#ifndef VMA_STATIC_VULKAN_FUNCTIONS
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#endif
#ifndef VMA_DYNAMIC_VULKAN_FUNCTIONS
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#endif

#include <vk_mem_alloc.h>
