# Run tests: CTest tests that run a program built on Kiln and check that the run was clean.
#
#   kiln_add_run_test(<name> <target> [ZERO_HEAP] [REQUIRE_FILE <path> FRESH_DIR <dir>] [ARGS <argument>...])
#
# cmake/run_check.cmake does the checks, so they are the same on every OS: exit code 0, no sanitizer report and no
# leaked GPU memory in any build; no validation message in Debug; and with ZERO_HEAP, for runs of the game loop, no
# heap allocation in steady-state frames in Release. REQUIRE_FILE is a file the run must write, inside FRESH_DIR, a
# test-owned directory wiped before the run. All need a GPU and a display (or lavapipe and SDL's offscreen driver),
# hence the `gpu` label.

# For tests that run a game loop; tools/verify.sh and tools/verify.ps1 pass their seconds argument here.
set(KILN_VERIFY_RUN_SECONDS "5" CACHE STRING "Seconds the ctest game runs last")
if(NOT KILN_VERIFY_RUN_SECONDS MATCHES "^[0-9]+$")
    message(FATAL_ERROR "KILN_VERIFY_RUN_SECONDS must be a whole number of seconds, got '${KILN_VERIFY_RUN_SECONDS}'")
endif()

function(kiln_add_run_test test_name target)
    cmake_parse_arguments(PARSE_ARGV 2 arg "ZERO_HEAP" "REQUIRE_FILE;FRESH_DIR" "ARGS")
    if(arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "kiln_add_run_test(${test_name}): unexpected arguments '${arg_UNPARSED_ARGUMENTS}'")
    endif()
    set(validation_clean OFF)
    set(zero_heap OFF)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(validation_clean ON)
    elseif(CMAKE_BUILD_TYPE STREQUAL "Release" AND arg_ZERO_HEAP)
        set(zero_heap ON)
    endif()
    cmake_path(APPEND CMAKE_CURRENT_FUNCTION_LIST_DIR run_check.cmake OUTPUT_VARIABLE run_check)
    add_test(NAME ${test_name}
        COMMAND ${CMAKE_COMMAND}
            -DRUN_EXE=$<TARGET_FILE:${target}>
            "-DRUN_ARGS=${arg_ARGS}"
            -DREQUIRE_VALIDATION_CLEAN=${validation_clean}
            -DREQUIRE_ZERO_HEAP=${zero_heap}
            "-DREQUIRE_FILE=${arg_REQUIRE_FILE}"
            "-DREQUIRE_FRESH_DIR=${arg_FRESH_DIR}"
            -P ${run_check})
    # Startup (IBL generation, shader compile on a cold pipeline cache) plus the run itself.
    math(EXPR timeout "${KILN_VERIFY_RUN_SECONDS} + 600")
    set_tests_properties(${test_name} PROPERTIES LABELS gpu TIMEOUT ${timeout})
endfunction()
