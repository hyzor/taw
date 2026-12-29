# Build options, toolchain settings and per-target settings for Kiln and the game on it.
#
# Included at the top level, before any target: by Kiln itself when it builds alone, else by the game before it adds
# Kiln (kiln/CMakeLists.txt checks). The settings are directory-wide, so they must sit above both.

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# We use headers, not C++20 modules (HANDBOOK A-001). Without this, CMake scans every C++23 file for modules,
# which adds a step per file and puts build-time .modmap files into compile_commands.json (breaks clang-tidy).
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

option(KILN_PROFILE "Enable Tracy profiling" OFF)
option(KILN_SANITIZE "Enable AddressSanitizer + UndefinedBehaviorSanitizer (Debug only)" ON)
option(KILN_WARNINGS_AS_ERRORS "Treat compiler warnings as errors in Kiln and the game" ON)
option(KILN_NATIVE_ARCH "Optimize for the build machine's CPU (not for distributed builds)" OFF)
# Counts every C++ heap allocation to catch allocations in the frame loop (HANDBOOK A-032). Not in sanitizer
# builds: ASan provides its own operator new.
option(KILN_TRACK_ALLOCATIONS "Count heap allocations (all builds except Debug with sanitizers)" ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# --- Toolchain ---------------------------------------------------------------

# The compiler (Clang vs MSVC, CMAKE_CXX_COMPILER_ID) and its front end (GNU-style vs MSVC-style flags,
# CMAKE_CXX_COMPILER_FRONTEND_VARIANT) are different axes: clang-cl is a Clang compiler with an MSVC front
# end, and CMake sets MSVC for both cl.exe and clang-cl. Toolchain choices below key off the two separately,
# so clang-cl gets Clang warnings and sanitizers with MSVC-front-end flags.
set(kiln_compiler_is_clang OFF)
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set(kiln_compiler_is_clang ON)
endif()
set(kiln_frontend_is_msvc OFF)
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    set(kiln_frontend_is_msvc ON)
endif()

# CMake's Debug flags for MSVC front ends link the debug CRT (/MDd), which AddressSanitizer refuses ("doesn't
# support linking with debug runtime libraries yet"). With clang-cl ASan on, the whole build - dependencies
# included, so STL types match across targets - uses the release CRT (/MD) even in Debug (Release already does).
if(kiln_frontend_is_msvc AND kiln_compiler_is_clang AND KILN_SANITIZE)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
endif()

# Debug at -O1, dependencies included: the sanitizers check the same things as at -O0, and the self test took 7 s instead of
# 115 (HANDBOOK A-112). To step through code with every variable visible: -DKILN_DEBUG_OPTIMIZE=OFF.
# clang-cl gets it through /clang:, which puts it after CMake's own /Ob0 /Od; without -finline, /Ob0 would still keep every
# small function a call. cl.exe keeps /Od: its /RTC1 doesn't go with optimization.
option(KILN_DEBUG_OPTIMIZE "Compile Debug at -O1 instead of -O0" ON)
if(KILN_DEBUG_OPTIMIZE AND NOT kiln_frontend_is_msvc)
    add_compile_options($<$<CONFIG:Debug>:-O1>)
elseif(KILN_DEBUG_OPTIMIZE AND kiln_compiler_is_clang)
    add_compile_options("$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/clang:-O1;/clang:-finline>")
endif()

# Compiler cache: a launcher given by the caller (-DCMAKE_<LANG>_COMPILER_LAUNCHER, or the environment variable of that
# name, which CMake reads into the cache) wins; otherwise ccache if installed. Windows CI passes sccache: ccache can't
# cache clang-cl's -clang: options (HANDBOOK F-039), and taking ccache whenever it was found overrode that: every
# Windows CI build ran uncached, sccache seeing no compiles (HANDBOOK F-053).
find_program(CCACHE_PROGRAM ccache)
foreach(lang C CXX)
    if(CCACHE_PROGRAM AND NOT CMAKE_${lang}_COMPILER_LAUNCHER)
        set(CMAKE_${lang}_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
    endif()
endforeach()
# sccache can't cache MSVC-style precompiled-header compiles (/Yc, /Yu): with it on clang-cl, PCH would leave Jolt,
# most of the build, uncached.
string(TOLOWER "${CMAKE_CXX_COMPILER_LAUNCHER}" kiln_launcher) # Windows paths: any case, e.g. SCCACHE.EXE
if(kiln_frontend_is_msvc AND kiln_launcher MATCHES "sccache")
    set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
endif()
message(STATUS "Compiler launcher: ${CMAKE_CXX_COMPILER_LAUNCHER}")

# lld on every supported target. For GNU front ends that is CMAKE_LINKER_TYPE=LLD (ld.lld). For clang-cl we
# deliberately do not set it: clang-cl already drives lld-link itself, and LINKER_TYPE would bypass the
# driver and silently drop driver flags such as -fsanitize=address at link time (measured 2026-12-12).
# (cl.exe keeps the MSVC linker; it is not a supported target in the first pass.)
if(NOT kiln_frontend_is_msvc)
    find_program(LLD_PROGRAM ld.lld)
    if(LLD_PROGRAM)
        set(CMAKE_LINKER_TYPE LLD)
    endif()
endif()

# clang-cl ASan annotates STL string objects (/failifmismatch:annotate_string), so ASan and non-ASan objects
# cannot link together on this front end (lld-link error). Instrument dependencies as well in that build;
# first-party targets get the same flag again from kiln_configure_target (harmless), plus the KILN_SANITIZE
# definition only they need.
#
# At link time CMake drives lld-link itself for clang-cl, bypassing the compiler driver, so -fsanitize=address
# as a link option is ignored (unknown argument) and the ASan runtime never arrives. Link the dynamic ASan
# runtime library explicitly instead (the /MD runtime, matching the CRT choice above); its DLL must then be
# findable at run time, i.e. LLVM's bin directory on PATH (see README).
if(kiln_frontend_is_msvc AND kiln_compiler_is_clang AND KILN_SANITIZE)
    add_compile_options($<$<CONFIG:Debug>:-fsanitize=address>)
    execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-resource-dir
        OUTPUT_VARIABLE kiln_clang_resource_dir OUTPUT_STRIP_TRAILING_WHITESPACE)
    find_library(KILN_ASAN_RUNTIME NAMES clang_rt.asan_dynamic-x86_64
        PATHS "${kiln_clang_resource_dir}/lib/windows" NO_DEFAULT_PATH REQUIRED)
    # The thunk archive provides __asan_shadow_memory_dynamic_address & friends; the driver links both.
    find_library(KILN_ASAN_RUNTIME_THUNK NAMES clang_rt.asan_dynamic_runtime_thunk-x86_64
        PATHS "${kiln_clang_resource_dir}/lib/windows" NO_DEFAULT_PATH REQUIRED)
    # The DLL itself: kiln/CMakeLists.txt copies it next to the executables on Debug builds.
    find_file(KILN_ASAN_RUNTIME_DLL NAMES clang_rt.asan_dynamic-x86_64.dll
        PATHS "${kiln_clang_resource_dir}/lib/windows" NO_DEFAULT_PATH REQUIRED)
    add_link_options($<$<CONFIG:Debug>:${KILN_ASAN_RUNTIME}> $<$<CONFIG:Debug>:${KILN_ASAN_RUNTIME_THUNK}> $<$<CONFIG:Debug>:/INCREMENTAL:NO>)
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
if(KILN_PROFILE)
    if(kiln_frontend_is_msvc)
        # No /DEBUG at link: lld-link's full PDB merge over LTO objects ran past 800 CPU-seconds without
        # finishing on this project (measured 2026-12-13, HANDBOOK F-038); /DEBUG:FASTLINK is unsupported in
        # lld-link. /Zi still embeds CodeView in the objects, so the symbols are there if linked manually.
        add_compile_options(/Zi)
    else()
        add_compile_options(-g)
    endif()
endif()

# -march=native works for Clang on both front ends (clang-cl accepts -m flags, as Jolt's own flags show) and
# for GCC; cl.exe is skipped.
if(KILN_NATIVE_ARCH AND (kiln_compiler_is_clang OR NOT kiln_frontend_is_msvc))
    add_compile_options(-march=native)
endif()

# --- Per-target settings -----------------------------------------------------

# Applies warnings, sanitizers and common definitions to a first-party target.
function(kiln_configure_target target)
    if(kiln_frontend_is_msvc)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        if(kiln_compiler_is_clang)
            # clang-cl gets the same warning set as GNU clang below (clang-cl accepts -W... flags), after /W4:
            # /W4 (re)enables -Wmissing-designated-field-initializers, so the -Wno-missing-... suppressions
            # only stick behind it (measured on Windows, 2026-12-12). Partial designated initializers are our
            # idiom for Vulkan structs (HANDBOOK F-008). No -Wall: with an MSVC front end it expands to a much
            # larger group set than GNU -Wall (unsafe-buffer-usage, -Wpadded, lifetime-safety suggestions,
            # global-constructors, ...); /W4 is this front end's -Wall.
            target_compile_options(${target} PRIVATE
                -Wextra -Wpedantic
                -Wshadow -Wconversion -Wsign-conversion
                -Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual
                -Wcast-align -Wnull-dereference -Wdouble-promotion
                -Wimplicit-fallthrough -Wformat=2
                # clang-cl maps -Wpedantic onto the C++98-compatibility warning groups; /permissive- is the
                # pedantic mode here, so silence the groups it would otherwise error on for all our C++23 code.
                -Wno-c++98-compat -Wno-c++98-compat-pedantic
                -Wno-missing-field-initializers
                -Wno-missing-designated-field-initializers)
        endif()
        if(KILN_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
        if(kiln_compiler_is_clang AND KILN_SANITIZE)
            # AddressSanitizer only on Windows: UBSan with clang-cl is untested, so undefined-behaviour
            # coverage comes from the Linux Debug build (HANDBOOK A-058). LeakSanitizer does
            # not exist on Windows; GPU leaks are still caught by the VMA and validation checks in the tests.
            # (No -fno-omit-frame-pointer: clang-cl rejects it as an unknown argument.)
            set(san_flags -fsanitize=address)
            target_compile_options(${target} PRIVATE $<$<CONFIG:Debug>:${san_flags}>)
            # No link option here: CMake links clang-cl executables through lld-link directly, and the ASan
            # runtime library is linked globally in the toolchain section above instead.
            target_compile_definitions(${target} PRIVATE $<$<CONFIG:Debug>:KILN_SANITIZE>)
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

# kiln_configure_target() for an executable: it also gets the ASan runtime DLL beside it where one is needed.
function(kiln_configure_executable target)
    kiln_configure_target(${target})
    if(TARGET kiln_asan_runtime)
        add_dependencies(${target} kiln_asan_runtime)
    endif()
endfunction()
