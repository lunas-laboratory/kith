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

Once the core feels easy, Kith has more for bigger programs:

```kith
enum Kind { Cat, Dog }

struct Pet {
    name
    kind = Kind.Cat
    tricks = []

    func learn(trick) {
        self.tricks.push(trick)
    }
}

func describe(pet, loud = false) {
    text = "{pet.name:<8}{Kind.name(pet.kind)}"
    if loud {
        return text.upper()
    }
    return text
}

rex = Pet("Rex", kind = Kind.Dog)
rex.learn("sit")
output.line(describe(rex, loud = true))
```

Structs have methods, fields and parameters can have default values, calls
can name their arguments, and text, lists and maps have methods too
(`name.upper()`, `nums.sort()`). `{value:.2}`, `{value:>8}`, `{value:,}` and
`{value:x}` format numbers and text inside strings.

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
struct methods, enums, functions with up to 32 parameters, default values and
named arguments, automatic memory freeing without a garbage collector,
program-wide constants, bitwise operators and compound assignment, `match`,
parallel `together` loops, file and console I/O (buffered like C stdio),
string helpers and formatting, sorting and searching lists, math, memory
access, `#use` for splitting a program across files, an optional `process`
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

## Status

Alpha. Things change, and diagnostics are still better than the optimizer.
`docs/LANGUAGE.md` is the reference; `docs/ARCHITECTURE.md` explains the
compiler phases.
