add_library(kiln STATIC
    src/audio/audio.cpp
    src/audio/self_test.cpp
    src/core/alloc_tracker.cpp
    src/core/assert.cpp
    src/core/build_info.cpp
    src/core/file.cpp
    src/core/frame_arena.cpp
    src/core/frame_stats.cpp
    src/core/log.cpp
    src/debug_ui/debug_ui.cpp
    src/debug_ui/self_test.cpp
    src/platform/events.cpp
    src/platform/gamepad.cpp
    src/platform/image.cpp
    src/platform/keyboard.cpp
    src/platform/platform.cpp
    src/platform/self_test.cpp
    src/platform/virtual_gamepad.cpp
    src/platform/window.cpp
    src/physics/physics.cpp
    src/physics/self_test.cpp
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
    src/render/pipeline.cpp
    src/render/reflection_probe.cpp
    src/render/presentation_self_test.cpp
    src/render/renderer.cpp
    src/render/scene_color.cpp
    src/render/scene_draws.cpp
    src/render/shadow.cpp
    src/render/sky_draw.cpp
    src/render/swapchain.cpp
    src/render/temporal_resolve.cpp
    src/render/tests/camera.cpp
    src/render/tests/core.cpp
    src/render/tests/environment.cpp
    src/render/tests/gpu.cpp
    src/render/tests/lit_support.cpp
    src/render/tests/materials.cpp
    src/render/tests/meshes.cpp
    src/render/tests/motion.cpp
    src/render/tests/references.cpp
    src/render/tests/reflections.cpp
    src/render/tests/shadows.cpp
    src/render/tests/sky.cpp
    src/render/tests/taa.cpp
    src/render/tests/topics.cpp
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
# stb_truetype (PLAN 10.3c): font rasterisation for the game's own UI; header-only, SYSTEM so its code is quiet.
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
    shaders/environment_sample_test.frag
    shaders/irradiance.comp
    shaders/fullscreen.vert
    shaders/lit.frag
    shaders/lit_coated.frag
    shaders/lit_conductor.frag
    shaders/mesh.vert
    shaders/motion.frag
    shaders/motion.vert
    shaders/probe_capture_test.frag
    shaders/probe_sampling_test.frag
    shaders/scene_copy_test.frag
    shaders/shadow.vert
    shaders/sky.frag
    shaders/specular.comp
    shaders/sun_mesh.vert
    shaders/sun_transmittance_test.frag
    shaders/taa_resolve.frag
    shaders/ambient_occlusion.frag
    shaders/ambient_occlusion_upsample.frag
    shaders/tonemap.frag
    shaders/ui.frag
    shaders/ui.vert)
