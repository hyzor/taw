# One program each, built on nothing but Kiln.

add_executable(minimal minimal/main.cpp)
target_link_libraries(minimal PRIVATE kiln::render)
kiln_configure_executable(minimal)
kiln_add_run_test(minimal minimal ZERO_HEAP ARGS --run-for ${KILN_VERIFY_RUN_SECONDS})

# falling_boxes needs physics and text, and its font comes with ImGui.
if(KILN_PHYSICS AND KILN_UI AND KILN_DEBUG_UI)
    add_executable(falling-boxes falling_boxes/main.cpp)
    target_link_libraries(falling-boxes PRIVATE kiln::kiln)
    kiln_configure_executable(falling-boxes)

    # A font for its text: Roboto (Apache License 2.0), which comes with Dear ImGui's sources.
    cmake_path(APPEND imgui_SOURCE_DIR misc fonts Roboto-Medium.ttf OUTPUT_VARIABLE font)
    cmake_path(APPEND CMAKE_RUNTIME_OUTPUT_DIRECTORY fonts Roboto-Medium.ttf OUTPUT_VARIABLE font_copy)
    add_custom_command(
        OUTPUT ${font_copy}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${font} ${font_copy}
        DEPENDS ${font}
        COMMENT "Copying the example's font"
        VERBATIM)
    add_custom_target(kiln_example_font DEPENDS ${font_copy})
    add_dependencies(falling-boxes kiln_example_font)

    kiln_add_run_test(falling-boxes falling-boxes ZERO_HEAP ARGS --run-for ${KILN_VERIFY_RUN_SECONDS})
endif()
