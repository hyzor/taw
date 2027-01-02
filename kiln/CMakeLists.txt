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

# The parts beyond core and render. Off: not built, and the libraries only they need aren't downloaded.
option(KILN_PHYSICS "Build kiln::physics (Jolt)" ON)
option(KILN_AUDIO "Build kiln::audio" ON)
option(KILN_UI "Build kiln::ui, text and plates for the player" ON)
option(KILN_DEBUG_UI "Build kiln::debug_ui (Dear ImGui)" ON)
set(kiln_all_parts OFF)
if(KILN_PHYSICS AND KILN_AUDIO AND KILN_UI AND KILN_DEBUG_UI)
    set(kiln_all_parts ON)
endif()

set(kiln_tests_default OFF)
if(PROJECT_IS_TOP_LEVEL AND kiln_all_parts)
    set(kiln_tests_default ON)
endif()
option(KILN_BUILD_TESTS "Build kiln-tests, Kiln's self tests (needs every part)" ${kiln_tests_default})
if(KILN_BUILD_TESTS AND NOT kiln_all_parts)
    message(FATAL_ERROR "Kiln: kiln-tests needs every part: turn KILN_BUILD_TESTS off, or KILN_PHYSICS, KILN_AUDIO, KILN_UI and KILN_DEBUG_UI on")
endif()
option(KILN_BUILD_EXAMPLES "Build the programs in examples/" ${PROJECT_IS_TOP_LEVEL})

include(cmake/KilnDependencies.cmake)
include(cmake/KilnShaders.cmake)
include(cmake/KilnTesting.cmake)

# A static library of its own for each part, so that a program links only what it names: kiln_add_part(<part> SOURCES ...)
# makes kiln_<part>, known as kiln::<part>.
function(kiln_add_part part)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "SOURCES")
    add_library(kiln_${part} STATIC ${ARG_SOURCES})
    add_library(kiln::${part} ALIAS kiln_${part})
    target_include_directories(kiln_${part} PUBLIC include PRIVATE src)
    kiln_configure_target(kiln_${part})
endfunction()

# --- core: the game loop, logging, files; the window and input (src/platform), which the loop reads ---
kiln_add_part(core SOURCES
    src/core/alloc_tracker.cpp
    src/core/assert.cpp
    src/core/build_info.cpp
    src/core/file.cpp
    src/core/frame_arena.cpp
    src/core/frame_stats.cpp
    src/core/log.cpp
    src/platform/events.cpp
    src/platform/gamepad.cpp
    src/platform/image.cpp
    src/platform/keyboard.cpp
    src/platform/platform.cpp
    src/platform/virtual_gamepad.cpp
    src/platform/window.cpp)
configure_file(src/kiln_config.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/kiln_config.hpp @ONLY)
target_include_directories(kiln_core PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(kiln_core
    PUBLIC
        SDL3::SDL3
        glm::glm
        $<$<BOOL:${KILN_PROFILE}>:Tracy::TracyClient>
    PRIVATE
        volk::volk) # the versions log_build_info() reports
target_compile_definitions(kiln_core PUBLIC
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_FORCE_RADIANS
    VK_NO_PROTOTYPES
    $<$<BOOL:${KILN_PROFILE}>:KILN_PROFILE>
    $<$<AND:$<BOOL:${KILN_TRACK_ALLOCATIONS}>,$<NOT:$<AND:$<CONFIG:Debug>,$<BOOL:${KILN_SANITIZE}>>>>:KILN_TRACK_ALLOCATIONS>)
# Compiled into each executable that links Kiln (not the static libraries): it must override a libc symbol,
# and the linker wouldn't pull an otherwise unreferenced object out of the archive.
set(kiln_is_executable $<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>)
target_sources(kiln_core INTERFACE
    $<${kiln_is_executable}:${CMAKE_CURRENT_SOURCE_DIR}/src/core/sanitizer_support.cpp>
    $<${kiln_is_executable}:${CMAKE_CURRENT_SOURCE_DIR}/src/core/new_delete.cpp>)

# --- render: the renderer, with the generated meshes and the scene it draws ---
kiln_add_part(render SOURCES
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
    src/scene/scene.cpp)
target_link_libraries(kiln_render
    PUBLIC
        kiln::core
        Vulkan::Headers
        volk::volk
        GPUOpen::VulkanMemoryAllocator
    PRIVATE
        vk-bootstrap::vk-bootstrap)

# --- The optional parts ---
if(KILN_PHYSICS)
    kiln_add_part(physics SOURCES src/physics/physics.cpp)
    target_link_libraries(kiln_physics PUBLIC kiln::core Jolt)
endif()
if(KILN_AUDIO)
    kiln_add_part(audio SOURCES src/audio/audio.cpp)
    target_link_libraries(kiln_audio PUBLIC kiln::core)
endif()
if(KILN_UI)
    kiln_add_part(ui SOURCES src/ui/ui.cpp)
    # stb_truetype: font rasterisation; header-only, SYSTEM so its code is quiet.
    target_include_directories(kiln_ui SYSTEM PRIVATE ${stb_SOURCE_DIR})
    target_link_libraries(kiln_ui PUBLIC kiln::render)
endif()
if(KILN_DEBUG_UI)
    kiln_add_part(debug_ui SOURCES src/debug_ui/debug_ui.cpp)
    # kiln_imgui is public: the game builds its debug panels with ImGui calls (debug_ui.hpp).
    target_link_libraries(kiln_debug_ui PUBLIC kiln::render kiln_imgui)
endif()

# Every part that is built, for a program that doesn't choose.
add_library(kiln INTERFACE)
add_library(kiln::kiln ALIAS kiln)
foreach(part IN ITEMS core render physics audio ui debug_ui)
    if(TARGET kiln_${part})
        target_link_libraries(kiln INTERFACE kiln_${part})
    endif()
endforeach()

# Kiln's GLSL includes (lighting.glsl, brdf.glsl, ...), for game shaders: kiln_add_shaders(... INCLUDE_DIRS ...).
set(KILN_SHADER_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders CACHE INTERNAL "Kiln's GLSL include directory")

kiln_add_shaders(kiln_render SOURCES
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
    shaders/tonemap.frag)
if(KILN_UI)
    kiln_add_shaders(kiln_ui SOURCES shaders/ui.frag shaders/ui.vert)
endif()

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
