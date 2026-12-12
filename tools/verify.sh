#!/usr/bin/env bash
# Builds Debug and Release and runs the automated checks every change must pass before a PR (see AGENTS.md):
#   - zero warnings in our code (warnings are errors, so a warning fails the build)
#   - no clang-tidy findings (tools/tidy.sh, .clang-tidy)
#   - self tests pass on the GPU (Debug and Release)
#   - Debug runs exit cleanly: no AddressSanitizer/LeakSanitizer reports (host memory),
#     "GPU memory: no leaked allocations" (VMA), and zero Vulkan validation errors or warnings
#     (validation also reports Vulkan objects that were never destroyed)
#   - a Release game run makes zero heap allocations per steady-state frame (allocation tracker)
#
# Usage: tools/verify.sh [--debug-only] [--no-tidy] [seconds to run the game, default 5]
#   --debug-only  skip the Release build and Release self test (CI runs Release elsewhere)
#   --no-tidy     skip clang-tidy (CI runs it in its own job)
# Needs a display, or SDL_VIDEO_DRIVER=offscreen (used in CI with Mesa's lavapipe software Vulkan driver).

set -uo pipefail
cd "$(dirname "$0")/.."

run_seconds=5
presets=(debug release)
run_tidy=1
for arg in "$@"; do
    case "$arg" in
        --debug-only) presets=(debug) ;;
        --no-tidy) run_tidy=0 ;;
        [0-9]*) run_seconds="$arg" ;;
        *) echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done
logs="$(mktemp -d)"
failures=0
# Keep the logs when something failed, so the full diagnostics (sanitizer stack traces, validation messages)
# are available; remove them only after a clean run.
trap '[[ $failures -eq 0 ]] && rm -rf "$logs"' EXIT

pass() { printf '  \033[32mpass\033[0m %s\n' "$1"; }
fail() { printf '  \033[31mFAIL\033[0m %s\n' "$1"; failures=$((failures + 1)); }

# Runs the game with the given arguments and checks exit code, sanitizer output and GPU leak/validation lines.
check_run() {
    local name="$1" binary="$2" log="$logs/$1.log"
    shift 2
    "$binary" "$@" >"$log" 2>&1
    local status=$?
    # Which device the run used (the real GPU locally, lavapipe in CI).
    grep -m1 -oE "GPU: [^(]+\([^)]*\)" "$log" | sed "s/^/  info $name: /" || true
    [[ $status -eq 0 ]] && pass "$name: exit code 0" || fail "$name: exit code $status (see output below)"
    if grep -qE "ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:" "$log"; then
        fail "$name: sanitizer report"
    else
        pass "$name: no sanitizer reports"
    fi
    grep -q "GPU memory: no leaked allocations" "$log" && pass "$name: no leaked GPU allocations" \
        || fail "$name: GPU allocations leaked or leak check missing"
    # Release game runs (the configure step forces heap tracking on) must not allocate in steady-state frames,
    # and must have run past the warm-up. Debug runs use sanitizers, which replace operator new, so they aren't tracked.
    if [[ "$binary" == *release* && "$name" == *game* ]]; then
        local summary steady frames
        summary=$(grep -oE "Heap allocations in the frame loop: [0-9]+ in steady state over [0-9]+ frames" "$log")
        steady=$(sed -E 's/.*loop: ([0-9]+) in.*/\1/' <<<"$summary")
        frames=$(sed -E 's/.*over ([0-9]+) frames/\1/' <<<"$summary")
        if [[ -z "$summary" ]]; then
            fail "$name: heap allocation summary missing (tracking off?)"
        elif [[ "$frames" -eq 0 ]]; then
            fail "$name: no steady-state frames (run longer than the 1 s warm-up)"
        elif [[ "$steady" -eq 0 ]]; then
            pass "$name: zero heap allocations over $frames steady-state frames"
        else
            fail "$name: $steady heap allocation(s) in steady-state frames"
        fi
    fi
    if [[ "$binary" == *debug* ]]; then
        grep -q "Vulkan validation: no errors or warnings" "$log" && pass "$name: Vulkan validation clean" \
            || fail "$name: Vulkan validation messages"
    fi
    if [[ $status -ne 0 ]] || grep -qE "error |FAIL|ERROR:|runtime error:" "$log"; then
        echo "---- $name: last 80 lines (full log: $log) ----"
        tail -n 80 "$log"
        echo "----"
    fi
}

# Force the checks on: a build directory configured earlier with them disabled would otherwise keep the cached
# values, and a build without sanitizers would "pass" the sanitizer check.
for preset in "${presets[@]}"; do
    echo "== Build $preset"
    if cmake --preset "$preset" -DKILN_SANITIZE=ON -DKILN_WARNINGS_AS_ERRORS=ON -DKILN_TRACK_ALLOCATIONS=ON \
            >"$logs/configure-$preset.log" 2>&1 \
        && cmake --build --preset "$preset" >"$logs/build-$preset.log" 2>&1; then
        pass "$preset builds without warnings"
    else
        fail "$preset build (full log: $logs/build-$preset.log)"
        grep -E "error|warning:" "$logs/build-$preset.log" "$logs/configure-$preset.log" | grep -v "_deps/" | head -40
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

echo "== Run"
check_run "debug self-test" ./build/debug/taw --self-test
check_run "debug game (${run_seconds}s)" ./build/debug/taw --run-for "$run_seconds"
# The playground has every piece, movers included (kinematic bodies moved every tick).
check_run "debug playground game (${run_seconds}s)" ./build/debug/taw --playground --run-for "$run_seconds"
if [[ " ${presets[*]} " == *" release "* ]]; then
    check_run "release self-test" ./build/release/taw --self-test
    check_run "release game (${run_seconds}s)" ./build/release/taw --run-for "$run_seconds"
    check_run "release playground game (${run_seconds}s)" ./build/release/taw --playground --run-for "$run_seconds"
fi

echo
if [[ $failures -eq 0 ]]; then
    echo "verify: all checks passed"
else
    echo "verify: $failures check(s) failed (logs kept in $logs)"
    exit 1
fi
