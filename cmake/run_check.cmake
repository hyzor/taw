# Runs the game once and fails if the run is not clean (PLAN Track X.1).
#
# CTest ignores a test's exit code once PASS_REGULAR_EXPRESSION is set, so the verification checks live here
# instead of in test properties: the exit code, forbidden output (sanitizer reports), and the required summaries
# (no leaked GPU allocations always; validation clean when REQUIRE_VALIDATION_CLEAN; zero steady-state heap
# allocations over some frames when REQUIRE_ZERO_HEAP). These are the same greps tools/verify.sh used to make.
# A `cmake -P` script, so the checks are identical on every OS.
#
# REQUIRE_FILE, when set, is a file the run must write (deleted first, so one left by an earlier run doesn't pass).
#
#   cmake -DTAW_EXE=<path to taw> -DTAW_ARGS="--run-for;5" \
#         -DREQUIRE_VALIDATION_CLEAN=ON -DREQUIRE_ZERO_HEAP=OFF [-DREQUIRE_FILE=<path>] -P cmake/run_check.cmake

cmake_minimum_required(VERSION 4.0)

if(NOT DEFINED TAW_EXE OR TAW_EXE STREQUAL "")
    message(FATAL_ERROR "run_check: TAW_EXE is required")
endif()
if(NOT DEFINED TAW_ARGS)
    set(TAW_ARGS "--self-test")
endif()

if(DEFINED REQUIRE_FILE AND NOT REQUIRE_FILE STREQUAL "")
    file(REMOVE "${REQUIRE_FILE}")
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
