#!/usr/bin/env bash
# Build the Kith compiler on Linux / macOS.
# Requires a C++20 compiler (clang++ or g++).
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
    src/optimizer/optimizer.cpp
    src/backend/masm_emitter.cpp
    src/backend/llvm_emitter.cpp
)

"$cxx" -std=c++20 -O2 -w "${sources[@]}" -o kith
echo "built $root/kith"
