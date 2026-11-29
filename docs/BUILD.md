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
