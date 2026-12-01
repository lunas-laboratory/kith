#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
bench="$root/bench"
out="$root/build/bench"
mkdir -p "$out"
[ -x "$root/kith" ] || "$root/scripts/build.sh"

names=("$@")
if [ ${#names[@]} -eq 0 ]; then
    for source in "$bench"/*.kth; do names+=("$(basename "$source" .kth)"); done
fi

best_ms() {
    local best=""
    for _ in 1 2 3; do
        local start end
        start=$(date +%s%N)
        "$@" >/dev/null
        end=$(date +%s%N)
        local ms=$(( (end - start) / 1000000 ))
        if [ -z "$best" ] || [ "$ms" -lt "$best" ]; then best=$ms; fi
    done
    echo "$best"
}

compilers=()
for cc in clang gcc; do command -v "$cc" >/dev/null 2>&1 && compilers+=("$cc"); done

printf "%-10s %10s" benchmark kith
for cc in "${compilers[@]}"; do printf " %10s" "$cc -O2"; done
printf "\n"

for name in "${names[@]}"; do
    "$root/kith" --build "$bench/$name.kth" -out "$out/$name.kith" --force >/dev/null
    reference="$("$out/$name.kith" | md5sum)"
    printf "%-10s %8sms" "$name" "$(best_ms "$out/$name.kith")"
    for cc in "${compilers[@]}"; do
        "$cc" -O2 -pthread "$bench/$name.c" -o "$out/$name.$cc"
        if [ "$("$out/$name.$cc" | md5sum)" != "$reference" ]; then
            printf " %10s" "MISMATCH"
            continue
        fi
        printf " %8sms" "$(best_ms "$out/$name.$cc")"
    done
    printf "\n"
done
