# Build options, toolchain tweaks and per-target settings for Kiln and Taw.

option(KILN_PROFILE "Enable Tracy profiling" OFF)
option(KILN_SANITIZE "Enable AddressSanitizer + UndefinedBehaviorSanitizer (Debug only)" ON)
option(KILN_WARNINGS_AS_ERRORS "Treat compiler warnings as errors in Kiln/Taw code" ON)
option(KILN_NATIVE_ARCH "Optimize for the build machine's CPU (not for distributed builds)" OFF)
# Counts every C++ heap allocation to catch allocations in the frame loop (HANDBOOK A-032). Not in sanitizer
# builds: ASan provides its own operator new.
option(KILN_TRACK_ALLOCATIONS "Count heap allocations (all builds except Debug with sanitizers)" ON)
# Seconds each `taw --run-for` verification test (ctest, PLAN Track X.1) runs the game for. tools/verify.sh and
# tools/verify.ps1 pass their seconds argument here.
set(KILN_VERIFY_RUN_SECONDS "5" CACHE STRING "Seconds the ctest run/playground-run tests run the game for")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# --- Toolchain ---------------------------------------------------------------

find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
    set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
endif()

if(NOT MSVC)
    find_program(LLD_PROGRAM ld.lld)
    if(LLD_PROGRAM)
        set(CMAKE_LINKER_TYPE LLD)
    endif()
endif()

# Link-time optimization for optimized builds, applied to dependencies as well.
include(CheckIPOSupported)
check_ipo_supported(RESULT KILN_IPO_SUPPORTED OUTPUT KILN_IPO_ERROR LANGUAGES C CXX)
if(KILN_IPO_SUPPORTED)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
else()
    message(STATUS "LTO not supported: ${KILN_IPO_ERROR}")
endif()

# Profile builds are Release builds with symbols, so measurements match what ships.
if(KILN_PROFILE AND NOT MSVC)
    add_compile_options(-g)
endif()

if(KILN_NATIVE_ARCH AND NOT MSVC)
    add_compile_options(-march=native)
endif()

# --- Per-target settings -----------------------------------------------------

# Applies warnings, sanitizers and common definitions to a first-party target.
function(kiln_configure_target target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        if(KILN_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic
            -Wshadow -Wconversion -Wsign-conversion
            -Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual
            -Wcast-align -Wnull-dereference -Wdouble-promotion
            -Wimplicit-fallthrough -Wformat=2
            # Partial designated initializers (zeroing the rest) are the idiomatic way to fill Vulkan structs.
            # See HANDBOOK F-008.
            -Wno-missing-field-initializers
            $<$<CXX_COMPILER_ID:Clang>:-Wno-missing-designated-field-initializers>)
        if(KILN_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()

        if(KILN_SANITIZE)
            set(san_flags -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
            target_compile_options(${target} PRIVATE $<$<CONFIG:Debug>:${san_flags}>)
            target_link_options(${target} PRIVATE $<$<CONFIG:Debug>:${san_flags}>)
            target_compile_definitions(${target} PRIVATE $<$<CONFIG:Debug>:KILN_SANITIZE>)
        endif()
    endif()
endfunction()
