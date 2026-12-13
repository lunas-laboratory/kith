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
backend=()
if [ -n "${KITH_BACKEND:-}" ]; then
    backend=(--backend "$KITH_BACKEND")
fi

run_case() {
    local name="$1"
    shift
    local source="$root/tests/cases/$name.kth"
    local exe="$out/${name//\//-}"
    if ! ./kith --build "$source" -out "$exe" --force "${backend[@]}" --opt-level "${KITH_OPT:-O2}" >"$out/$name.log" 2>&1; then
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
run_case control "n: 8" "total: 207" "either: 1" "words: 4"
run_case args "host: localhost" "range: 10..20" "missing: [none]" "ok: 1 1 1" "through: 10"
run_case loops "sum: 10" "odds: 5" "walk: 6"
run_case arrays "first: 10" "second: 99" "filled0: 7" "walk: 139"
run_case strings "joined: hello!" "head: hello" "ordered: -1" "chars: h d" "built: a-b-c-" \
    "label: items: 3, ratio: 1.5, tag: hello (32)" "rows: 4 one|two||four" "file rows: 3 a|b|c"
run_case math "sqrt: 3.0" "sin90: 1.0" "pi_value: 3.14"
run_case structs "x: 10" "y2: 99" "speed: 1.5"
run_case files "write: 1" "text: hello" "missing: 0" "listed: 1" "cpu known: 1"
run_case modules "sum: 30" "double: 60"
run_case params "sum: 15" "mix: 16.0"
run_case bitwise "and: 10" "or: 171" "xor: 85" "not: -171" "shl: 2720" "sar: -11" \
    "shr: 15" "wrap: 1" "prec: 1" "mask: -4294967296" "fnv: 1748694682"
run_case compound "total: 5" "element: 43" "steps: 12" "int: 3 -3" "float: 3.5" \
    "saturate: 9223372036854775807"
run_case globals "visits: 2" "hello, ada and 2 more" "origin.x: 6 scale: 5.0" "calls: 5" \
    "shadow: 100 total: 7" "numbers: 2 4 6"
run_case maps "bob: 42 size: 3" "has: 1 0 get: -1" "ada=36 bob=42 cleo=29" "remove: 1 0" \
    "order: bob,cleo,ada" "words: 3 2 1" "prices: 2.25 3.5 1.0" \
    "notes: filled" "many: 4975 41610885000 0 0 90601" "built key: 1" "exit: 1" "run: 7" \
    "first" "second" "code: 0" "output: [captured] empty: []" \
    "updates: 6 1 33.0 103 100 93 8"
run_case nested "grid: 81 40 3" "words: bc" "matrix: 1.0 0.5" "ada: roll 2 7 0" \
    "a=apple+avocado b=bean+beet c=corn" "pear 6 0 1" "same list: 102 99 102 5" "slots: 5 0 77 new" \
    "tree: 10 1" "decimals: 1.0 3.0 1.0 2.5 0.0" \
    "values: 1.0 1.5 2.0" "deep: 84" "parts: 2 4 9 4 2" "step0 step1" "together: 3781 roll499 500 25747"
run_case memory "write: 1111" "read: 77 5 4464 44 77" "floats: 1 1.5 1 2.0" "find: 1 0" "module: 1 listed: 1" "invalid: 0 0 0" "close: 1 0" "protect: 4 2 4"
run_case passing "first: ada linus" "sum: 3.5" "point: 42 210" "labels: n0-n1-n2"
run_case together "primes: 17984" "best: 99 first: 35 last: 949" "shared list: 2 2 1" "i: 3" \
    "maps: 996 997 999001 1000002 668 <2581" "one list: 601 1 135450" "grid: 10206 65 5 40068 4" \
    "method push: 100 0 198" "nested: 1 431964"
run_case attempt "sold 3 of 0" "skipped: not enough of item 1" "sold 1 of 2" \
    "skipped: not enough of item 0" "stock: 2 2 6 total 60" \
    "caught: list position 10 is outside the list of length 5" "after error: 3 0 0" \
    "after visit: 4 1 visit 6" "pay: ben cannot pay 50" "money: 70 35" "pick: 2 -1" "loop: 16" \
    "nested: outer at 12 now 0" "map: 0 36 1" "text: start 1.5" "big rolled back: 0" \
    "big kept: 50000 49999" "together: 3434992" "grid: 0 0" "deep: 104 5" "memory: 11"
if [ -x "$out/attempt" ] && "$out/attempt" 2>&1 | grep -q hidden; then
    echo "[FAIL] attempt (a failed attempt printed its output)"
    failures=$((failures + 1))
fi

single="$out/together_single.kth"
sed 's/ together {/ {/' "$root/tests/cases/together.kth" >"$single"
if ./kith --build "$single" -out "$out/together_single" --force "${backend[@]}" >/dev/null 2>&1 &&
    expected="$("$out/together_single")" && [ -n "$expected" ]; then
    different=0
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        [ "$("$out/together")" = "$expected" ] || different=$((different + 1))
    done
    if [ "$different" -eq 0 ]; then
        echo "[PASS] together matches the same loops without together"
    else
        echo "[FAIL] together differs from the same loops without together ($different of 10 runs)"
        failures=$((failures + 1))
    fi
else
    echo "[FAIL] together without together (build or run)"
    failures=$((failures + 1))
fi

run_case free "grid: 6 r1c2" "names: a1 new c3" "ages: 9 4" "pet: rex2 c" "text freed twice" \
    "together: 20000" "rounds: 14000"
run_case net "sent: 62" "status: 1" "length: 1" "body: 1"
run_case match "d0: zero" "d2: small" "d50: medium" "d100: large" "before stop: 2"
run_case methods "add: 1.0 3.0 3.162" "scaled: 2.0 4.0 4.472" "half: 0.5 1.0 1.118" \
    "static: 3.0 6.0 6.708" "unit: 0.6 0.8 1.000" "pet 0: Rex the Dog knows 2" \
    "pet 1: Tom the Cat knows 0" "pet 2: Tweety the Bird knows 1" "tricks: roll 1 0" \
    "kinds: 1 2 10 1 []" "level: high" "tree: 10" "greet: hello ada! hi bob!hi bob!" "score ada: 3" \
    "score bob: 7" "cells: 00=1 01=2 10=3 11=4" "text: a+b+c 2 kith 3" \
    "show: [1, 2] Vec(x=1.0, y=2.5)" 'Pet(name="Tom", kind=1, tricks=[])' \
    'Node(value=1, children=[Node(value=2, children=[]), Node(value=3, children=[Node(value=4' \
    "equal: 1 1 1 1 0" "named: Milou 10 Bird hello x!"
run_case formats "decimals: [3.14] [3] [3] [-0.00] [3.141590]" \
    "width: [   3.142] [3.1     ] [  3.14   ] [   -42] [-42   ]" \
    "groups: [1,234,567] [-1,234,567] [999] [1,234,567.89]" \
    "bases: [7ff6a000] [0X7FF6A000] [11111111] [10] [ffffffffffffffff] [0b0]" \
    "zeros: [0001234567] [-00042] [007] [0003.14]" "percent: [25.6%] [100.000000%] [50%]" \
    "text: [   hi] [  hi  ] [hel] [ab  |]" "large: [100000000000000000000.0] [123456789012345680]" \
    "row: tea       2.50" "row: cake     12.25" "loop: 16398" \
    "built: 2000 56789 [abc 80000 3000"
run_case literals "mb: 3145728" "name: kith" "neg: -2.5" "sep: 1000000" "bin: 15" \
    "exp: 1500.0" "braces: {x}" "hex: KI"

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
if ./kith --build "$busy_source" -out "$out/busy_port" --force "${backend[@]}" >/dev/null 2>&1; then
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

position_source="$out/position.kth"
printf '%s\n' 'items = [1, 2, 3]' 'at = 5' 'output.line(items[at])' 'output.line("still running")' >"$position_source"
if ./kith --build "$position_source" -out "$out/position" --force "${backend[@]}" >/dev/null 2>&1; then
    position_log="$("$out/position" 2>&1)" && position_exit=0 || position_exit=$?
    if [ "$position_exit" -eq 1 ] && grep -qF "position.kth:3:19: error: list position 5 is outside the list of length 3" <<<"$position_log" &&
        ! grep -qF "still running" <<<"$position_log"; then
        echo "[PASS] wrong list position stops"
    else
        echo "[FAIL] wrong list position stops (exit $position_exit)"
        echo "$position_log"
        failures=$((failures + 1))
    fi
else
    echo "[FAIL] wrong list position stops (compile)"
    failures=$((failures + 1))
fi

divide_source="$out/divide.kth"
printf '%s\n' 'count = 0' 'output.line(10 / count)' 'output.line("still running")' >"$divide_source"
if ./kith --build "$divide_source" -out "$out/divide" --force "${backend[@]}" >/dev/null 2>&1; then
    divide_log="$("$out/divide" 2>&1)" && divide_exit=0 || divide_exit=$?
    if [ "$divide_exit" -eq 1 ] && grep -qF "divide.kth:2:16: error: division by zero" <<<"$divide_log" &&
        ! grep -qF "still running" <<<"$divide_log"; then
        echo "[PASS] division by zero stops"
    else
        echo "[FAIL] division by zero stops (exit $divide_exit)"
        echo "$divide_log"
        failures=$((failures + 1))
    fi
else
    echo "[FAIL] division by zero stops (compile)"
    failures=$((failures + 1))
fi

insert_source="$out/insert.kth"
printf '%s\n' 'items = [1, 2]' 'items.insert(5, 3)' 'output.line("still running")' >"$insert_source"
if ./kith --build "$insert_source" -out "$out/insert" --force "${backend[@]}" >/dev/null 2>&1; then
    insert_log="$("$out/insert" 2>&1)" && insert_exit=0 || insert_exit=$?
    if [ "$insert_exit" -eq 1 ] &&
        grep -qF "insert.kth:2:1: error: cannot insert at list position 5 in a list of length 2" <<<"$insert_log" &&
        ! grep -qF "still running" <<<"$insert_log"; then
        echo "[PASS] wrong insert position stops"
    else
        echo "[FAIL] wrong insert position stops (exit $insert_exit)"
        echo "$insert_log"
        failures=$((failures + 1))
    fi
else
    echo "[FAIL] wrong insert position stops (compile)"
    failures=$((failures + 1))
fi

comment_source="$out/comments.kth"
printf '%s\n' 'x = 1 .// line' '/* block /* nested */ still a block */' 'output.line("comments: {x}")' >"$comment_source"
if ./kith --build "$comment_source" -out "$out/comments" --force "${backend[@]}" >/dev/null 2>&1 &&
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
check_diagnostic K125 'x = 0\nwhile x < 3 together {\n    x += 1\n}\n'
check_diagnostic K260 'a = 0\nfor i = 0 to 9 together {\n    a = a * 2 + i\n}\n'
check_diagnostic K261 'for i = 0 to 9 together {\n    break\n}\n'
check_diagnostic K262 'l = array(10)\nfor i = 0 to 9 together {\n    l[i + 1] = l[i]\n}\n'
check_diagnostic K263 'func add(n) {\n    global t\n    t += n\n}\nt = 0\nfor i = 0 to 9 together {\n    add(i)\n}\n'
check_diagnostic K264 'func ask() {\n    return input.line()\n}\nfor i = 0 to 9 together {\n    x = ask()\n}\n'
check_diagnostic K265 'for i = 0 to 2.5 together {\n    output.line(i)\n}\n'
check_diagnostic K266 'for i = 0 to 9 together {\n    i = 3\n}\n'
check_diagnostic K267 'func first(l) {\n    return l[0]\n}\noutput.line(first([1]))\noutput.line(first(["a"]))\n'
check_diagnostic K262 'm = {}\nfor i = 0 to 9 together {\n    m[0] = i\n    m[1] = m.get(1, 0) + 1\n}\n'
check_diagnostic K268 'm = {"a": 1}\nm[5] = 2\n'
check_diagnostic K269 'x = 5\ny = x.has(3)\n'
check_diagnostic K126 'x = [1]\nfree\n'
check_diagnostic K270 'x = 5\nfree x\n'
check_diagnostic K271 'x = [1]\nfree x\noutput.line(x.length)\n'
check_diagnostic K122 'x = 1\nmatch x {\n    else { }\n    1 { }\n}\n'
check_diagnostic K127 'enum Color { Red }\nx = Color.Blue\n'
check_diagnostic K128 'struct P {\n    x\n    func x() {\n        return 1\n    }\n}\np = P(1)\n'
check_diagnostic K129 'func f(a, b = 1) {\n    return a + b\n}\nx = f(1, c = 2)\n'
check_diagnostic K131 'func f(a = 1, b) {\n    return a + b\n}\nx = f(1, 2)\n'
check_diagnostic K272 'struct P {\n    x\n}\np = P(1)\nx = p.size()\n'
check_diagnostic K273 'x = 5.5\noutput.line("{x:x}")\n'

check_serial_note() {
    local source="$out/serial.kth"
    printf 'row = array(50)\ngrid = array(50, row)\nfor y = 0 to 50 together {\n    for x = 0 to 50 {\n        grid[y][x] = y + x\n    }\n}\noutput.line(grid[3][4])\n' >"$source"
    if ! ./kith --build "$source" -out "$out/serial" --force >"$out/serial.log" 2>&1 ||
        [ "$("$out/serial" 2>&1)" != "53" ]; then
        echo "[FAIL] serial loop result"
        failures=$((failures + 1))
        return
    fi
    ./kith --build "$source" -out "$out/serial" --force --warn-together >"$out/serial.log" 2>&1
    local noted
    noted="$("$out/serial" 2>&1)"
    if grep -qF "runs serially: a row of 'grid' appears more than once" <<<"$noted" &&
        grep -qxF "53" <<<"$noted"; then
        echo "[PASS] serial note"
    else
        echo "[FAIL] serial note"
        echo "$noted"
        failures=$((failures + 1))
    fi
}

check_missing_clang() {
    local source="$out/hello_clang.kth"
    printf 'output.line("hi")\n' >"$source"
    local message
    message="$(PATH=/nonexistent ./kith --build "$source" -out "$out/hello_clang" --force --backend llvm 2>&1 || true)"
    if grep -qF "clang is required for the LLVM backend" <<<"$message"; then
        echo "[PASS] missing clang"
    else
        echo "[FAIL] missing clang"
        echo "$message"
        failures=$((failures + 1))
    fi
}

check_flush_before_accept() {
    local source="$out/flush.kth"
    printf 'server = net.listen(38457)\noutput.line("listening")\nclient = net.accept(server)\noutput.line("accepted")\n' >"$source"
    if ! ./kith --build "$source" -out "$out/flush" --force >"$out/flush.log" 2>&1; then
        echo "[FAIL] flush before accept (compile)"
        cat "$out/flush.log"
        failures=$((failures + 1))
        return
    fi
    local seen
    seen="$(timeout 2 "$out/flush" 2>&1 || true)"
    if [ "$seen" = "listening" ]; then
        echo "[PASS] flush before accept"
    else
        echo "[FAIL] flush before accept: got '$seen'"
        failures=$((failures + 1))
    fi
}

check_worker_count() {
    local source="$out/workers.kth"
    cat >"$source" <<'KITH'
func work(n) {
    s = 0
    for k = 0 to 2000 {
        s += (n * k) % 7
    }
    return s
}
total = 0
sum = 0.0
for i = 0 to 600 together {
    total += work(i)
    sum += 1.0 / float(i + 1)
}
rolls = array(600)
for i = 0 to 600 together {
    rolls[i] = rand.int(0, 1000000)
}
mix = 0
for i = 0 to 600 {
    mix = (mix * 31 + rolls[i]) % 1000000007
}
output.line("total {total} sum {sum:.15} random {mix}")
KITH
    if ! ./kith --build "$source" -out "$out/workers" --force >"$out/workers.log" 2>&1; then
        echo "[FAIL] KITH_WORKERS (compile)"
        cat "$out/workers.log"
        failures=$((failures + 1))
        return
    fi
    local wanted
    wanted="$(KITH_WORKERS=1 "$out/workers" 2>&1)"
    local count
    for count in "" 2 3 64 100000 abc -5; do
        local got
        got="$(KITH_WORKERS=$count "$out/workers" 2>&1)"
        if [ "$got" != "$wanted" ] || [ -z "$got" ]; then
            echo "[FAIL] KITH_WORKERS=$count: got '$got', want '$wanted'"
            failures=$((failures + 1))
            return
        fi
    done
    ./kith --build "$source" -out "$out/workers" --force --warn-together >"$out/workers.log" 2>&1
    local noted
    noted="$(KITH_WORKERS=1 "$out/workers" 2>&1)"
    if ! grep -qF "runs serially: there is only one worker" <<<"$noted"; then
        echo "[FAIL] serial note for KITH_WORKERS=1: got '$noted'"
        failures=$((failures + 1))
        return
    fi
    echo "[PASS] KITH_WORKERS"
}

check_incremental_build() {
    local dir="$out/incremental"
    rm -rf "$dir"
    mkdir -p "$dir"
    printf 'func value() {\n    return 1\n}\n' >"$dir/part.kth"
    printf '#"./part.kth"\noutput.line(value())\n' >"$dir/main.kth"
    ./kith --build "$dir/main.kth" -out "$dir/main" >"$dir/log" 2>&1
    local again
    again="$(./kith --build "$dir/main.kth" -out "$dir/main" 2>&1)"
    if ! grep -q "up-to-date" <<<"$again"; then
        echo "[FAIL] incremental build (unchanged program was rebuilt)"
        failures=$((failures + 1))
        return
    fi
    sleep 0.01
    printf 'func value() {\n    return 2\n}\n' >"$dir/part.kth"
    ./kith --build "$dir/main.kth" -out "$dir/main" >"$dir/log" 2>&1
    if [ "$("$dir/main")" != "2" ]; then
        echo "[FAIL] incremental build (changed # import file was not rebuilt)"
        failures=$((failures + 1))
        return
    fi
    touch -d '2001-01-01' "$dir/part.kth"
    printf 'func value() {\n    return 3\n}\n' >"$dir/part.kth"
    touch -d '2001-01-01' "$dir/part.kth"
    ./kith --build "$dir/main.kth" -out "$dir/main" >"$dir/log" 2>&1
    if [ "$("$dir/main")" != "3" ]; then
        echo "[FAIL] incremental build (older timestamp hid a change)"
        failures=$((failures + 1))
        return
    fi
    echo "[PASS] incremental build"
}

check_crash_in_together() {
    local plain="$out/crash_plain.kth"
    local split="$out/crash_together.kth"
    cat >"$plain" <<'KITH'
values = [1, 2, 3, 0, 5, 6, 7, 0, 9, 10, 11, 12]
for i = 0 to 12 {
    output.line("round {i}")
    x = 100 / values[i]
}
KITH
    sed 's/to 12 {/to 12 together {/' "$plain" >"$split"
    if ! ./kith --build "$plain" -out "$out/crash_plain" --force >"$out/crash.log" 2>&1 ||
        ! ./kith --build "$split" -out "$out/crash_together" --force >"$out/crash.log" 2>&1; then
        echo "[FAIL] crash in together (compile)"
        cat "$out/crash.log"
        failures=$((failures + 1))
        return
    fi
    local wanted
    wanted="$("$out/crash_plain" 2>&1 | sed 's/crash_plain/X/' || true)"
    local run
    for run in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
        local got
        got="$("$out/crash_together" 2>&1 | sed 's/crash_together/X/' || true)"
        if [ "$got" != "$wanted" ]; then
            echo "[FAIL] crash in together: got '$got', want '$wanted'"
            failures=$((failures + 1))
            return
        fi
    done
    echo "[PASS] crash in together"
}

check_start_guide() {
    local dir="$out/start"
    rm -rf "$dir"
    mkdir -p "$dir"
    awk -v dir="$dir" '
        /^```kith$/ { count++; writing = 1; next }
        /^```$/ { writing = 0; next }
        writing { print > (dir "/block" count ".kth") }
    ' docs/START.md
    local file
    local checked=0
    for file in "$dir"/block*.kth; do
        if ! ./kith --check "$file" >"$dir/check.log" 2>&1; then
            echo "[FAIL] start guide: $(basename "$file")"
            cat "$dir/check.log"
            failures=$((failures + 1))
            return
        fi
        checked=$((checked + 1))
    done
    echo "[PASS] start guide ($checked programs)"
}

check_serial_note
check_missing_clang
check_start_guide
check_crash_in_together
check_worker_count
check_incremental_build
check_flush_before_accept

if [ "$failures" -ne 0 ]; then
    echo "$failures case(s) failed" >&2
    exit 1
fi
echo "all Kith tests passed"
