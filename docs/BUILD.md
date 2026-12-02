# Build, test, debug

## Compiler

Windows:

```powershell
.\scripts\build.ps1
```

Uses vswhere to find Visual Studio; set `KITH_VCVARS64` to point at a
specific `vcvars64.bat` if you have several installs.

Linux:

```bash
./scripts/build.sh
```

Uses `clang++` if present, else `g++`. Override with `CXX=...`. When clang is
installed, the script also compiles the Kith runtime once into
`kith-runtime-linux.o` next to `kith`. Programs are then built by Kith's own
code generator and linker (`--backend native`, the Linux default) in a few
milliseconds. Without that file, or with `--backend llvm`, clang builds each
program instead.

On Windows, `scripts\build.ps1` does the same with the clang from Visual
Studio's LLVM tools (or `C:\Program Files\LLVM`) and writes
`kith-runtime-windows.obj`. Without clang, Windows programs are built with the
MASM backend.

## Tests

```powershell
.\tests\smoke.ps1 -Backend native      # Windows, Kith's own backend
.\tests\smoke.ps1                      # Windows, MASM backend
.\tests\smoke.ps1 -Backend llvm        # Windows, LLVM backend
```

```bash
./tests/run.sh                         # Linux
```

## Automatic tests

GitHub Actions runs these tests on every push and pull request, and every
night with more random programs. They need Python 3 and run locally too:

| Command | What it checks |
|---------|----------------|
| `python3 tests/ci/coverage.py` | every built-in function is called by a test program and every error code has a broken program |
| `python3 tests/ci/diagnostics.py` | every program in `tests/diagnostics.txt` fails with its error code, a position and a hint |
| `python3 tests/ci/builtins.py` | `tests/builtins/*.kth` print exactly what their `.out` files say (Windows-only modules must be rejected elsewhere) |
| `python3 tests/ci/process.py` | reading, changing and stopping another running program |
| `python3 tests/ci/fuzz_maps.py 1 50` | random map programs against Python (first seed, count) |
| `python3 tests/ci/fuzz_nested.py 1 50` | random lists, maps and structs inside each other against Python |
| `python3 tests/ci/fuzz_together.py 1 50` | random `together` loops against the same loops without it |
| `python3 tests/ci/fuzz_memory.py 1 50 --sanitize` | automatic freeing in random programs against Python; `--sanitize` adds AddressSanitizer (Linux, clang) |
| `python3 tests/ci/fuzz_broken.py 1 500` | damaged programs never freeze or crash the compiler (10 seconds each; 1 GB on Linux) |
| `python3 tests/ci/memory_use.py` | programs that make millions of values stay below 24 MB |
| `python3 tests/ci/races.py 10` | races between workers, with ThreadSanitizer (Linux, clang) |
| `python3 tests/ci/assembly.py file.asm` | saved registers and stack alignment in every routine (`--emit-asm`) |
| `python3 tests/ci/source.py` | no comments, matching source lists, text block sizes, no private files |

`KITH_BACKEND` and `KITH_OPT` select the backend and optimization level.
GitHub tests clang and gcc on Linux and MASM and LLVM on Windows. It also
tests a compiler built with AddressSanitizer and UBSan (`KITH_CXXFLAGS`),
and checks that every benchmark gives the same result as its C version.

The coverage check shows that a test exists, not that it covers every case.
Drawing on screen and `sys.open` are compiled but never run, because they
need a desktop. A new built-in or error code without a test makes the run
fail.

## Benchmarks

```bash
./bench/run.sh            # every benchmark
./bench/run.sh fib print  # a selection
```

Each `bench/<name>.kth` has a `bench/<name>.c` twin. The script builds both
(clang and gcc at `-O2`, when installed), refuses to time a pair whose
output differs, and prints the best of three wall-clock runs. Kith builds
use the default `-O2`; compare like with like.

## Checking the portable runtime from Windows

`KITH_TARGET=posix` makes the compiler emit the Linux runtime and triple
even on Windows, which is useful for inspecting or compiling the portable
code path without a Linux box:

```powershell
$env:KITH_TARGET = "posix"
.\kith.exe --build tests\cases\basics.kth -out build\basics.ll --backend llvm --emit-ir
```

## Generated code

`--emit-asm` keeps the MASM file next to the executable (`--backend masm`).
`--emit-ir` keeps the LLVM IR (`--backend llvm`).

## Incremental builds

A `.kithmeta` file next to the output records the compiler mtime, backend,
optimization level and every loaded source file. A build is skipped when
all of those are unchanged. `--force` always rebuilds.
