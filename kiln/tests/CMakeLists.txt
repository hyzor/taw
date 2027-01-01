add_executable(kiln-tests
    audio.cpp
    debug_ui.cpp
    main.cpp
    particles.cpp
    physics.cpp
    platform.cpp
    presentation.cpp
    render/camera.cpp
    render/core.cpp
    render/environment.cpp
    render/gpu.cpp
    render/lit_support.cpp
    render/materials.cpp
    render/meshes.cpp
    render/motion.cpp
    render/references.cpp
    render/reflections.cpp
    render/shadows.cpp
    render/sky.cpp
    render/taa.cpp)
target_include_directories(kiln-tests PRIVATE .)
target_link_libraries(kiln-tests PRIVATE kiln::kiln)
kiln_configure_executable(kiln-tests)

kiln_add_shaders(kiln-tests SOURCES
    shaders/environment_sample_test.frag
    shaders/probe_capture_test.frag
    shaders/probe_sampling_test.frag
    shaders/scene_copy_test.frag
    shaders/sun_transmittance_test.frag
    INCLUDE_DIRS ${KILN_SHADER_INCLUDE_DIR})

kiln_add_run_test(kiln-self-test kiln-tests)
