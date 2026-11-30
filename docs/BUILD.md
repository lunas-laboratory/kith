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

Uses `clang++` if present, else `g++`. Override with `CXX=...`.

## Tests

```powershell
.\tests\smoke.ps1                      # Windows, MASM backend
.\tests\smoke.ps1 -Backend llvm        # Windows, LLVM backend
```

```bash
./tests/run.sh                         # Linux
```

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
