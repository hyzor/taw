cmake_minimum_required(VERSION 4.0)

project(taw
    VERSION 0.1.0
    DESCRIPTION "A glass marble rolling through wooden courses"
    LANGUAGES C CXX)

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are not supported. Use a preset: cmake --preset debug")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Executable and compiled shaders land next to each other in the build dir.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})

list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)
include(KilnOptions)
include(KilnDependencies)
include(KilnShaders)

add_subdirectory(kiln)
add_subdirectory(game)
