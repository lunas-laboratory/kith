# Kith

A small compiled language with a hand-written compiler. No interpreter, no
runtime VM — programs become native x64 executables.

Windows and Linux are both supported. Kith has its own code generator and
linker: building a program needs no assembler, C compiler or linker, and takes
milliseconds.

## Build

Windows needs the Visual Studio C++ build tools:

```powershell
.\scripts\build.ps1
```

Linux needs clang or g++:

```bash
./scripts/build.sh
```

When clang is installed, the build also compiles the Kith runtime once. After
that, Kith builds every program by itself.

## Use

```
kith --check hello.kth
kith --build hello.kth -out hello
./hello
```

`--backend native`, the default, is Kith's own optimizing code generator and
linker. `--backend llvm` hands the program to clang instead, and
`--backend masm` uses Microsoft's assembler on Windows.

New to programming? Read [docs/START.md](docs/START.md) first; it teaches the
small core of Kith in a few minutes.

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

Loops are `while`, `repeat n`, `for i = 0 to n`, `for x in array` and
`for i, x in array`; `match` picks between values and ranges. `&&` and `||`
both short-circuit.

## Going further

A struct groups values that belong together, and lists can hold structs:

```kith
struct Pet {
    name
    age
}

pets = [Pet("Rex", 3), Pet("Tom", 5)]
for pet in pets {
    output.line("{pet.name} is {pet.age}")
}
```

When you need more, Kith has it, and each topic is explained on its own in
`docs/LANGUAGE.md`: struct methods, enums, default values and named
arguments, methods on text and lists (`name.upper()`, `nums.sort()`),
formatting like `{value:.2}`, maps, files and the network.

## Use every core with one word

```kith
numbers = [1, 2, 3, 4]
total = 0
for n in numbers together {
    total += n * n
}
output.line("total: {total}")
```

`together` runs the rounds of a loop at the same time. There are no threads
or locks to manage: totals, best values and lists are combined correctly,
and lists and output keep their order. Delete the word and you get the same
answer; a loop where the compiler cannot prove that is rejected with an
explanation. `docs/LANGUAGE.md` lists the few exceptions, such as the last
digits of decimal sums. Loops that wait for the network get many more
workers than CPU cores automatically.

## Undo a whole block when something fails

```kith
attempt {
    stock[item] -= count
    total += price * count
} fail {
    output.line("skipped: {why}")
}
```

If anything inside the block fails, from a wrong list position to a
`fail("...")` deep in a called function, Kith puts back every change the
block made: variables, lists, maps, struct fields and printed output. Then
the `fail` block runs, with the reason in `why`. Code outside `attempt`
blocks runs at full speed, and an `attempt` that succeeds costs about 10 ns.

## What exists

Integers, floats, strings, arrays, maps and structs that can hold each other,
struct methods, enums, functions with up to 32 parameters, default values and
named arguments, automatic memory freeing without a garbage collector,
program-wide constants, bitwise operators and compound assignment, `match`,
parallel `together` loops, `attempt` blocks that undo themselves on failure,
file and console I/O (buffered like C stdio),
string helpers and formatting, sorting and searching lists, math, memory
access, `#` imports for splitting a program across files, an optional `process`
module and a `draw` module, both for Windows and Linux.

List positions and integer division are checked: a wrong position or a
division by zero stops the program with the file and line, instead of
crashing or reading the wrong memory.

## Performance

Kith's own backend keeps values in registers, moves work out of loops, keeps
struct fields in registers inside loops, replaces small branches with
conditional moves and turns `return f(a) + f(b)` recursion into a loop. On a
12-core Linux machine, every benchmark ran within a few percent of the same
program in C compiled by `clang -O2`, and `collatz` and `print` ran faster.
Building took 7 to 74 ms instead of 0.2 to 1.2 seconds through clang.

`bench/run.sh` builds each benchmark as Kith and as C (clang and gcc) and
prints best-of-three times; measure on your own machine rather than trusting
a number in a README.

## Tests

```powershell
.\tests\smoke.ps1
```

```bash
./tests/run.sh
```

Both compile and run `tests/cases/*.kth` and check their output.

## Editor support

`editors/vscode` has a VS Code extension with syntax highlighting for `.kth`
files. See `editors/vscode/README.md` to try it.

## Status

Alpha. Things change, and diagnostics are still better than the optimizer.
`docs/LANGUAGE.md` is the reference; `docs/ARCHITECTURE.md` explains the
compiler phases.
