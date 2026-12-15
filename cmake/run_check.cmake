# Runs the game once and fails if the run is not clean (PLAN Track X.1).
#
# CTest ignores a test's exit code once PASS_REGULAR_EXPRESSION is set, so the verification checks live here
# instead of in test properties: the exit code, forbidden output (sanitizer reports), and the required summaries
# (no leaked GPU allocations always; validation clean when REQUIRE_VALIDATION_CLEAN; zero steady-state heap
# allocations over some frames when REQUIRE_ZERO_HEAP). These are the same greps tools/verify.sh used to make.
# A `cmake -P` script, so the checks are identical on every OS.
#
# REQUIRE_FILE, when set, is a file the run must write. It must sit inside REQUIRE_FRESH_DIR, a test-owned output
# directory (marked as ours when created) wiped and recreated empty before the run, so one left by an earlier run
# doesn't pass and a preexisting unmarked directory is refused instead of cleared. Wiping the whole
# directory (CMake's REMOVE_RECURSE removes links themselves, it does not follow them) is safer than deleting the
# file through whatever may sit at its path in a reused build tree.
#
#   cmake -DTAW_EXE=<path to taw> -DTAW_ARGS="--run-for;5" \
#         -DREQUIRE_VALIDATION_CLEAN=ON -DREQUIRE_ZERO_HEAP=OFF \
#         [-DREQUIRE_FILE=<path> -DREQUIRE_FRESH_DIR=<dir>] -P cmake/run_check.cmake

cmake_minimum_required(VERSION 4.0)

if(NOT DEFINED TAW_EXE OR TAW_EXE STREQUAL "")
    message(FATAL_ERROR "run_check: TAW_EXE is required")
endif()
if(NOT DEFINED TAW_ARGS)
    set(TAW_ARGS "--self-test")
endif()

if(DEFINED REQUIRE_FILE AND NOT REQUIRE_FILE STREQUAL "" AND
   (NOT DEFINED REQUIRE_FRESH_DIR OR REQUIRE_FRESH_DIR STREQUAL ""))
    message(FATAL_ERROR "run_check: REQUIRE_FILE needs REQUIRE_FRESH_DIR (the fresh directory it must sit in)")
endif()
if(DEFINED REQUIRE_FRESH_DIR AND NOT REQUIRE_FRESH_DIR STREQUAL "")
    # Only ever wipe a directory this script created (its marker is inside): a reused build tree may hold unrelated
    # files at that path, and they are not ours to delete.
    set(marker "${REQUIRE_FRESH_DIR}/.taw-run-check-owned")
    if(EXISTS "${REQUIRE_FRESH_DIR}" AND NOT EXISTS "${marker}")
        message(FATAL_ERROR
            "run_check: '${REQUIRE_FRESH_DIR}' exists without a run_check ownership marker; refusing to clear it "
            "(remove it yourself if it is leftover test output)")
    endif()
    file(REMOVE_RECURSE "${REQUIRE_FRESH_DIR}")
    # REMOVE_RECURSE discards removal failures (a file still open on Windows, say): anything left behind would
    # make REQUIRE_FILE's freshness a lie, so fail here instead of recreating over the top of it.
    if(EXISTS "${REQUIRE_FRESH_DIR}" OR IS_SYMLINK "${REQUIRE_FRESH_DIR}")
        message(FATAL_ERROR "run_check: removing '${REQUIRE_FRESH_DIR}' failed; close whatever holds it and retry")
    endif()
    file(MAKE_DIRECTORY "${REQUIRE_FRESH_DIR}")
    file(WRITE "${marker}" "Created by cmake/run_check.cmake: test output directory, safe for it to wipe.\n")
endif()

execute_process(
    COMMAND "${TAW_EXE}" ${TAW_ARGS}
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error_output)
string(APPEND output "${error_output}")

# Show everything the game said, so `ctest -V` and failure output carry the full log.
message("---- taw output (${TAW_EXE} ${TAW_ARGS}) ----\n${output}---- end of taw output ----")

set(failures "")

if(NOT result STREQUAL "0")
    list(APPEND failures "exit code ${result}")
endif()

foreach(pattern "ERROR: AddressSanitizer" "ERROR: LeakSanitizer" "runtime error:")
    if(output MATCHES "${pattern}")
        list(APPEND failures "sanitizer report matching '${pattern}'")
    endif()
endforeach()

if(NOT output MATCHES "GPU memory: no leaked allocations")
    list(APPEND failures "GPU allocations leaked or leak check missing ('GPU memory: no leaked allocations' not found)")
endif()

if(REQUIRE_VALIDATION_CLEAN AND NOT output MATCHES "Vulkan validation: no errors or warnings")
    list(APPEND failures "Vulkan validation messages ('Vulkan validation: no errors or warnings' not found)")
endif()

if(REQUIRE_ZERO_HEAP)
    if(output MATCHES "Heap allocations in the frame loop: ([0-9]+) in steady state over ([0-9]+) frames")
        set(steady "${CMAKE_MATCH_1}")
        set(frames "${CMAKE_MATCH_2}")
        if(NOT steady STREQUAL "0")
            list(APPEND failures "${steady} heap allocation(s) in steady-state frames")
        elseif(frames EQUAL 0)
            list(APPEND failures "no steady-state frames (run longer than the 1 s warm-up)")
        endif()
    else()
        list(APPEND failures "heap allocation summary missing (tracking off?)")
    endif()
endif()

if(DEFINED REQUIRE_FILE AND NOT REQUIRE_FILE STREQUAL "" AND NOT EXISTS "${REQUIRE_FILE}")
    list(APPEND failures "'${REQUIRE_FILE}' was not written")
endif()

if(failures)
    string(JOIN "\n - " failure_text ${failures})
    message(FATAL_ERROR "run_check failed:\n - ${failure_text}")
endif()

message(STATUS "run_check: clean run")
