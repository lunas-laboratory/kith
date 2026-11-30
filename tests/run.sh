#!/usr/bin/env bash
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
run_case strings "joined: hello!" "head: hello" "ordered: -1" \
    "label: items: 3, ratio: 1.500000000, tag: hello (40)"
run_case math "sqrt: 3.000000000" "sin90: 1.000000000" "pi_value: 3.14"
run_case structs "x: 10" "y2: 99" "speed: 1.500000000"
run_case files "write: 1" "text: hello" "missing: 0"
run_case modules "sum: 30" "double: 60"
run_case params "sum: 15" "mix: 16.000000000"
run_case bitwise "and: 10" "or: 171" "xor: 85" "not: -171" "shl: 2720" "sar: -11" \
    "shr: 15" "wrap: 1" "prec: 1" "mask: -4294967296" "fnv: 1748694682"
run_case compound "total: 5" "element: 43" "steps: 12" "int: 3 -3" "float: 3.500000000" \
    "saturate: 9223372036854775807"
run_case globals "visits: 2" "hello, ada and 2 more" "origin.x: 6 scale: 5.000000000" "calls: 5" \
    "shadow: 100 total: 7" "numbers: 2 4 6"
run_case net "sent: 62" "status: 1" "length: 1" "body: 1"
run_case match "d0: zero" "d2: small" "d50: medium" "d100: large" "before stop: 2"
run_case literals "mb: 3145728" "name: kith" "neg: -2.500000000" "sep: 1000000" "bin: 15" \
    "exp: 1500.000000000" "braces: {x}" "hex: KI"

check_diagnostic() {
    local code="$1" source="$2"
    local file="$out/diagnostic-$code.kth"
    printf '%b' "$source" >"$file"
    local log
    if log="$(./kith --check "$file" 2>&1)"; then
        echo "[FAIL] $code (invalid input passed --check)"
        failures=$((failures + 1))
    elif ! grep -qF "$code" <<<"$log" || ! grep -qF "help:" <<<"$log"; then
        echo "[FAIL] $code (diagnostic missing code or hint)"
        echo "$log"
        failures=$((failures + 1))
    else
        echo "[PASS] diagnostic $code"
    fi
}

busy_source="$out/busy_port.kth"
printf '%s\n' 'first = net.listen(18433)' 'second = net.listen(18433)' 'output.line("still running")' >"$busy_source"
if ./kith --build "$busy_source" -out "$out/busy_port" --force >/dev/null 2>&1; then
    busy_log="$("$out/busy_port" 2>&1)" && busy_exit=0 || busy_exit=$?
    if [ "$busy_exit" -eq 1 ] && grep -qF "cannot listen on port 18433" <<<"$busy_log" &&
        ! grep -qF "still running" <<<"$busy_log"; then
        echo "[PASS] busy port stops"
    else
        echo "[FAIL] busy port stops (exit $busy_exit)"
        echo "$busy_log"
        failures=$((failures + 1))
    fi
else
    echo "[FAIL] busy port stops (compile)"
    failures=$((failures + 1))
fi

comment_source="$out/comments.kth"
printf '%s\n' 'x = 1 // line' '/* block /* nested */ still a block */' 'output.line("comments: {x}")' >"$comment_source"
if ./kith --build "$comment_source" -out "$out/comments" --force >/dev/null 2>&1 &&
    [ "$("$out/comments")" = "comments: 1" ]; then
    echo "[PASS] comments"
else
    echo "[FAIL] comments"
    failures=$((failures + 1))
fi

check_diagnostic K205 'func main() {\n    output.line(missing_value)\n}\n'
check_diagnostic K251 'x = 1.5 & 1\n'
check_diagnostic K119 'func f() {\n    return 0\n}\nn = [1]\nn[f()] += 1\n'
check_diagnostic K253 'fixed A = 1 / 0\nx = A\n'
check_diagnostic K258 'func add() {\n    count += 1\n}\ncount = 0\nadd()\n'
check_diagnostic K259 'func show() {\n    output.line(count)\n}\nshow()\ncount = 0\n'
check_diagnostic K257 'func f() {\n    global nope\n}\nx = 1\nf()\n'
check_diagnostic K124 'count = 1\nglobal count\n'
check_diagnostic K122 'x = 1\nmatch x {\n    else { }\n    1 { }\n}\n'

if [ "$failures" -ne 0 ]; then
    echo "$failures case(s) failed" >&2
    exit 1
fi
echo "all Kith tests passed"
