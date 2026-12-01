# Kith

A small compiled language with a hand-written compiler. No interpreter, no
runtime VM — programs become native x64 executables.

Windows and Linux are both supported. The front end, semantic analysis and
optimizer are identical everywhere; only the code generator differs.

## Build

Windows needs the Visual Studio C++ build tools:

```powershell
.\scripts\build.ps1
```

Linux needs clang or g++:

```bash
./scripts/build.sh
```

## Use

```
kith --check hello.kth
kith --build hello.kth -out hello
./hello
```

`--backend masm` assembles hand-written x64 for Windows. `--backend llvm`
emits LLVM IR and lets clang do the codegen; that is the default on Linux.

## A taste

```kith
func add(a, b) {
    return a + b
}

nums = [10, 20, 30]
total = 0
for n in nums {
    total = total + n
}
output.line("sum: {add(total, 5)}")
```

Loops are `while`, `repeat n`, `for i = 0 to n`, and `for x in array`;
`match` picks between values and ranges. `&&` and `||` both short-circuit.

## Use every core with one word

```kith
total = 0
for n in numbers together {
    total += n * n
}
```

`together` runs the rounds of a loop at the same time. There are no threads
or locks to manage: totals, best values and lists are combined correctly,
and lists and output keep their order. Delete the word and you get the same
answer; a loop where the compiler cannot prove that is rejected with an
explanation. `docs/LANGUAGE.md` lists the few exceptions, such as the last
digits of decimal sums. Loops that wait for the network get many more
workers than CPU cores automatically.

## What exists

Integers, floats, strings, arrays, maps and structs that can hold each other,
functions with up to 32 parameters, automatic memory freeing without a
garbage collector, program-wide constants, bitwise operators and compound
assignment, `match`, parallel `together` loops, file and console I/O
(buffered like C stdio), string helpers, math, memory access, `#use` for splitting a program across files,
an optional `process` module for Windows and Linux, and a `draw` module for
Windows.

## Performance

Kith code goes through LLVM at `-O2`, so compute-bound code lands where
equivalent C compiled by clang does. `bench/run.sh` builds each benchmark
as Kith and as C (clang and gcc) and prints best-of-three times; measure on
your own machine rather than trusting a number in a README.

## Tests

```powershell
.\tests\smoke.ps1
```

```bash
./tests/run.sh
```

Both compile and run `tests/cases/*.kth` and check their output.

## Status

Alpha. Things change, and diagnostics are still better than the optimizer.
`docs/LANGUAGE.md` is the reference; `docs/ARCHITECTURE.md` explains the
compiler phases.
