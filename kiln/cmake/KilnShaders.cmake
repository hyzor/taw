# GLSL -> SPIR-V compilation with glslc.
#
#   kiln_add_shaders(<target> SOURCES a.vert b.frag ... [INCLUDE_DIRS dir ...])
#
# Compiles each source to shaders/<name>.spv (e.g. tonemap.frag.spv) next to the executables, where Kiln loads them
# from (CMAKE_RUNTIME_OUTPUT_DIRECTORY, which the top level must set before adding Kiln),
# tracks #include dependencies through depfiles, and makes <target> depend on the result.
# INCLUDE_DIRS are searched for #include "..." after the source's own directory; game shaders pass
# ${KILN_SHADER_INCLUDE_DIR} to include Kiln's (e.g. lighting.glsl). All shaders share one output directory,
# so names must be unique across Kiln and the game.

find_program(GLSLC_PROGRAM glslc HINTS $ENV{VULKAN_SDK}/bin REQUIRED)

if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    message(FATAL_ERROR "Kiln: set CMAKE_RUNTIME_OUTPUT_DIRECTORY before add_subdirectory(<kiln>): shaders go beside the executable")
endif()

function(kiln_add_shaders target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "SOURCES;INCLUDE_DIRS")
    cmake_path(APPEND CMAKE_RUNTIME_OUTPUT_DIRECTORY shaders OUTPUT_VARIABLE output_dir)
    set(include_flags)
    foreach(dir IN LISTS ARG_INCLUDE_DIRS)
        list(APPEND include_flags -I ${dir})
    endforeach()

    set(outputs)
    foreach(source IN LISTS ARG_SOURCES)
        cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} OUTPUT_VARIABLE source_abs)
        cmake_path(GET source_abs FILENAME name)
        cmake_path(APPEND output_dir "${name}.spv" OUTPUT_VARIABLE output)

        add_custom_command(
            OUTPUT  ${output}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${output_dir}
            COMMAND ${GLSLC_PROGRAM}
                    --target-env=vulkan1.3 -Werror
                    "$<IF:$<CONFIG:Debug>,-g,-O>"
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
