# GLSL -> SPIR-V compilation with glslc.
#
#   kiln_add_shaders(<target> SOURCES a.vert b.frag ... [INCLUDE_DIRS dir ...] [UNOPTIMIZED b.frag ...])
#
# Compiles each source to ${PROJECT_BINARY_DIR}/shaders/<name>.spv (e.g. tonemap.frag.spv),
# tracks #include dependencies through depfiles, and makes <target> depend on the result.
# INCLUDE_DIRS are searched for #include "..." after the source's own directory; game shaders pass
# ${KILN_SHADER_INCLUDE_DIR} to include Kiln's (e.g. lighting.glsl). All shaders share one output directory,
# so names must be unique across Kiln and the game.
# UNOPTIMIZED lists sources (spelled as in SOURCES) to compile without glslc's -O in every configuration, for shaders
# whose optimized SPIR-V misbehaves on a driver; the driver still optimizes them. Say why at the call.

find_program(GLSLC_PROGRAM glslc HINTS $ENV{VULKAN_SDK}/bin REQUIRED)

set(KILN_SHADER_OUTPUT_DIR ${PROJECT_BINARY_DIR}/shaders)

function(kiln_add_shaders target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "SOURCES;INCLUDE_DIRS;UNOPTIMIZED")
    foreach(source IN LISTS ARG_UNOPTIMIZED)
        if(NOT source IN_LIST ARG_SOURCES)
            message(FATAL_ERROR "kiln_add_shaders(${target}): UNOPTIMIZED ${source} is not in SOURCES")
        endif()
    endforeach()
    set(include_flags)
    foreach(dir IN LISTS ARG_INCLUDE_DIRS)
        list(APPEND include_flags -I ${dir})
    endforeach()

    set(outputs)
    foreach(source IN LISTS ARG_SOURCES)
        cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} OUTPUT_VARIABLE source_abs)
        cmake_path(GET source_abs FILENAME name)
        set(output ${KILN_SHADER_OUTPUT_DIR}/${name}.spv)
        set(release_optimization -O)
        if(source IN_LIST ARG_UNOPTIMIZED)
            set(release_optimization -O0)
        endif()

        add_custom_command(
            OUTPUT  ${output}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${KILN_SHADER_OUTPUT_DIR}
            COMMAND ${GLSLC_PROGRAM}
                    --target-env=vulkan1.3 -Werror
                    "$<IF:$<CONFIG:Debug>,-g,${release_optimization}>"
                    ${include_flags}
                    -MD -MF ${output}.d
                    -o ${output} ${source_abs}
            DEPENDS ${source_abs}
            DEPFILE ${output}.d
            COMMENT "Compiling shader ${name}"
            VERBATIM)
        list(APPEND outputs ${output})
    endforeach()

    add_custom_target(${target}_shaders DEPENDS ${outputs} SOURCES ${ARG_SOURCES})
    add_dependencies(${target} ${target}_shaders)
endfunction()
