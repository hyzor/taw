#!/usr/bin/env bash
# Runs clang-tidy (configuration: .clang-tidy) on Kiln and Taw sources, using the Debug compile database.
# Exits non-zero on any finding. Third-party code is never analyzed.
#
# Usage: tools/tidy.sh [--changed] [--fix]   (KILN_TIDY_BUILD_DIR overrides the build directory)
#   --changed  only files changed against origin/main (faster while iterating)
#   --fix      apply clang-tidy's suggested fixes (review the diff afterwards)

set -euo pipefail
cd "$(dirname "$0")/.."

build_dir="${KILN_TIDY_BUILD_DIR:-build/debug}"
changed=0
fix_args=()
for arg in "$@"; do
    case "$arg" in
        --changed) changed=1 ;;
        --fix) fix_args=(-fix) ;;
        *) echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done

# Configuring is enough: the compile database and generated headers (kiln_config.hpp) come from configure.
if [[ ! -f "$build_dir/compile_commands.json" ]]; then
    cmake --preset debug -B "$build_dir" >/dev/null
fi

# Only our translation units (the compile database also contains every dependency's sources).
# sanitizer_support.cpp overrides libc symbols on purpose and is excluded.
filter='/(kiln|game)/src/.*\.cpp$'
if [[ $changed -eq 1 ]]; then
    mapfile -t files < <(git diff --name-only --diff-filter=d origin/main -- 'kiln/src/*.cpp' 'game/src/*.cpp' \
        | grep -v sanitizer_support.cpp || true)
    if [[ ${#files[@]} -eq 0 ]]; then
        echo "tidy: no changed sources"
        exit 0
    fi
    filter="/($(IFS='|'; echo "${files[*]}"))$"
fi

jobs="$(nproc 2>/dev/null || echo 4)"
log="$(mktemp)"
trap 'rm -f "$log"' EXIT
status=0
run-clang-tidy -p "$build_dir" -quiet -j "$jobs" "${fix_args[@]}" \
    -exclude-header-filter='.*/_deps/.*' -source-filter='^(?!.*sanitizer_support).*$' "$filter" \
    >"$log" 2>&1 || status=$?
grep -vE "^(\[ *[0-9]+/[0-9]+\]|Running clang-tidy|[0-9]+ warnings? (generated|treated as errors)|Suppressed [0-9]+ warnings|Use -header-filter)" \
    "$log" | grep -v "^$" || true
if [[ $status -eq 0 ]]; then
    echo "tidy: no findings"
else
    echo "tidy: findings above (exit $status)"
fi
exit "$status"
