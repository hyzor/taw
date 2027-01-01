cmake_minimum_required(VERSION 4.0)

project(kiln
    VERSION 0.1.0
    DESCRIPTION "A small Vulkan game and rendering engine"
    LANGUAGES C CXX)

if(PROJECT_IS_TOP_LEVEL)
    if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
        message(FATAL_ERROR "In-source builds are not supported. Use a preset: cmake --preset debug")
    endif()
    include(cmake/KilnOptions.cmake)
    # Executables and compiled shaders land next to each other in the build dir.
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})
    enable_testing()
elseif(NOT COMMAND kiln_configure_target)
    # The linker, LTO, sanitizer and compiler cache settings must reach every target, the game's included, so the game
    # includes them itself, at its top level.
    message(FATAL_ERROR "Kiln: include(<kiln>/cmake/KilnOptions.cmake) before add_subdirectory(<kiln>)")
endif()

option(KILN_BUILD_TESTS "Build kiln-tests, Kiln's self tests" ${PROJECT_IS_TOP_LEVEL})
option(KILN_BUILD_EXAMPLES "Build the programs in examples/" ${PROJECT_IS_TOP_LEVEL})

include(cmake/KilnDependencies.cmake)
include(cmake/KilnShaders.cmake)
include(cmake/KilnTesting.cmake)

add_library(kiln STATIC
    src/audio/audio.cpp
    src/core/alloc_tracker.cpp
    src/core/assert.cpp
    src/core/build_info.cpp
    src/core/file.cpp
    src/core/frame_arena.cpp
    src/core/frame_stats.cpp
    src/core/log.cpp
    src/debug_ui/debug_ui.cpp
    src/platform/events.cpp
    src/platform/gamepad.cpp
    src/platform/image.cpp
    src/platform/keyboard.cpp
    src/platform/platform.cpp
    src/platform/virtual_gamepad.cpp
    src/platform/window.cpp
    src/physics/physics.cpp
    src/procgen/box.cpp
    src/procgen/cylinder.cpp
    src/procgen/icosphere.cpp
    src/procgen/mesh_merge.cpp
    src/procgen/rounded_prism.cpp
    src/render/camera.cpp
    src/render/environment.cpp
    src/render/fly_camera.cpp
    src/render/follow_camera.cpp
    src/render/gpu_context.cpp
    src/render/gpu_memory.cpp
    src/render/mesh.cpp
    src/render/mesh_draw.cpp
    src/render/motion_vectors.cpp
    src/render/particles.cpp
    src/render/pipeline.cpp
    src/render/reflection_probe.cpp
    src/render/renderer.cpp
    src/render/scene_color.cpp
    src/render/scene_draws.cpp
    src/render/shadow.cpp
    src/render/sky_draw.cpp
    src/render/swapchain.cpp
    src/render/temporal_resolve.cpp
    src/render/ambient_occlusion.cpp
    src/render/upload.cpp
    src/render/vma.cpp
    src/render/vulkan.cpp
    src/scene/scene.cpp
    src/ui/ui.cpp)
add_library(kiln::kiln ALIAS kiln)

configure_file(src/kiln_config.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/kiln_config.hpp @ONLY)

target_include_directories(kiln
    PUBLIC  include
    PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
# stb_truetype: font rasterisation for the game's own UI; header-only, SYSTEM so its code is quiet.
target_include_directories(kiln SYSTEM PRIVATE ${stb_SOURCE_DIR})

target_link_libraries(kiln
    PUBLIC
        SDL3::SDL3
        Vulkan::Headers
        volk::volk
        GPUOpen::VulkanMemoryAllocator
        glm::glm
        Jolt
        $<$<BOOL:${KILN_PROFILE}>:Tracy::TracyClient>
        kiln_imgui # public: the game builds its debug panels with ImGui calls (debug_ui.hpp)
    PRIVATE
        vk-bootstrap::vk-bootstrap)

target_compile_definitions(kiln PUBLIC
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_FORCE_RADIANS
    VK_NO_PROTOTYPES
    $<$<BOOL:${KILN_PROFILE}>:KILN_PROFILE>
    $<$<AND:$<BOOL:${KILN_TRACK_ALLOCATIONS}>,$<NOT:$<AND:$<CONFIG:Debug>,$<BOOL:${KILN_SANITIZE}>>>>:KILN_TRACK_ALLOCATIONS>)

kiln_configure_target(kiln)

# Compiled into each executable that links Kiln (not the static library): it must override a libc symbol,
# and the linker wouldn't pull an otherwise unreferenced object out of the archive.
target_sources(kiln INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core/sanitizer_support.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core/new_delete.cpp)

# Kiln's GLSL includes (lighting.glsl, brdf.glsl, ...), for game shaders: kiln_add_shaders(... INCLUDE_DIRS ...).
set(KILN_SHADER_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders CACHE INTERNAL "Kiln's GLSL include directory")

kiln_add_shaders(kiln SOURCES
    shaders/brdf_lut.comp
    shaders/env.comp
    shaders/irradiance.comp
    shaders/fullscreen.vert
    shaders/lit.frag
    shaders/lit_coated.frag
    shaders/lit_conductor.frag
    shaders/mesh.vert
    shaders/motion.frag
    shaders/motion.vert
    shaders/particle.frag
    shaders/particle.vert
    shaders/shadow.vert
    shaders/sky.frag
    shaders/specular.comp
    shaders/sun_mesh.vert
    shaders/taa_resolve.frag
    shaders/ambient_occlusion.frag
    shaders/ambient_occlusion_upsample.frag
    shaders/tonemap.frag
    shaders/ui.frag
    shaders/ui.vert)

# The clang-cl ASan build (Debug, KilnOptions) links LLVM's dynamic ASan runtime, whose DLL ships in the compiler's
# resource directory rather than next to the linker: copied beside the executables, so the Debug build runs without
# PATH surgery. One target for all of them (kiln_configure_executable()): a copy per executable would race.
if(kiln_frontend_is_msvc AND kiln_compiler_is_clang AND KILN_SANITIZE AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    cmake_path(GET KILN_ASAN_RUNTIME_DLL FILENAME kiln_asan_name)
    cmake_path(APPEND CMAKE_RUNTIME_OUTPUT_DIRECTORY "${kiln_asan_name}" OUTPUT_VARIABLE kiln_asan_copy)
    add_custom_command(
        OUTPUT ${kiln_asan_copy}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${KILN_ASAN_RUNTIME_DLL} ${kiln_asan_copy}
        DEPENDS ${KILN_ASAN_RUNTIME_DLL}
        COMMENT "Copying the ASan runtime DLL next to the executables"
        VERBATIM)
    add_custom_target(kiln_asan_runtime DEPENDS ${kiln_asan_copy})
endif()

if(KILN_BUILD_TESTS)
    add_subdirectory(tests)
endif()
if(KILN_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
