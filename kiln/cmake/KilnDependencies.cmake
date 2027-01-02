# Third-party dependencies, fetched at configure time and pinned to exact tags.
# Declared SYSTEM so their headers don't trigger our warnings.
# The optional parts' libraries (KILN_PHYSICS, KILN_UI, KILN_DEBUG_UI) are only fetched when the part is built.

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# --- Vulkan headers ------------------------------------------------------------
FetchContent_Declare(VulkanHeaders
    GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
    GIT_TAG        vulkan-sdk-1.4.363.0
    GIT_SHALLOW    TRUE
    SYSTEM)

# --- volk: Vulkan meta-loader ----------------------------------------------------
set(VOLK_PULL_IN_VULKAN ON CACHE BOOL "" FORCE)
set(VOLK_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(volk
    GIT_REPOSITORY https://github.com/zeux/volk.git
    GIT_TAG        vulkan-sdk-1.4.363.0
    GIT_SHALLOW    TRUE
    SYSTEM)

# --- vk-bootstrap: instance/device/swapchain setup (tag matches the Vulkan headers) ---------
set(VK_BOOTSTRAP_TEST OFF CACHE BOOL "" FORCE)
set(VK_BOOTSTRAP_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(vk_bootstrap
    GIT_REPOSITORY https://github.com/charles-lunarg/vk-bootstrap.git
    GIT_TAG        v1.4.363
    GIT_SHALLOW    TRUE
    SYSTEM)

# --- Vulkan Memory Allocator ------------------------------------------------------
FetchContent_Declare(VulkanMemoryAllocator
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
    GIT_TAG        v3.5.0
    GIT_SHALLOW    TRUE
    SYSTEM)

# --- SDL3 ----------------------------------------------------------------------
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_AUDIO ${KILN_AUDIO} CACHE BOOL "" FORCE)
# Parts of SDL that Kiln doesn't use (it draws with Vulkan itself): without them a program is about 0.6 MB smaller.
set(SDL_RENDER OFF CACHE BOOL "" FORCE)
set(SDL_GPU OFF CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG        release-3.4.22
    GIT_SHALLOW    TRUE
    SYSTEM)

# --- GLM -------------------------------------------------------------------------
set(GLM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.3
    GIT_SHALLOW    TRUE
    SYSTEM)

# --- Jolt Physics ------------------------------------------------------------------
set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(CPP_RTTI_ENABLED OFF CACHE BOOL "" FORCE)
set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
# Jolt runs its own LTO check and turns LTO on when that passes, even where Kiln's check (KilnOptions.cmake) failed,
# e.g. GCC with lld, which can't read GCC's LTO objects: follow Kiln's result instead (HANDBOOK F-029).
set(INTERPROCEDURAL_OPTIMIZATION ${KILN_IPO_SUPPORTED} CACHE BOOL "" FORCE)
# Jolt's own asserts in Debug (reported through Kiln's assert handler, kiln/src/physics/physics.cpp): they catch
# misuse such as degenerate shapes or bodies outside the world. Single-config presets, so CMAKE_BUILD_TYPE decides.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(USE_ASSERTS ON CACHE BOOL "" FORCE)
else()
    set(USE_ASSERTS OFF CACHE BOOL "" FORCE)
endif()
# Jolt's GPU compute backends (used for hair simulation) aren't needed.
set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE OFF CACHE BOOL "" FORCE)
FetchContent_Declare(JoltPhysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG        v5.7.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  Build
    SYSTEM)

# --- stb: single-header utilities (stb_truetype for the player's UI) ---
# Only fetched here; Kiln includes the header directly and compiles its implementation in kiln/src/ui/ui.cpp.
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        21866938dc8288aec83f31bb02e655a0d3847cd7
    SYSTEM)

# --- Dear ImGui: the debug menu (kiln/src/debug_ui, HANDBOOK A-094) -------------------
# It has no CMake build of its own: only fetched here, then built below as kiln_imgui from its core and the two
# backends Kiln uses (SDL3, Vulkan through volk).
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.93.1
    GIT_SHALLOW    TRUE
    SYSTEM)

set(KILN_DEPENDENCIES VulkanHeaders volk vk_bootstrap VulkanMemoryAllocator SDL3 glm)
if(KILN_PHYSICS)
    list(APPEND KILN_DEPENDENCIES JoltPhysics)
endif()
if(KILN_UI)
    list(APPEND KILN_DEPENDENCIES stb)
endif()
if(KILN_DEBUG_UI)
    list(APPEND KILN_DEPENDENCIES imgui)
endif()

# --- Tracy (profile builds only) ---------------------------------------------------
if(KILN_PROFILE)
    set(TRACY_ENABLE ON CACHE BOOL "" FORCE)
    set(TRACY_ON_DEMAND OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(tracy
        GIT_REPOSITORY https://github.com/wolfpld/tracy.git
        GIT_TAG        v0.15.0
        GIT_SHALLOW    TRUE
        SYSTEM)
    list(APPEND KILN_DEPENDENCIES tracy)
endif()

FetchContent_MakeAvailable(${KILN_DEPENDENCIES})

if(KILN_DEBUG_UI)
    # Dear ImGui's core (no demo windows) and its SDL3 and Vulkan backends. The Vulkan backend calls Vulkan through volk's
    # function pointers (IMGUI_IMPL_VULKAN_USE_VOLK), as Kiln does. Clipboard and IME go through SDL, not Win32.
    add_library(kiln_imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
    target_include_directories(kiln_imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
    target_compile_definitions(kiln_imgui PUBLIC
        IMGUI_IMPL_VULKAN_USE_VOLK
        IMGUI_DISABLE_OBSOLETE_FUNCTIONS
        IMGUI_DISABLE_WIN32_FUNCTIONS)
    target_link_libraries(kiln_imgui PUBLIC SDL3::SDL3 volk::volk)
endif()
