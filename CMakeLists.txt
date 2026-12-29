cmake_minimum_required(VERSION 4.0)

project(taw
    VERSION 0.1.0
    DESCRIPTION "A glass marble rolling through wooden courses"
    LANGUAGES C CXX)

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are not supported. Use a preset: cmake --preset debug")
endif()

# Kiln's build options and toolchain settings; they apply to every target, so they come first.
include(kiln/cmake/KilnOptions.cmake)

# Verification tests (registered in game/CMakeLists.txt): `ctest --preset <preset>` runs the self tests and short game
# runs, on every OS.
enable_testing()

# Executable and compiled shaders land next to each other in the build dir.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})

include(cmake/TawDependencies.cmake)

# Kiln is developed here (HANDBOOK A-116), so its tests and examples are part of this build.
set(KILN_BUILD_TESTS ON)
set(KILN_BUILD_EXAMPLES ON)
add_subdirectory(kiln)
add_subdirectory(game)

add_test(NAME kiln-neutral COMMAND ${CMAKE_COMMAND} -P ${PROJECT_SOURCE_DIR}/tools/check_kiln_neutral.cmake)
