#!/usr/bin/env bash
# Runs clang-tidy (configuration: .clang-tidy) on Taw's sources (Kiln's are checked in its own repository), using the Debug compile database.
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

# Configuring is enough: the compile database and generated headers (kiln_config.hpp) come from configure. Every time, as
# run-clang-tidy silently skips a new file that the database doesn't list yet.
cmake --preset debug -B "$build_dir" >/dev/null

# Escapes its arguments for a regular expression, joined with |.
escape() { python3 -c 'import re, sys; print("|".join(re.escape(a) for a in sys.argv[1:]))' "$@"; }
root="$(escape "$(pwd -P)")"

# Only our translation units (the compile database also contains every dependency's sources).
# sanitizer_support.cpp overrides libc symbols on purpose and is excluded.
filter="^$root/game/src/.*\.cpp$"
# Every source on disk: one that CMake doesn't know would otherwise go unchecked.
expected=$(find game/src -name '*.cpp' | wc -l)
if [[ $changed -eq 1 ]]; then
    # A failing git diff (e.g. no origin/main) must not look like "nothing changed".
    if ! changed_files="$(git diff --name-only --diff-filter=d origin/main -- game kiln)"; then
        echo "tidy: can't list changes against origin/main (run 'git fetch origin' or use full mode)" >&2
        exit 2
    fi
    if grep -qE '\.(hpp|h|inl)$|^kiln$' <<<"$changed_files"; then
        # A header can affect any translation unit; finding exactly which isn't worth it at ~8 s for a full run.
        echo "tidy: headers or Kiln changed, analyzing everything"
    else
        mapfile -t files < <(grep -E '^game/src/.*\.cpp$' <<<"$changed_files" \
            | grep -v sanitizer_support.cpp || true)
        if [[ ${#files[@]} -eq 0 ]]; then
            echo "tidy: no changed sources"
            exit 0
        fi
        filter="^$root/($(escape "${files[@]}"))$"
        expected=${#files[@]}
    fi
fi

# run-clang-tidy succeeds when its filter matches nothing, which would look like "no findings".
matched="$(python3 -c 'import json, re, sys
print(len({e["file"] for e in json.load(open(sys.argv[1])) if re.search(sys.argv[2], e["file"])}))' \
    "$build_dir/compile_commands.json" "$filter")"
if [[ $matched -lt $expected ]]; then
    echo "tidy: only $matched of our sources are in $build_dir/compile_commands.json, expected at least $expected (is a new file missing in CMake?)" >&2
    exit 2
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
