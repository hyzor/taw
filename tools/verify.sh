#!/usr/bin/env bash
# Builds Debug and Release and runs the automated checks every change must pass before a PR (see AGENTS.md):
#   - zero warnings in our code (warnings are errors, so a warning fails the build)
#   - no clang-tidy findings (tools/tidy.sh, .clang-tidy)
#   - DevNotes shared fragments in sync (skipped when no DevNotes checkout is found)
#   - the CTest verification tests (self tests, short game and playground runs; exit codes, no
#     AddressSanitizer/LeakSanitizer reports, "GPU memory: no leaked allocations", zero Vulkan validation
#     errors or warnings in Debug, zero steady-state heap allocations in Release game runs) - the checks
#     live in kiln/cmake/run_check.cmake, so they are the same on every OS (docs/plan-history.md Track X.1)
#
# Usage: tools/verify.sh [--debug-only] [--no-tidy] [--windowed] [seconds to run the game, default 5]
#   --debug-only  skip the Release build and Release tests (CI runs Release elsewhere)
#   --no-tidy     skip clang-tidy (CI runs it in its own job)
#   --windowed    show the game windows, even with SDL_VIDEO_DRIVER=offscreen set (default: SDL's offscreen
#                 video driver, so test runs open no window and don't take focus; the GPU still renders through
#                 VK_EXT_headless_surface, as in CI)
# Otherwise an SDL_VIDEO_DRIVER already set in the environment (even empty) is kept.
# The Windows counterpart is tools/verify.ps1, with the same behaviour except the offscreen default: Windows Vulkan
# drivers advertise no VK_EXT_headless_surface (HANDBOOK F-041), so verify.ps1 runs windowed.

set -uo pipefail
cd "$(dirname "$0")/.."

run_seconds=5
presets=(debug release)
run_tidy=1
windowed=0
for arg in "$@"; do
    case "$arg" in
        --debug-only) presets=(debug) ;;
        --no-tidy) run_tidy=0 ;;
        --windowed) windowed=1 ;;
        [0-9]*) run_seconds="$arg" ;;
        *) echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done
if [[ $windowed -eq 0 && -z "${SDL_VIDEO_DRIVER+x}" ]]; then
    export SDL_VIDEO_DRIVER=offscreen
elif [[ $windowed -eq 1 && "${SDL_VIDEO_DRIVER:-}" == offscreen ]]; then
    echo "note: --windowed overrides SDL_VIDEO_DRIVER=offscreen from the environment"
    unset SDL_VIDEO_DRIVER
fi
logs="$(mktemp -d)"
failures=0
# Keep the logs when something failed, so the full diagnostics (sanitizer stack traces, validation messages)
# are available; remove them only after a clean run.
trap '[[ $failures -eq 0 ]] && rm -rf "$logs"' EXIT

pass() { printf '  \033[32mpass\033[0m %s\n' "$1"; }
fail() { printf '  \033[31mFAIL\033[0m %s\n' "$1"; failures=$((failures + 1)); }

# Copies stdin to the log $1 and shows only the progress in it: every 100th build step, and each test's result and time.
# Without it a slow step looks stuck: the output is otherwise shown only when something fails.
progress() { tee "$1" | awk '/^\[[0-9]*00\/[0-9]+\]/ { print "  " $1; fflush() } /[0-9]+\/[0-9]+ Test +#/ { print "  " $0; fflush() }'; }

# Force the checks on: a build directory configured earlier with them disabled would otherwise keep the cached
# values, and a build without sanitizers would "pass" the sanitizer check.
for preset in "${presets[@]}"; do
    echo "== Build $preset"
    if cmake --preset "$preset" -DKILN_SANITIZE=ON -DKILN_WARNINGS_AS_ERRORS=ON -DKILN_TRACK_ALLOCATIONS=ON \
            -DKILN_VERIFY_RUN_SECONDS="$run_seconds" \
            >"$logs/configure-$preset.log" 2>&1 \
        && cmake --build --preset "$preset" 2>&1 | progress "$logs/build-$preset.log"; then
        pass "$preset builds without warnings"
    else
        fail "$preset build (full logs: $logs/configure-$preset.log and, if it got that far, $logs/build-$preset.log)"
        grep -isE "error|warning:" "$logs/build-$preset.log" "$logs/configure-$preset.log" | grep -v "_deps/" | head -40
    fi
done

if [[ $run_tidy -eq 1 ]]; then
    echo "== Static analysis"
    if tools/tidy.sh >"$logs/tidy.log" 2>&1; then
        pass "clang-tidy: no findings"
    else
        fail "clang-tidy findings (full log: $logs/tidy.log)"
        grep -E "(error|warning): " "$logs/tidy.log" | head -40
    fi
fi

echo "== Shared fragments (DevNotes)"
devnotes="${DEVNOTES_HOME:-$PWD/../DevNotes}"
if [[ -f "$devnotes/_shared/sync.py" ]]; then
    if ! command -v python3 >/dev/null 2>&1; then
        fail "python3 not found on PATH (needed for the DevNotes check)"
    elif python3 "$devnotes/_shared/sync.py" --check "$PWD" >"$logs/devnotes.log" 2>&1; then
        pass "DevNotes shared fragments in sync"
    else
        fail "DevNotes shared fragments drifted (full log: $logs/devnotes.log); re-render with $devnotes/_shared/sync.py"
        cat "$logs/devnotes.log"
    fi
else
    echo "  skip: no DevNotes checkout at $devnotes (set DEVNOTES_HOME)"
fi

echo "== Run"
for preset in "${presets[@]}"; do
    if ctest --preset "$preset" --no-tests=error --output-on-failure 2>&1 | progress "$logs/ctest-$preset.log"; then
        pass "$preset ctest: self tests, game, playground and screenshot runs clean"
    else
        fail "$preset ctest (full log: $logs/ctest-$preset.log)"
        grep -E "FAIL|tests passed|tests failed|Failed" "$logs/ctest-$preset.log" | head -40
        echo "---- $preset ctest: last 80 lines ----"
        tail -n 80 "$logs/ctest-$preset.log"
        echo "----"
    fi
done

echo
if [[ $failures -eq 0 ]]; then
    echo "verify: all checks passed"
else
    echo "verify: $failures check(s) failed (logs kept in $logs)"
    exit 1
fi
