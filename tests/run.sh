#!/usr/bin/env bash
# Compile and run the Kith test programs on Linux / macOS.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

if [ ! -x ./kith ]; then
    ./scripts/build.sh
fi

out="$root/build"
mkdir -p "$out"
failures=0

run_case() {
    local name="$1"
    shift
    local source="$root/tests/cases/$name.kth"
    local exe="$out/${name//\//-}"
    if ! ./kith --build "$source" -out "$exe" --force >"$out/$name.log" 2>&1; then
        echo "[FAIL] $name (compile)"
        cat "$out/$name.log"
        failures=$((failures + 1))
        return
    fi
    local output
    if ! output="$("$exe" 2>&1)"; then
        echo "[FAIL] $name (run)"
        echo "$output"
        failures=$((failures + 1))
        return
    fi
    for needle in "$@"; do
        if ! grep -qF -- "$needle" <<<"$output"; then
            echo "[FAIL] $name (missing '$needle')"
            echo "$output"
            failures=$((failures + 1))
            return
        fi
    done
    echo "[PASS] $name"
}

run_case basics "sum: 15" "double: 30" "tail: 42"
run_case control "n: 8" "total: 207" "either: 1"
run_case loops "sum: 10" "odds: 5" "walk: 6"
run_case arrays "first: 10" "second: 99" "filled0: 7" "walk: 139"
run_case strings "joined: hello!" "head: hello" "ordered: -1"
run_case math "sqrt: 3.000000000" "sin90: 1.000000000" "pi_value: 3.14"
run_case structs "x: 10" "y2: 99" "speed: 1.500000000"
run_case files "write: 1" "text: hello" "missing: 0"
run_case modules "sum: 30" "double: 60"
run_case params "sum: 15" "mix: 16.000000000"

if [ "$failures" -ne 0 ]; then
    echo "$failures case(s) failed" >&2
    exit 1
fi
echo "all Kith tests passed"
