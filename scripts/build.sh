#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

cxx="${CXX:-}"
if [ -z "$cxx" ]; then
    if command -v clang++ >/dev/null 2>&1; then
        cxx=clang++
    elif command -v g++ >/dev/null 2>&1; then
        cxx=g++
    else
        echo "error: no C++ compiler found (install clang++ or g++)" >&2
        exit 1
    fi
fi

sources=(
    src/main.cpp
    src/frontend/lexer.cpp
    src/frontend/parser.cpp
    src/frontend/loader.cpp
    src/semantic/analyzer.cpp
    src/semantic/analyzer_calls.cpp
    src/semantic/library.cpp
    src/semantic/constants.cpp
    src/semantic/globals.cpp
    src/semantic/effects.cpp
    src/semantic/linux_memory.cpp
    src/semantic/type_rules.cpp
    src/semantic/maps.cpp
    src/semantic/free.cpp
    src/semantic/liveness.cpp
    src/semantic/release.cpp
    src/semantic/release_plan.cpp
    src/semantic/release_temporaries.cpp
    src/semantic/together_plan.cpp
    src/semantic/together_maps.cpp
    src/semantic/together_lower.cpp
    src/semantic/attempt.cpp
    src/optimizer/optimizer.cpp
    src/backend/masm_emitter.cpp
    src/backend/masm_workers.cpp
    src/backend/masm_commands.cpp
    src/backend/llvm_emitter.cpp
    src/backend/llvm_workers.cpp
    src/backend/llvm_attempt.cpp
    src/backend/llvm_commands.cpp
    src/backend/llvm_draw.cpp
    src/backend/native.cpp
    src/backend/native_parse.cpp
    src/backend/native_optimize.cpp
    src/backend/native_loops.cpp
    src/backend/native_inline.cpp
    src/backend/native_codegen.cpp
    src/backend/native_x64.cpp
    src/backend/native_elf.cpp
    src/backend/native_pe.cpp
)

read -r -a extra <<<"${KITH_CXXFLAGS:-}"
"$cxx" -std=c++20 -O2 -w "${extra[@]}" "${sources[@]}" -o kith
echo "built $root/kith"

runtime_ir="$(mktemp)"
if command -v clang >/dev/null 2>&1 && ./kith --emit-runtime "$runtime_ir" &&
    clang -Wno-override-module -x ir -O2 -fno-pic -fno-pie -fno-asynchronous-unwind-tables \
        -ffunction-sections -fdata-sections \
        -c "$runtime_ir" -o kith-runtime-linux.o; then
    echo "built $root/kith-runtime-linux.o"
else
    rm -f kith-runtime-linux.o
    echo "note: clang was not found, so programs are built with the LLVM backend" >&2
fi
rm -f "$runtime_ir"

if [ -n "${KITH_NO_PATH_INSTALL:-}" ]; then
    echo "KITH_NO_PATH_INSTALL is set: not linking kith into ~/.local/bin and not changing your shell setup"
    exit 0
fi

bin_dir="$HOME/.local/bin"
mkdir -p "$bin_dir"
if [ -e "$bin_dir/kith" ] && [ ! -L "$bin_dir/kith" ]; then
    echo "warning: $bin_dir/kith already exists and is not a link to Kith; leaving it alone" >&2
    exit 0
fi
ln -sf "$root/kith" "$bin_dir/kith"

case ":$PATH:" in
    *":$bin_dir:"*)
        echo "kith is on your PATH: type kith in any folder"
        ;;
    *)
        case "${SHELL:-}" in
            *zsh) rc="$HOME/.zshrc" ;;
            *) rc="$HOME/.bashrc" ;;
        esac
        line='export PATH="$HOME/.local/bin:$PATH"'
        if grep -qxF "$line" "$rc" 2>/dev/null; then
            echo "$bin_dir is already added to your PATH in $rc"
        else
            printf '\n%s\n' "$line" >>"$rc"
            echo "added $bin_dir to your PATH in $rc (set KITH_NO_PATH_INSTALL=1 to skip this)"
        fi
        echo "open a new terminal (or run: source $rc), then type kith in any folder"
        ;;
esac
