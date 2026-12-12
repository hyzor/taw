add_executable(taw
    src/level.cpp
    src/marble.cpp
    src/metal.cpp
    src/main.cpp
    src/run.cpp
    src/self_test.cpp
    src/taw_game.cpp)

target_link_libraries(taw PRIVATE kiln::kiln tomlplusplus::tomlplusplus)
target_compile_definitions(taw PRIVATE TAW_VERSION="${PROJECT_VERSION}"
    # Level parse errors come back as values (HANDBOOK A-045); we don't write TOML.
    TOML_EXCEPTIONS=0 TOML_ENABLE_FORMATTERS=0)

kiln_configure_target(taw)

kiln_add_shaders(taw SOURCES
    shaders/glass.frag
    shaders/glass_backdrop_test.frag
    shaders/glass_shadow.frag
    shaders/metal.frag
    shaders/wood.frag
    INCLUDE_DIRS ${KILN_SHADER_INCLUDE_DIR})

# Level files are data: copied next to the executable (<build>/levels) whenever they change, so editing one and
# rebuilding is enough; `taw --level <path>` loads a file from anywhere without a rebuild.
set(TAW_LEVEL_SOURCES levels/level1.toml levels/level2.toml levels/level3.toml levels/playground.toml)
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
