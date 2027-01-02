cmake_minimum_required(VERSION 4.0)

project(taw
    VERSION 0.1.0
    DESCRIPTION "A glass marble rolling through wooden courses"
    LANGUAGES C CXX)

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are not supported. Use a preset: cmake --preset debug")
endif()

# Kiln, the engine, is a git submodule (HANDBOOK A-120).
if(NOT EXISTS ${PROJECT_SOURCE_DIR}/kiln/CMakeLists.txt)
    message(FATAL_ERROR "kiln/ is empty. Run: git submodule update --init")
endif()
# After a pull or a branch switch kiln/ stays where it was. Only a warning: trying Taw with another Kiln is how both are developed.
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(COMMAND ${GIT_EXECUTABLE} submodule status kiln WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
        OUTPUT_VARIABLE kiln_status ERROR_QUIET)
    if(kiln_status MATCHES "^\\+")
        message(WARNING "kiln/ isn't at the commit Taw pins. Unless you meant that, run: git submodule update")
    endif()
endif()

# Kiln's build options and toolchain settings; they apply to every target, so they come first.
include(kiln/cmake/KilnOptions.cmake)

# Verification tests (registered in game/CMakeLists.txt): `ctest --preset <preset>` runs the self tests and short game
# runs, on every OS.
enable_testing()

# Executable and compiled shaders land next to each other in the build dir.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})

include(cmake/TawDependencies.cmake)

# Kiln's own CI runs its tests and examples. FORCE: build directories from before the submodule have them on.
set(KILN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(KILN_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory(kiln)
add_subdirectory(game)
