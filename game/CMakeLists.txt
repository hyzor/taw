add_executable(taw
    src/benchmark.cpp
    src/bumper.cpp
    src/collapse.cpp
    src/course_driver.cpp
    src/course_files.cpp
    src/course_generator.cpp
    src/holed_track.cpp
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
    src/pickup.cpp
    src/progress.cpp
    src/settings.cpp
    src/main.cpp
    src/run.cpp
    src/shots.cpp
    src/taw_game.cpp
    src/wire_rail.cpp
    src/tests/camera.cpp
    src/tests/collapse.cpp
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

kiln_configure_executable(taw)

kiln_add_shaders(taw SOURCES
    shaders/brushed_steel.frag
    shaders/glass.frag
    shaders/glass_backdrop_test.frag
    shaders/glass_shadow.frag
    shaders/enamel.frag
    shaders/lamp.frag
    shaders/line.frag
    shaders/ghost.frag
    shaders/polished_metal.frag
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
    assets/audio/impact_beam_1.wav assets/audio/impact_beam_2.wav assets/audio/impact_beam_3.wav
    assets/audio/impact_plate_1.wav assets/audio/impact_plate_2.wav assets/audio/impact_plate_3.wav
    assets/audio/impact_wire_1.wav assets/audio/impact_wire_2.wav assets/audio/impact_wire_3.wav
    assets/audio/impact_brass_1.wav assets/audio/impact_brass_2.wav assets/audio/impact_brass_3.wav
    assets/audio/rolling.wav assets/audio/rolling_steel.wav assets/audio/wind.wav
    assets/audio/spinner.wav assets/audio/disk.wav
    assets/audio/whoosh_1.wav assets/audio/whoosh_2.wav assets/audio/whoosh_3.wav
    assets/audio/deck_short.wav assets/audio/deck_long.wav
    assets/audio/collapse_1.wav assets/audio/collapse_2.wav assets/audio/collapse_3.wav assets/audio/collapse_4.wav
    assets/audio/collapse_5.wav assets/audio/collapse_6.wav assets/audio/collapse_7.wav assets/audio/collapse_8.wav
    assets/audio/collapse_9.wav assets/audio/collapse_10.wav assets/audio/collapse_11.wav assets/audio/collapse_12.wav
    assets/audio/collapse_steel_1.wav assets/audio/collapse_steel_2.wav assets/audio/collapse_steel_3.wav
    assets/audio/creak_1.wav assets/audio/creak_2.wav assets/audio/creak_3.wav assets/audio/creak_4.wav assets/audio/creak_5.wav)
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

# Icons (PLAN 11.1), copied next to the executable (<build>/icons); assets/icons/README.md says how each is made.
set(TAW_ICON_SOURCES assets/icons/medal_bronze.png assets/icons/medal_silver.png assets/icons/medal_gold.png
    assets/icons/medal_creator.png assets/icons/disc_bronze.png assets/icons/disc_silver.png assets/icons/disc_gold.png
    assets/icons/disc_creator.png assets/icons/timer.png assets/icons/star.png
    assets/icons/flag_checkpoint.png assets/icons/flag_checkpoint_taken.png assets/icons/flag_finish.png
    assets/icons/arrow_back.png assets/icons/lock.png
    assets/icons/menu_resume.png assets/icons/menu_restart.png assets/icons/menu_courses.png
    assets/icons/menu_marbles.png assets/icons/menu_controls.png assets/icons/menu_settings.png assets/icons/menu_quit.png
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

# Verification tests (kiln/cmake/KilnTesting.cmake has the checks), run by `ctest --preset <preset>` and through the
# tools/verify.sh / tools/verify.ps1 wrappers.
kiln_add_run_test(self-test taw ARGS --self-test)
kiln_add_run_test(run taw ZERO_HEAP ARGS --run-for ${KILN_VERIFY_RUN_SECONDS})
# The playground has every piece, movers included (kinematic bodies moved every tick).
kiln_add_run_test(playground-run taw ZERO_HEAP ARGS --playground --run-for ${KILN_VERIFY_RUN_SECONDS})
# A screenshot (PLAN 10.2i slice 2): the swapchain copy and readback under validation and sanitizers, and the PNG.
# Not zero-heap: a capture allocates its readback by design. Written into the build tree, not the repo's screenshots/.
cmake_path(APPEND CMAKE_CURRENT_BINARY_DIR screenshot-test OUTPUT_VARIABLE taw_test_shots)
cmake_path(APPEND taw_test_shots benchmark latest 01-overview.png OUTPUT_VARIABLE taw_test_shot)
kiln_add_run_test(screenshot taw
    REQUIRE_FILE ${taw_test_shot} FRESH_DIR ${taw_test_shots}
    ARGS --screenshots --view overview --shots ${taw_test_shots})
