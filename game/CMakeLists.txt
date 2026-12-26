add_executable(taw
    src/benchmark.cpp
    src/course_driver.cpp
    src/course_files.cpp
    src/course_generator.cpp
    src/course_line.cpp
    src/courses.cpp
    src/debug_panel.cpp
    src/ghost.cpp
    src/hud.cpp
    src/icons.cpp
    src/ui_preview.cpp
    src/level.cpp
    src/marble.cpp
    src/medals.cpp
    src/menu.cpp
    src/progress.cpp
    src/settings.cpp
    src/main.cpp
    src/run.cpp
    src/shots.cpp
    src/taw_game.cpp
    src/tests/camera.cpp
    src/tests/controller.cpp
    src/tests/game.cpp
    src/tests/generator.cpp
    src/tests/glass.cpp
    src/tests/levels.cpp
    src/tests/marble.cpp
    src/tests/pieces.cpp
    src/tests/run.cpp
    src/tests/saves.cpp
    src/tests/self_test.cpp
    src/tests/shots.cpp
    src/tests/sounds.cpp
    src/tests/support.cpp
    src/tests/ui.cpp)
target_include_directories(taw PRIVATE src)

target_link_libraries(taw PRIVATE kiln::kiln tomlplusplus::tomlplusplus)
target_compile_definitions(taw PRIVATE TAW_VERSION="${PROJECT_VERSION}"
    # Level parse errors come back as values (HANDBOOK A-045); we don't write TOML.
    TOML_EXCEPTIONS=0 TOML_ENABLE_FORMATTERS=0)

kiln_configure_target(taw)

# The clang-cl ASan build (Debug, KilnOptions) links LLVM's dynamic ASan runtime, whose DLL ships in the
# compiler's resource directory rather than next to the linker: copy it beside the executable so the Debug
# build runs without PATH surgery. (On ELF targets ASan is statically linked and there is nothing to copy.)
if(kiln_frontend_is_msvc AND kiln_compiler_is_clang AND KILN_SANITIZE AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_custom_command(TARGET taw POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${KILN_ASAN_RUNTIME_DLL} $<TARGET_FILE_DIR:taw>
        COMMENT "Copying the ASan runtime DLL next to taw")
endif()

kiln_add_shaders(taw SOURCES
    shaders/brushed_steel.frag
    shaders/glass.frag
    shaders/glass_backdrop_test.frag
    shaders/glass_shadow.frag
    shaders/line.frag
    shaders/wood.frag
    INCLUDE_DIRS ${KILN_SHADER_INCLUDE_DIR})

# Level files are data: copied next to the executable (<build>/levels) whenever they change, so editing one and
# rebuilding is enough; `taw --level <path>` loads a file from anywhere without a rebuild.
set(TAW_LEVEL_SOURCES levels/benchmark.toml levels/level1.toml levels/level2.toml levels/level3.toml levels/level4.toml levels/level5.toml levels/playground.toml levels/tutorial.toml)
set(TAW_LEVEL_OUTPUTS)
foreach(level ${TAW_LEVEL_SOURCES})
    get_filename_component(name ${level} NAME)
    set(output ${PROJECT_BINARY_DIR}/levels/${name})
    add_custom_command(
        OUTPUT ${output}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/${level} ${output}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${level}
        COMMENT "Copying level ${name}"
        VERBATIM)
    list(APPEND TAW_LEVEL_OUTPUTS ${output})
endforeach()
add_custom_target(taw_levels DEPENDS ${TAW_LEVEL_OUTPUTS})
add_dependencies(taw taw_levels)

# Sound clips (PLAN Track A), copied next to the executable (<build>/audio) the same way.
set(TAW_AUDIO_SOURCES assets/audio/checkpoint.wav assets/audio/finish.wav
    assets/audio/impact_block_1.wav assets/audio/impact_block_2.wav assets/audio/impact_block_3.wav
    assets/audio/impact_floor_1.wav assets/audio/impact_floor_2.wav assets/audio/impact_floor_3.wav
    assets/audio/impact_steel_1.wav assets/audio/impact_steel_2.wav assets/audio/impact_steel_3.wav
    assets/audio/rolling.wav)
set(TAW_AUDIO_OUTPUTS)
foreach(clip ${TAW_AUDIO_SOURCES})
    get_filename_component(name ${clip} NAME)
    set(output ${PROJECT_BINARY_DIR}/audio/${name})
    add_custom_command(
        OUTPUT ${output}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/${clip} ${output}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${clip}
        COMMENT "Copying sound ${name}"
        VERBATIM)
    list(APPEND TAW_AUDIO_OUTPUTS ${output})
endforeach()
add_custom_target(taw_audio DEPENDS ${TAW_AUDIO_OUTPUTS})
add_dependencies(taw taw_audio)

# Font (PLAN 10.3c), copied next to the executable (<build>/fonts) with its licence.
set(TAW_FONT_SOURCES assets/fonts/FiraSans-Regular.ttf assets/fonts/FiraSans-SemiBold.ttf assets/fonts/OFL.txt)
set(TAW_FONT_OUTPUTS)
foreach(asset ${TAW_FONT_SOURCES})
    get_filename_component(name ${asset} NAME)
    set(output ${PROJECT_BINARY_DIR}/fonts/${name})
    add_custom_command(
        OUTPUT ${output}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/${asset} ${output}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${asset}
        COMMENT "Copying font asset ${name}"
        VERBATIM)
    list(APPEND TAW_FONT_OUTPUTS ${output})
endforeach()
add_custom_target(taw_fonts DEPENDS ${TAW_FONT_OUTPUTS})
add_dependencies(taw taw_fonts)

# Icons (PLAN 11.1), copied next to the executable (<build>/icons); tools/ui_icons.cmake cuts them from their sources.
set(TAW_ICON_SOURCES assets/icons/medal_bronze.png assets/icons/medal_silver.png assets/icons/medal_gold.png
    assets/icons/medal_creator.png assets/icons/disc_bronze.png assets/icons/disc_silver.png assets/icons/disc_gold.png
    assets/icons/disc_creator.png assets/icons/timer.png
    assets/icons/flag_checkpoint.png assets/icons/flag_checkpoint_taken.png assets/icons/flag_finish.png
    assets/icons/arrow_back.png assets/icons/lock.png
    assets/icons/marble_1.png assets/icons/marble_2.png assets/icons/marble_3.png assets/icons/marble_4.png
    assets/icons/marble_5.png assets/icons/marble_6.png assets/icons/marble_7.png assets/icons/marble_8.png)
set(TAW_ICON_OUTPUTS)
foreach(asset ${TAW_ICON_SOURCES})
    get_filename_component(name ${asset} NAME)
    set(output ${PROJECT_BINARY_DIR}/icons/${name})
    add_custom_command(
        OUTPUT ${output}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/${asset} ${output}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${asset}
        COMMENT "Copying icon ${name}"
        VERBATIM)
    list(APPEND TAW_ICON_OUTPUTS ${output})
endforeach()
add_custom_target(taw_icons DEPENDS ${TAW_ICON_OUTPUTS})
add_dependencies(taw taw_icons)

# The courses' pictures (PLAN 18.2), copied next to the executable (<build>/courses); tools/course_pictures.cmake takes them.
set(TAW_PICTURE_SOURCES assets/courses/level1.png assets/courses/level2.png assets/courses/level3.png
    assets/courses/level4.png assets/courses/level5.png assets/courses/tutorial.png)
set(TAW_PICTURE_OUTPUTS)
foreach(asset ${TAW_PICTURE_SOURCES})
    get_filename_component(name ${asset} NAME)
    set(output ${PROJECT_BINARY_DIR}/courses/${name})
    add_custom_command(
        OUTPUT ${output}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/${asset} ${output}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${asset}
        COMMENT "Copying course picture ${name}"
        VERBATIM)
    list(APPEND TAW_PICTURE_OUTPUTS ${output})
endforeach()
add_custom_target(taw_pictures DEPENDS ${TAW_PICTURE_OUTPUTS})
add_dependencies(taw taw_pictures)

# Verification tests (PLAN Track X.1): the checks tools/verify.sh used to make by grepping run logs, now CTest
# tests driven by cmake/run_check.cmake, so they are identical on every OS (`ctest --preset <preset>`, and
# through the tools/verify.sh / tools/verify.ps1 wrappers). Debug runs must be validation-clean; Release game
# runs must make zero heap allocations in steady-state frames (the self test is exempt, as before: it allocates
# by design). All tests need a GPU and a display (or lavapipe + offscreen), hence the `gpu` label.
if(NOT KILN_VERIFY_RUN_SECONDS MATCHES "^[0-9]+$")
    message(FATAL_ERROR "KILN_VERIFY_RUN_SECONDS must be a whole number of seconds, got '${KILN_VERIFY_RUN_SECONDS}'")
endif()
set(taw_validation_clean OFF)
set(taw_zero_heap OFF)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(taw_validation_clean ON)
elseif(CMAKE_BUILD_TYPE STREQUAL "Release")
    set(taw_zero_heap ON)
endif()

# add_taw_verification_test(<name> <zero heap ON/OFF> [REQUIRE_FILE <path>] [FRESH_DIR <dir>] <taw arguments>...):
# REQUIRE_FILE is a file the run must write, inside FRESH_DIR, a test-owned directory run_check wipes before the run.
function(add_taw_verification_test test_name zero_heap)
    cmake_parse_arguments(PARSE_ARGV 2 arg "" "REQUIRE_FILE;FRESH_DIR" "")
    add_test(NAME ${test_name}
        COMMAND ${CMAKE_COMMAND}
            -DTAW_EXE=$<TARGET_FILE:taw>
            "-DTAW_ARGS=${arg_UNPARSED_ARGUMENTS}"
            -DREQUIRE_VALIDATION_CLEAN=${taw_validation_clean}
            -DREQUIRE_ZERO_HEAP=${zero_heap}
            "-DREQUIRE_FILE=${arg_REQUIRE_FILE}"
            "-DREQUIRE_FRESH_DIR=${arg_FRESH_DIR}"
            -P ${PROJECT_SOURCE_DIR}/cmake/run_check.cmake)
    # Startup (IBL generation, shader compile on a cold pipeline cache) plus the run itself.
    math(EXPR taw_timeout "${KILN_VERIFY_RUN_SECONDS} + 600")
    set_tests_properties(${test_name} PROPERTIES LABELS gpu TIMEOUT ${taw_timeout})
endfunction()

add_taw_verification_test(self-test OFF --self-test)
add_taw_verification_test(run ${taw_zero_heap} --run-for ${KILN_VERIFY_RUN_SECONDS})
# The playground has every piece, movers included (kinematic bodies moved every tick).
add_taw_verification_test(playground-run ${taw_zero_heap} --playground --run-for ${KILN_VERIFY_RUN_SECONDS})
# A screenshot (PLAN 10.2i slice 2): the swapchain copy and readback under validation and sanitizers, and the PNG.
# Not zero-heap: a capture allocates its readback by design. Written into the build tree, not the repo's screenshots/.
set(taw_test_shots ${CMAKE_CURRENT_BINARY_DIR}/test-shots)
add_taw_verification_test(screenshot OFF REQUIRE_FILE ${taw_test_shots}/benchmark/latest/01-overview.png
    FRESH_DIR ${taw_test_shots}
    --screenshots --view overview --shots ${taw_test_shots})
