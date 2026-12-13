# Kith language reference — alpha

## How to read this reference

New here? Start with [START.md](START.md). The core of the language is
[Functions](#functions), [Variables and constants](#variables-and-constants),
[Control flow](#control-flow), [Expressions](#expressions), [Arrays](#arrays),
[Maps](#maps), [Structs](#structs), [Strings](#strings) and
[File and console input](#file-and-console-input). The rest is for when you
need it: [default and named arguments](#default-values-and-named-arguments),
[methods](#methods), [enums](#enums), [formatting](#formatting-values),
[`together` loops](#together-loops), [`attempt` blocks](#attempt-blocks),
[multi-file programs](#multi-file-programs),
[`match`](#match), [raw memory](#memory), and the `process` and `draw` modules.

## Comments

~~~kith
.// to the end of the line
/* a block comment, which may span lines
   /* and nest */ like this */
~~~

## Functions

~~~kith
func add(a, b) {
    return a + b
};

func main() {
    output.line(add(10, 20))
};
~~~

A function starts with `func`, takes parameters (up to 32; the first four use
registers, the rest go on the stack) and uses braces for its body. Use
`return value` for an explicit return. For compatibility, a final expression in
a non-main function is still returned implicitly. A semicolon may follow a
function's closing brace.

### Tail calls

A `return` whose value is a direct call to the same function reuses the
current frame on the default backend: the arguments are copied into the
parameters and execution continues at the top of the function. A tail
recursion can therefore run for millions of steps without growing the stack,
just like a `for` loop.

~~~kith
func sum_to(n, acc) {
    if n == 0 {
        return acc
    }
    return sum_to(n - 1, acc + n)
}

output.line(sum_to(1000000, 0)) .// 500000500000
~~~

The call has to be the whole return value. `return n + sum_to(n - 1)` uses the
result, so it stays an ordinary call. The Windows assembler backend applies
the same shortcut to calls with up to four arguments, and the LLVM backend
leaves the decision to LLVM's optimizer.

### Default values and named arguments

~~~kith
func greet(name, greeting = "Hello", times = 1) {
    repeat times {
        output.line("{greeting}, {name}!")
    }
}

greet("Ada")
greet("Bob", times = 2)
greet(greeting = "Hi", name = "Cleo")
~~~

A parameter can have a default value after `=`. A call may leave it out, and
may name any argument with `name = value`. Values given by name come after the
ones given in order, and each parameter gets one value (K129). A call can be
spread over several lines.

Default values are fixed when the program is built: numbers, text,
`true`/`false`, constants, enum members, `[]`, `{}`, and operators on those.
A parameter cannot default to another parameter (K131), and every parameter
after one with a default needs a default too (K131). A default `[]` or `{}`
is a new list or map in every call, so calls never share it. Built-in
functions take their values in order only.

## Top-level statements

Statements may stand outside a function. A program written this way gets an
implicit `main`, so a short script needs no wrapper:

~~~kith
#process

proc = open("testgame.exe")
base = module(proc, "game.exe")
value = read64(proc, base + 0x100)

close(proc)
~~~

The statements run top to bottom exactly as if they were the body of `main`. Structs and functions are declared first and the top-level statements follow them, and a program cannot mix top-level statements with a hand-written `func main()`; both cases are rejected with a diagnostic rather than guessed at.

Declarations still work the same way: the first assignment to a name sets its type, and `fixed` prevents reassignment. Because there is no function boundary, every name in a top-level script lives in the same scope.

### Top-level variables in functions

Variables created by top-level statements are global, with the same rules as
Python. A function can read them directly:

~~~kith
func show() {
    output.line("visits: {count}")
}

count = 3
show()
~~~

A function that assigns a name gets its own local variable, so it can never
change a top-level variable by accident. To change one, the function says so
with `global`:

~~~kith
func add_visit() {
    global count
    count += 1
}
~~~

`global a, b` names several at once, and it applies to the whole function.
Changing a field or element of a top-level struct or array (`origin.x += 1`,
`numbers[i] = 0`) needs no `global`, because it does not replace the variable
itself.

The compiler checks the mistakes Python only reports while running:

- assigning a top-level name without `global` and reading it first, such as
  `count += 1` (K258);
- calling a function before a top-level variable it uses has a value, also
  through other functions it calls (K259);
- `global` for a name that is not a top-level variable (K257), for a
  parameter (K256), or outside a function (K124).

A program written with `func main()` has no top-level variables; pass values
to other functions as parameters instead.

## Multi-file programs

`#` works like C++ `#include`, but you write the thing you want right after
it: `#process`, `#draw`, `#net`, or a file path. Paths are resolved relative
to the file that contains the directive:

~~~kith
#process
#"./math.kth"

output.line("{add(2, 3)}")
~~~

~~~kith
.// math.kth
func add(a, b) {
    return a + b
}
~~~

Rules:

- The CLI entry file is the only file that may contain top-level statements or
  `func main()`.
- Imported files may declare `#…` modules/imports, `struct`, and `func` only.
- All functions and structs share one flat namespace after loading. Duplicate
  names are errors.
- The same file imported through multiple paths is loaded once.
- Circular `#` import chains are rejected with a diagnostic.
- `#process` / `#draw` / `#net` in any loaded file enables that builtin module
  for the whole program.

There are no packages, visibility modifiers, or search paths in this build.

## Variables and constants

~~~kith
count = 42
pi = 3.14159
name = "Kith"
fixed max_energy = 9
~~~

The first assignment establishes a variable's type. Type inference can refine integers to floating point where needed; incompatible types are reported during semantic analysis. fixed prevents reassignment.

### Program constants

A top-level `fixed` whose value is built only from literals, operators and
other constants is a constant of the whole program. Every function sees it,
in every file, and it may sit next to a hand-written `func main()`:

~~~kith
fixed KB = 1024
fixed BUFFER = 64 * KB
fixed GREETING = "hello"

func buffer_pages() {
    return BUFFER / 4096
}
~~~

Constants are folded at compile time and replaced by their value at every
use, so they cost nothing at run time. They may refer to each other in any
order and across `#` imported files; a cycle is an error (K253), as is a value
that cannot be computed, such as `1 / 0`. A constant cannot be reassigned
(K211), and a parameter cannot take a constant's name (K255).

A top-level `fixed` that reads a variable or calls a function — for example
`fixed proc = open("game.exe")` — is an ordinary value local to `main`, as
before. Imported files may only declare constants (K123).

## Control flow

~~~kith
if count more 10 {
    output.line("large")
}
elif count more 0 {
    output.line("positive")
}
else {
    output.line("zero or negative")
}

n = 0

while n less 3 {
    output.line("again")
    n = n + 1
}

repeat 3 {
    output.line("again")
}

while n < 100 {
    if n == 10 {
        break
    }
    if n % 2 == 0 {
        n = n + 1
        continue
    }
    n = n + 1
}

total = 0
for i = 0 to 5 {
    total = total + i
}
~~~

Blank lines and spaces inside blocks are fine — write code with the same
breathing room you would use in C++.

Comparisons can use everyday words instead of symbols: `less` for `<`,
`more` for `>`, `at_most` for `<=`, and `at_least` for `>=`. The symbols
still work.

`while` re-checks its condition before every iteration and stops when the
condition is zero. A `repeat` count must be an integer; a zero or negative
count executes the body zero times.

Everyday loops stay small:

- `for i = start to end { ... }` — `i` runs from `start` up to (but not
  including) `end`, stepping by `1`
- `for i = start through end { ... }` — same, but `end` is included
- `for item in nums { ... }` — walk each element of an array
- `for i, item in nums { ... }` — the same, with `i` counting from 0
- `for key, value in ages { ... }` — walk a map's keys and values in the
  order the keys were added
- C-style `for init; condition; step { ... }` when you need a custom step
  (each clause optional; `for ;; { break }` is legal)

`break` leaves the nearest enclosing loop; `continue` jumps to that loop's step
(then re-checks the condition).

Logical **and** / **or** use `&&` and `||` with short-circuit evaluation
(the right side runs only when needed). Results are `0` or `1`.

### Compound assignment

`x op= value` is shorthand for `x = x op value` for every arithmetic and
bitwise operator: `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`,
`>>=`, `>>>=`. It works on variables, struct fields and array elements:

~~~kith
total += price
flags |= 0x4
p.x -= 1
nums[i] *= 2
for i = 0; i < n; i += 2 { ... }
~~~

The target is read and written in the same place, so it may not contain a
function call (`nums[next()] += 1` is K119) — store the index first.

### match

`match` compares one value against a list of arms and runs the first that
fits:

~~~kith
match code {
    200 { output.line("ok") }
    301, 302 { output.line("redirect") }
    400 to 500 { output.line("client error") }
    else { output.line("other") }
}
~~~

An arm lists one or more values separated by commas, or a half-open range
`low to high` (`low` included, `high` excluded, like `for i = a to b`).
Strings and floats match with `==` the same way integers do. The value is
evaluated once, arms never fall through, and the optional `else` arm must
come last (K122). `break` and `continue` inside an arm still refer to the
enclosing loop.

## together loops

Add `together` to a loop and its rounds run at the same time, on every CPU
core:

~~~kith
total = 0
for n in numbers together {
    total += n * n
}
output.line(total)
~~~

There are no threads, locks or channels to manage. The rule is simple:
**delete the word `together` and the program gives the same answer**, only
slower. A loop for which the compiler cannot show that does not compile.
The exceptions are listed under "What may differ" below.

It works on every loop whose number of rounds is known when it starts:

~~~kith
for item in list together { ... }
for i = 0 to n together { ... }
repeat n together { ... }
~~~

`while` and C-style `for` loops cannot run together (K125).

### What a round may do

Every variable a round sets before reading it belongs to that round alone.
Anything from outside the loop can be read freely. Results come out of the
loop in these forms:

| Form | Result |
|------|--------|
| `total += x`, `-=`, `*=`, `&=`, `\|=`, `^=` | combined over all rounds |
| `low = math.min(low, x)`, `high = math.max(high, x)` | smallest or largest value |
| `if score > best { best = score  winner = name }` | best value and what belongs to it; ties pick the same round as a normal loop |
| `list.push(x)`, `list = array.push(list, x)`, `array.concat`, `string.concat` | collected **in loop order** |
| `last = x` | value of the last round that sets it |
| changes to a map, see [Maps in together loops](#maps-in-together-loops) | combined for each key |
| `list[i] = x` | each round fills its own slot |
| `grid[y * width + x] = v` inside `for x = 0 to width` | each round fills its own row |
| `grid[y][x] = v`, `pets[i].age += 1`, `rows[y] = array.push(rows[y], v)` | each round changes its own row or struct |

A round may also change what is inside its own slot: the row of a grid, or
the fields of a struct in a list.

~~~kith
for y = 1 to height - 1 together {
    for x = 0 to width {
        next[y][x] = old[y - 1][x] + old[y + 1][x]
    }
}

for i = 0 to pets.length together {
    pets[i].age += 1
}

for y = 0 to height together {
    rows[y] = array.push(rows[y], y)
}
~~~

Every other use of `next` in the loop must use the same row, `next[y]`; to
look at neighbours, read from a second grid such as `old`. Changing a deeper
level, such as `cubes[y][x][z] = v`, or changing a row inside a called
function is rejected (K262).

Kith checks at the start of the loop that no row appears twice in the grid,
as with `array(height, row)`, and that no other variable the loop reads is
one of its rows or shares one. If that is not the case, the loop runs as a
normal loop, with the same result.

`list[i + 2]`, `list[start + i]` and `pixels[i * 3 + 1]` are slots too, as
long as the loop uses one such pattern for that list.

Output keeps its order as well. Text printed by a round appears in loop
order, never mixed with text from another round.

### Maps in together loops

Rounds can count, group and collect into a shared map. Each worker builds
its own map, and Kith combines them after the loop. Values and the order of
the keys are the same as in a normal loop:

~~~kith
counts = {}
groups = {}
for word in ["tea", "cake", "tea", "corn"] together {
    counts[word] = counts.get(word, 0) + 1

    letter = string.slice(word, 0, 1)
    if !groups.has(letter) {
        groups[letter] = []
    }
    array.push(groups[letter], word)
}
output.line("{counts["tea"]} {groups["c"].length}")
~~~

| Form | Result |
|------|--------|
| `m[key] = x` | the last round that sets the key wins |
| `if !m.has(key) { m[key] = x }` | the first round that sets the key wins |
| `m[key] = m.get(key, 0) + x` | combined for each key |
| `if !m.has(key) { m[key] = 0 }`, then `m[key] += x` | the same |
| `if m.has(key) { m[key] += x } else { m[key] = x }` | the same |
| `m[key] += x` | combined for keys that already exist; a missing key stops the program |
| `array.push(m[key], x)`, `array.concat`, `string.concat` | collected in loop order for each key |

In the combined forms, `-`, `*`, `&`, `|`, `^`, `math.max` and `math.min`
work like `+`. The `if`/`else` form does not support `-`.

Use one operation and one start value for each map. The start value must not
change during the loop. In the forms that name the key more than once, the
key may only use variables, fields, operators and the `string.*` and
`math.*` functions; store other keys in a variable first. With
`if !m.has(key) { m[key] = x }` alone, `x` follows the same rule and cannot
divide whole numbers or read a map entry. Anything else that uses the map in
the loop is rejected (K260, K262, K263).

Combining happens on one core. These loops help most when each round does
real work. If a round does little besides updating the map or its lists, a
normal loop can be faster, above all when most keys are new.

### What is rejected

The checks follow every function the loop calls, however deep.

| Code | Problem |
|------|---------|
| K260 | a round needs a value from an earlier round, or reads a result that is still being combined |
| K261 | `break` or `return`; use `continue` to skip a round |
| K262 | rounds would change the same list or struct |
| K263 | a called function changes a top-level variable, or reads one the loop is changing |
| K264 | `input.line`, `time.start`, `time.stop`, `sys.exit`, `env.set`, `net.listen`, drawing, and opening, closing or searching for processes |
| K265 | the start or end is not a whole number |
| K266 | the loop changes its own counter |

Two names can refer to the same list or map. If that could change the
result, Kith checks when the loop starts and, if needed, runs it as a normal
loop, so the result is still right. When the second name is inside other
data, the loop is rejected instead (K262).

### Workers

Kith picks the number of workers:

- loops that compute use one worker per CPU core;
- loops that wait, because they or a function they call use `sleep` or the
  network (other than `net.listen` and `net.close`), use up to 256 workers.

~~~kith
up = 0
for site in sites together {
    c = net.connect(site, 80)
    if c == 0 {
        output.line("{site}: DOWN")
    } else {
        up += 1
        net.close(c)
    }
}
~~~

Work is handed out in small pieces, so one slow round does not hold up the
rest. Loops that are too small to gain anything run without extra workers.
A `together` loop inside another one uses the worker it is already on.

Set the environment variable `KITH_WORKERS` when you run the program to
choose the number of workers for every `together` loop, for example
`KITH_WORKERS=4 ./program`. `KITH_WORKERS=1` runs all loops serially, a larger
number than the cores is allowed (up to 4096), and a value that is not a
positive number is ignored. The result does not depend on it.

### Seeing why a loop runs serially

A loop runs serially, with the same result, when the lists it fills share
data, such as `array(height, row)` where every row is the same list, or when
another variable it reads is one of the rows. Kith checks this when the loop
starts. To see it, build with `--warn-together` (or set `KITH_WARN_TOGETHER=1`
when building):

~~~
kith --build program.kth -out program --warn-together
note: the together loop at program.kth:5 runs serially: a row of 'grid' appears more than once
~~~

The note goes to standard error each time such a loop starts. The same option
also reports the other reasons a loop runs serially, each with the file and
line of the loop:

- it is inside another `together` loop;
- it has only one round;
- there is only one worker (one core, or `KITH_WORKERS=1`);
- its rounds are too short to gain anything, which Kith knows from the loop's
  shape or measures with the first round.

Without the option the program prints nothing extra.

### What may differ

- **Decimal sums** can differ from a normal loop in the last digits, because
  the numbers are added in a different order. The result does not depend on
  timing or on the number of cores.
- **Random numbers** differ from a normal loop, but are the same on every
  run and do not depend on the number of cores.
- **Files, network, processes, environment and time:** rounds use them in
  any order. Each `file.append` call is written as a whole.
- **A limit that calls a function** (`for i = 0 to count() together`) is
  worked out once, before the loop.
- **Raw memory** (`memory.*` and process memory) is not checked, as
  everywhere in Kith.
- If the program stops inside the loop, for example by dividing by zero or a
  position outside a list, it prints the output of the rounds before the
  failing one and then the error of the earliest failing round, the same as
  a normal loop would. Rounds after it never print.

## attempt blocks

`attempt` runs a block as one step: either all of it happens, or none of it
does.

~~~kith
for order in orders {
    attempt {
        stock[order.item] -= order.count
        total += order.price * order.count
        if stock[order.item] < 0 {
            fail("only {stock[order.item] + order.count} left")
        }
        output.line("sold {order.count}")
    } fail {
        output.line("skipped: {why}")
    }
}
~~~

When something inside the block fails, Kith puts back everything the block
changed and then runs the `fail` block. `why` holds the reason as text, such
as `list position 10 is outside the list of length 5`. `why` exists only
inside the `fail` block, and costs nothing when the block does not use it.

A block fails when:

- `fail(message)` is called, in the block or in any function it calls;
- the program would stop with an error: a position outside a list or text,
  a missing map key, division by zero, and every other error Kith checks
  while running.

`fail(message)` outside an `attempt` stops the program like any other error,
with the file, line and column.

### What is put back

Everything the block changed, also through the functions it calls:

- variables, including top-level variables changed with `global`;
- list items, and lists that grew, shrank or changed order (`push`, `pop`,
  `insert`, `sort`, `reverse`, `array.concat`);
- map entries that were added, changed or removed;
- struct fields;
- text;
- raw memory written with `memory.write`, `memory.copy`, `memory.fill` and
  the other `memory.*` writes;
- printed output: text from `output.line`, `output.error` and the other
  printing calls is held back and only appears when the block finishes. A
  failed block prints nothing.

Memory the block allocated is freed, and memory it freed stays valid until
the block has finished, so nothing leaks and nothing is freed twice.

Not put back: files, the network, other processes, environment variables,
time, `sleep` and random numbers. These leave the program, so Kith cannot
take them back.

### Leaving the block early

`return`, `break` and `continue` inside an `attempt` block work as usual
and keep the changes made so far:

~~~kith
func first_number(lines) {
    for line in lines {
        attempt {
            return parse(line)
        } fail {
            continue
        }
    }
    return 0
}
~~~

### Nested blocks

An `attempt` inside another one can fail on its own; the outer block goes on.
If the outer block fails later, the inner block's changes are put back too,
and its output never appears.

### Together

A `together` loop may use `attempt` in its rounds; each round fails or
succeeds on its own. A `together` loop inside an `attempt` block runs as a
normal loop, one round after another, so it can be put back.

### Speed

Code outside `attempt` runs at full speed: Kith compiles a second copy of the
functions an `attempt` block calls, and only that copy records changes. An
`attempt` that succeeds costs about 10 ns. Inside the block, the first change
to a list item, field or other place in memory is recorded, which costs a few
nanoseconds; changes to the block's own variables cost nothing. A failure
costs well under a microsecond.

Errors the processor reports, such as running out of stack or reading a bad
raw memory address, still stop the program. `attempt` needs the native or
LLVM backend.

## Expressions

Available operations, from loosest to tightest binding:

| Precedence | Operators | Meaning |
|-----------|-----------|---------|
| 1 | `\|\|` | logical or (short-circuit, result 0 or 1) |
| 2 | `&&` | logical and (short-circuit, result 0 or 1) |
| 3 | `==` `!=` `<` `<=` `>` `>=` | comparison (result 0 or 1) |
| 4 | `\|` | bitwise or |
| 5 | `^` | bitwise xor |
| 6 | `&` | bitwise and |
| 7 | `<<` `>>` `>>>` | shift left, arithmetic shift right, logical shift right |
| 8 | `+` `-` | add, subtract |
| 9 | `*` `/` `%` | multiply, divide, integer remainder |
| unary | `-` `!` `~` | negate, logical not, bitwise not |

Parentheses control grouping, and `a[i]` indexes an array. Unlike C, the
bitwise operators bind tighter than comparisons, so `flags & 1 == 0` means
`(flags & 1) == 0`.

Arithmetic uses signed 64-bit integers or IEEE-754 double-precision floating
point. Integer arithmetic wraps on overflow (two's complement). Integer
division rounds toward zero and `%` keeps the sign of the left side, as in C.
Dividing a whole number by zero stops the program with the file, line and
column, and a help line, the same as a compile-time error:

~~~text
game.kth:7:15: error: division by zero
  help: Check the divisor before dividing, such as if divisor != 0.
~~~

The smallest integer divided by `-1` wraps to itself instead of crashing, and
`x % -1` is `0`. Division by a constant other than `0` and `-1` needs no check,
and the check for a variable costs one compare that the processor predicts.
Dividing a decimal by zero follows IEEE-754 and gives `inf`, `-inf` or `nan`,
which print as those words. There is no floating-point remainder.

Bitwise operators take integers or addresses and produce integers; floats
are rejected (K251). `>>` keeps the sign, `>>>` shifts in zeros. A shift
count uses its low six bits, as on x86-64, so `1 << 64` is `1` and every
shift is defined.

### Numeric literals

~~~kith
count = 1_000_000          .// _ between digits is ignored
mask = 0xFFFF_0000         .// hexadecimal
bits = 0b1010_1010         .// binary
rate = 2.5e-3              .// float with exponent
all = 0xFFFFFFFFFFFFFFFF   .// hex and binary spell a full 64-bit pattern: -1
~~~

Decimal integers must fit in a signed 64-bit value.

### Conversions

`int(x)` converts a float to an integer by truncating toward zero; values
beyond the 64-bit range clamp to the nearest limit and NaN becomes `0`.
`int(address)` gives the numeric value of a pointer. `float(n)` converts an
integer to a float. Integers already promote to floats automatically in
mixed arithmetic, so `float` is only needed to force float division:

~~~kith
whole = int(3.9)              .// 3
average = float(total) / count
~~~

Text is converted with `string.parse_int` / `string.parse_float` and
`string.from_int` / `string.from_float`.

## Arrays

An array, or list, holds items of one kind. `array.push` adds one more:

~~~kith
nums = [10, 20, 30]
empty = []
slots = array(4)          .// four zero integers
filled = array(3, 7)      .// [7, 7, 7]
~~~

Items can be numbers, text, structs, maps or other lists (see
[Nested data](#nested-data)). When whole numbers and decimals are mixed, all
of them become decimals. `array(n)` makes `n` zeros; `array(n, fill)` puts
`fill` in every slot. A list, map or struct that `fill` creates is made again
for every slot, so `array(3, array(4, 0))` has three separate rows. A
variable used as `fill` puts the same list, map or struct in every slot.

Everyday access uses `[]` (same as `read` / `write`):

~~~kith
value = nums[0]
nums[1] = 99
output.line("count: {nums.length}")

for item in nums {
    output.line("{item}")
}
~~~

`.length` is the number of elements. Positions start at 0. Every list
position is checked: reading or writing a position that does not exist stops
the program with the file, line and column, for example:

~~~text
game.kth:12:19: error: list position 5 is outside the list of length 3
  help: Check the position against .length before using it.
~~~

A negative position is outside the list too. The check is a single compare
with a branch the processor predicts; the benchmarks measured no slowdown.

~~~kith
nums = array.push(nums, 40)
last = array.pop(nums)
~~~

`array.push(a, value)` adds `value` to the end of `a` and returns `a`. An
empty `[]` takes the kind of the first value added to it. `array.pop(a)`
removes and returns the last item; popping an empty array yields `0` (`""`
for text), without any error. Check `.length` before popping, above all from
a list of lists, maps or structs. `array.pop(a, position)` removes the item at
any position, so `pop(a, 0)` takes the first one. `array.concat(a, b)` adds every item of `b` to `a` and returns `a`.

### Sorting, searching and changing lists

~~~kith
scores = [42, 7, 19]
scores.sort()                  .// [7, 19, 42]
scores.reverse()               .// [42, 19, 7]
at = scores.find(19)           .// 1, or -1 when it is missing
if scores.has(7) {
    scores.insert(0, 100)      .// [100, 42, 19, 7]
}
first = scores.pop(0)          .// 100; scores is [42, 19, 7] again
~~~

| Call | Result |
|------|--------|
| `array.sort(a)` | sorts numbers from small to large and text by its bytes; returns `a` |
| `array.reverse(a)` | turns the order around; returns `a` |
| `array.find(a, value)` | position of the first item equal to `value`, or `-1` |
| `array.has(a, value)` | `1` when an item equals `value`, else `0` |
| `array.insert(a, position, value)` | moves items from `position` on one place back and puts `value` there; `position` may be `a.length`; returns `a` |
| `array.pop(a, position)` | removes and returns the item at `position` |

`sort`, `find` and `has` work on lists of numbers or text (K235); text is
compared by content, decimals by value. Sorting is not stable, which only
matters for equal items, and those are the same for numbers and text. Long
lists of whole numbers or decimals are sorted with a radix sort, which takes
time in proportion to the length instead of comparing items again and again. A wrong position for `insert` or
`pop(a, position)` stops the program with the file and line, like `a[i]`.
An item taken with `pop` is freed automatically when the list is a local
variable that owns all its items; see [Automatic freeing](#automatic-freeing).

### Methods on lists, text and maps

Every list function can be called on the list itself, and every `string.`
function on the text itself:

~~~kith
words = "pear,fig,apple".split(",")
words.sort()
output.line(words.join(" + "))     .// apple + fig + pear
output.line("  Kith ".trim().upper())
nums = [1, 2, 3]
nums.push(4)
last = nums.pop()
~~~

`list.f(x)` means `array.f(list, x)` for `push`, `pop`, `concat`, `slice`,
`sort`, `reverse`, `find`, `has` and `insert`, and `list.join(sep)` means
`string.join(list, sep)`. `text.f(x)` means `string.f(text, x)`. A name that
does not exist for that kind of value is an error (K272).

Assigning an array, storing it or passing it to a function never copies it.
Every name refers to the same array and sees each change, including added
items. `array.slice(a, 0, a.length)` makes a copy; lists, maps and structs
inside it are still shared. `memory.free(a)` releases only `a` itself, not
what it holds, and no other name may use `a` afterwards.

When `#process` is active, `read`/`write` still mean process memory if the first argument is a process handle. Pass an array as the first argument to use the array forms.

## Maps

A map looks up values by key. Keys are all text or all whole numbers, and
the values are all one kind:

~~~kith
ages = {"ada": 36, "bob": 41}
ages["cleo"] = 29
output.line(ages["bob"])

for name in ages {
    output.line("{name} is {ages[name]}")
}

counts = {}
for word in ["tea", "cake", "tea"] {
    counts[word] = counts.get(word, 0) + 1
}
~~~

| Call | Result |
|------|--------|
| `ages["bob"]` | the value; a missing key stops the program and shows the file, line, column and key |
| `ages["bob"] = 42` | adds or replaces a value |
| `ages.get("zoe", 0)` | the value, or the second argument when the key is missing |
| `ages.has("zoe")` | `1` when the key exists, else `0` |
| `ages.remove("bob")` | `1` when a key was removed, else `0` |
| `ages.keys()` / `ages.values()` | new lists, in the order the keys were added |
| `ages.length` | number of keys |

`counts[word] = counts.get(word, 0) + 1` and `totals[key] += amount` find the
key once, not twice, when the map holds numbers and the right side only does
arithmetic: no function calls and no other use of a map.

Looping goes through the keys as they were when the loop started. These
calls also work on a map inside other data, such as
`stock["fruit"].has("pear")`. A variable named like a built-in module, such
as `string`, `file`, `math`, `time` or `map`, cannot call methods, because
`name.f(...)` then means the built-in.

Assigning a map, storing it or passing it to a function shares the same map.
A `together` loop can read a shared map, or change it in the forms listed
under [Maps in together loops](#maps-in-together-loops).
A whole map can be printed (see [Printing whole values](#printing-whole-values)),
but not passed to most other built-ins (K268).

## Structs

A struct declares a fixed set of named fields. Field types are inferred from
construction and later assignments, the same way local variables work:

~~~kith
struct Point {
    x
    y
}

p = Point(10, 20)
output.line("x: {p.x}")
p.x = p.x + 1
~~~

Construct with the struct name as a call. Arguments go to the fields in
declaration order, or by name: `Point(y = 2, x = 1)`. A field can have a
default value, written like a parameter default, and a construction may then
leave it out:

~~~kith
struct Config {
    host
    port = 8080
    tags = []
}

local = Config("localhost")
other = Config("example.org", tags = ["live"])
~~~

Field reads use `.name`; field writes use `name.field = value`.

Structs are heap values stored as a single pointer in a local slot. Each field
occupies eight bytes and can hold a number, text, list, map or struct. Each
field holds one kind of value in the whole program (K217). Assigning a
struct, storing it or passing it to a function shares the same struct. Using
a whole struct value in arithmetic is an error — read or write the fields
instead.

Empty structs, duplicate field names, and colliding function/struct names are
rejected with diagnostics.

### Methods

A function written inside a struct is a method. It gets the struct it is
called on as `self`:

~~~kith
struct Vec {
    x = 0.0
    y = 0.0

    func length() {
        return math.sqrt(self.x * self.x + self.y * self.y)
    }

    func add(other) {
        return Vec(self.x + other.x, self.y + other.y)
    }

    func scale(by = 2.0) {
        self.x *= by
        self.y *= by
    }
}

v = Vec(3.0, 4.0)
output.line(v.length())        .// 5.0
v.scale()
w = v.add(Vec(y = 1.0))
~~~

`v.length()` calls `Vec.length` with `v` as `self`; `Vec.length(v)` is the
same call. A method can change the fields of `self`, call other methods, take
default values and named arguments, and be called on any expression that
gives a struct, such as `pets[0].learn("sit")` or `tree.left.total()`.
Writing `self` as the first parameter yourself is allowed too. A method and a
field of the same struct cannot share a name (K128), and calling a method the
struct does not have is an error (K272).

Methods are ordinary functions underneath, so they cost nothing extra and can
be called from `together` loops like any other function.

## Enums

An enum gives names to a set of whole numbers:

~~~kith
enum Color { Red, Green, Blue }
enum Key { Space = 32, Enter = 13, Escape = 27 }

paint = Color.Green
match paint {
    Color.Red { output.line("red") }
    Color.Green { output.line("green") }
    else { output.line("something else") }
}
output.line(Color.name(paint))   .// Green
~~~

Members count up from `0`, or from the last value given with `=`, which may
be any constant expression. `Color.Green` is a program constant: it is
replaced by its number when the program is built, so it costs nothing and
works in `match`, in `fixed` constants and as a default value. A member is a
plain integer, so it can be stored in lists, maps and fields, compared and
printed. `Color.name(value)` gives the member's name as text, or `""` when no
member has that value. Enums may be declared in any file loaded with `#`.
An empty enum, a repeated member, an unknown member and an enum name that is
already taken are errors (K127).

## Nested data

Lists, maps and structs can hold each other, as deep as you need:

~~~kith
struct Pet {
    name
    tricks
}

grid = [[1, 2], [3, 4]]
grid[1][0] = 30

pets = {"rex": Pet("Rex", ["sit"])}
array.push(pets["rex"].tricks, "roll")

groups = {}
for word in ["apple", "bean", "avocado"] {
    letter = string.slice(word, 0, 1)
    if !groups.has(letter) {
        groups[letter] = []
    }
    array.push(groups[letter], word)
}
output.line("{groups["a"].length}")
~~~

A struct can hold a list of its own kind, which makes trees simple:

~~~kith
struct Node {
    value
    children
}

func total(node) {
    sum = node.value
    for child in node.children {
        sum += total(child)
    }
    return sum
}

tree = Node(1, [Node(2, []), Node(3, [])])
output.line("{total(tree)}")
~~~

Kith works out what everything holds, including lists and maps that start
empty:

- All items of one list are the same kind, and so are all values of one map.
  A list of number lists cannot also hold a list of text (K236, K217, K268).
- A function parameter takes the same kind of data in every call (K267).
- Two names for the same list or map always hold the same kind of items. If
  a decimal is added through one name, the items are decimals through the
  other name too.
- The list from `keys()` on a map with whole-number keys cannot take
  decimals (K217).
- A list cannot contain itself (K217).

### Printing whole values

`output.line`, `output.write`, `output.error` and `{value}` in text show a
whole list, map or struct, with everything inside it:

~~~kith
struct Point {
    x
    y
}

output.line([1, 2, 3])                  .// [1, 2, 3]
output.line({"ada": 36, "bob": 41})     .// {"ada": 36, "bob": 41}
output.line(Point(1, 2.5))              .// Point(x=1, y=2.5)
names = ["a", "say \"hi\""]
output.line("names: {names}")           .// names: ["a", "say \"hi\""]
~~~

Text inside a list, map or struct is shown in quotes, with `\"`, `\\`, `\n`,
`\t` and `\r` written the way they are written in Kith. Maps keep the order
their keys were added in. Data nested more than 40 levels deep, such as a
struct that refers back to itself, is cut off with `...`.

### Comparing whole values

`==` and `!=` compare whole lists, maps and structs by what they hold, the
way Python does: lists item by item, maps by their keys and values in any
order, and structs field by field, as deep as the data goes:

~~~kith
output.line([1, 2] == [1, 2])                   .// 1
output.line({"a": 1, "b": 2} == {"b": 2, "a": 1}) .// 1
output.line(Point(1, 2) != Point(1, 3))         .// 1
~~~

Both sides must hold the same kinds of values (K219). Decimals compare as
numbers, so `0.0` equals `-0.0` and `nan` equals nothing.

## Strings

~~~kith
value = 150 + 350
output.line("Result: {value}")
output.line("A literal newline follows:\nnext line")
~~~

Supported string escapes are `\n`, `\r`, `\t`, `\"`, `\\`, `\xHH` (one byte in
hexadecimal) and `\{` / `\}` for literal braces. Interpolations are
expressions between unescaped braces:

~~~kith
output.line("total: {total}")       .// interpolation
output.line("json: \{\"n\": {n}\}")  .// json: {"n": 5}
~~~

An interpolation may contain any expression, including calls that take
strings: `"{string.upper("hi")}"` is `HI`.

A float printed with no format, such as `{x}` or `output.line(x)`, shows the
shortest text that keeps at least one digit after the point: `5.0`, `2.5`,
`0.333333333`. This is how decimals print everywhere a format is not given:
`output.line`, text interpolation, lists, maps and structs, and
`string.from_float`. Use `{x:.2}` or another format (below) to keep an exact
number of digits, including trailing zeros.

### Formatting values

A colon after the value chooses how it is written:

~~~kith
price = 3.14159
count = 1234567
address = 0x7FF6A000
output.line("{price:.2}")       .// 3.14
output.line("{count:,}")        .// 1,234,567
output.line("{address:#x}")     .// 0x7ff6a000
output.line("{7:03}")           .// 007
output.line("{0.256:.1%}")      .// 25.6%
output.line("[{"tea":<6}]")     .// [tea   ]
~~~

The parts are written in this order, and each one is optional:

| Part | Meaning |
|------|---------|
| `<` `>` `^` | align left, right or in the middle of the width; numbers go right and text goes left when no alignment is given |
| `#` | add `0x`, `0X`, `0b` or `0o` before hex, binary and octal digits |
| `0` | fill the width with zeros after the sign instead of spaces |
| width | the smallest number of characters, such as `8`; at most `4096` |
| `,` | put a comma between every three digits of a whole part |
| `.N` | `N` decimals for numbers (`0` to `18`); for text, cut it after `N` characters |
| `x` `X` `b` `o` | whole numbers in lowercase hex, uppercase hex, binary or octal; negative numbers show their 64-bit pattern, like C |
| `d` | whole number digits |
| `f` | decimals; 6 of them unless `.N` says otherwise |
| `%` | multiply by 100 and add `%`; 6 decimals unless `.N` says otherwise |

A whole number with `.N`, `f` or `%` is shown as a decimal. A decimal without
`.N` shows 9 decimals, the same as when it is printed without a format.
Rounding goes to the nearest digit, and halves round away from zero. Widths
count characters, so `ä` counts once. A decimal cannot use `x`, `X`, `b`, `o`
or `d`, text can only use alignment, width and `.N`, and lists, maps and
structs cannot be formatted (K273). Writing a format Kith does not know is an
error too (K273).

The current compiler writes strings as UTF-8 bytes.

Strings support `.length` (byte count, same as `string.length`) and these helpers:

~~~kith
text = "hello world"
output.line("{text.length}")
head = string.slice(text, 0, 5)
joined = string.concat(head, "!")
order = string.compare("abc", "abd")
words = string.split(text, " ")
again = string.join(words, " ")
~~~

`text[i]` reads one byte of `text` as its own one-character string, the
same way `nums[i]` reads one item of a list, and `for letter in text`
walks every byte in order:

~~~kith
word = "cat"
first = word[0]            .// "c"
for letter in word {
    output.write(letter)
}
~~~

A position outside the text stops the program with the file and line, like
`nums[i]` (K250). `text[i] = x` is rejected (K274); build a new text instead,
for example with `string.slice` and `string.concat`, or `"{a}{b}{c}"`.

| Call | Result |
|------|--------|
| `text.length` / `string.length(text)` | byte length as an integer |
| `a == b`, `a != b`, `a < b`, ... | content comparison via `string.compare` ordering |
| `string.compare(a, b)` | `-1`, `0`, or `1` (like `memory.compare`) |
| `string.slice(text, start, length)` | substring; out-of-range → `""` |
| `string.split(text, sep)` | array of pieces between each `sep`; empty `sep` splits into single bytes |
| `string.join(parts, sep)` | one string with `sep` between elements; empty array → `""` |
| `string.trim(text)` | drop leading/trailing bytes ≤ 32 (space, tab, CR, LF) |
| `string.has(text, part)` | `1` when `part` occurs in `text`, else `0`; empty `part` → `1` |
| `string.find(text, part)` | byte offset of `part`, or `-1`; empty `part` → `0` |
| `string.starts_with(text, part)` / `string.ends_with(text, part)` | `1` on a head/tail match, else `0`; empty `part` → `1` |
| `string.chars(text)` | every byte as its own one-character string; empty text → empty array |
| `string.encode64(text)` | standard base64 with `=` padding; empty text → `""` |
| `string.decode64(text)` | back from base64, or `""` when the text is not valid base64 |
| `string.hash(text)` | 64-bit FNV-1a fingerprint as an integer; equal texts share a hash |
| `string.encode_hex(text)` | lowercase hex, two digits per byte; empty text → `""` |
| `string.decode_hex(text)` | back from hex, or `""` when a pair is missing or not a hex digit |
| `string.lines(text)` | string array split on line breaks, without the breaks; empty text → empty array |
| `string.upper(text)` / `string.lower(text)` | ASCII-only case fold; other bytes unchanged |
| `string.repeat(text, n)` | `text` copied `n` times; non-positive `n` → `""` |
| `string.replace(text, old, part)` | every non-overlapping `old` becomes `part`; empty `old` copies `text` |
| `string.from_int(n)` / `string.from_float(x)` | decimal text, same as interpolation (`3.5` → `"3.5"`, `5.0` → `"5.0"`) |
| `array.slice(a, start, len)` | new array with at most `len` elements from `start`; out-of-range → empty |
| `string.concat(a, b)` | new heap string `a` then `b` |
| `string.parse_int(text)` | leading blanks, optional sign, then digits; stops at the first other byte; `0` when there are no digits; numbers beyond the 64-bit range give the nearest limit |
| `string.parse_float(text)` | the same, with an optional fraction and exponent such as `-1.5e-3` or `2E10`; `inf`, `-inf` and `nan` in any case; `0.0` when there are no digits |

Lengths and offsets are bytes of the UTF-8 representation. Negative start or
non-positive length yields `""`.

Building text step by step is fast: when a loop only ever extends a text
variable, with `text = "{text}..."` or `text = string.concat(text, ...)`, and
reads it nowhere else in the loop, Kith collects the pieces in a growing
buffer and assigns the text once after the loop. A hundred thousand pieces
take milliseconds instead of copying the whole text every time.

Each of these can also be called on the text itself, including on a text in
quotes: `name.upper()`, `line.split(",")`, `"a-b".split("-")` and
`"abc".length` mean the same as the `string.` forms.

## Math

Always-on. Integer helpers keep integers when every argument is an integer;
floating helpers promote integers and return floats. Transcendentals use x87;
sqrt/min/max/abs/floor/ceil/round/trunc use SSE.

~~~kith
output.line("{math.sqrt(9.0)}")
output.line("{math.sin(math.to_radians(90.0))}")
output.line("{math.clamp(15, 0, 10)}")
~~~

| Group | Calls |
|------|--------|
| Constants | `math.pi()` `math.tau()` `math.e()` |
| Scalar | `math.abs` `math.min` `math.max` `math.clamp` `math.sign` |
| Rounding | `math.floor` `math.ceil` `math.round` `math.trunc` `math.fract` |
| Powers | `math.sqrt` `math.pow` `math.hypot` `math.exp` `math.log` `math.log2` `math.log10` |
| Trig | `math.sin` `math.cos` `math.tan` `math.asin` `math.acos` `math.atan` `math.atan2` |
| Utility | `math.lerp` `math.copy_sign` `math.to_degrees` `math.to_radians` |

Angles for trig are radians. Large-magnitude inputs to `sin`/`cos`/`tan` are only
partially reduced by the hardware — keep arguments near a sensible range for
best accuracy.

## File and console input

These builtins are always available (no `#` module required). Paths and text are
UTF-8 strings. Failures return an empty string or `0` rather than aborting.

Standard output is buffered, the same way C's stdio buffers it: when stdout
is a console or terminal every completed line appears immediately, and when
it is redirected to a file or pipe the output is written in 64 KiB blocks.
The buffer is flushed before `output.error`, `input.line`, `os.run`,
`os.output`, `sys.exec`, `sleep` and the calls that may wait for the network
(`net.accept`, `net.recv`, `net.connect` and `net.resolve`), and when the
program exits — normally or through `sys.exit` — so prompts, interleaved
stderr and "listening on port ..." lines appear before the program waits.

`output.write(value)` prints without the trailing newline, so one line can be
built from several parts — `output.write("sum: ")` followed by
`output.write(total)` stays on the same line. It accepts the same values as
`output.line` and also returns `0`.

`output.error(value)` is the same print with a newline, but to standard
error instead of standard output — the right place for backend logs,
warnings, and diagnostics that must not pollute piped program output:

~~~kith
output.line("{answer}")
output.error("served in {took} ms")
~~~

~~~kith
text = file.read("notes.txt")
ok = file.write("out.txt", text)
ok = file.append("log.txt", "line\n")
ok = file.exists("notes.txt")
line = input.line()
~~~

| Call | Result |
|------|--------|
| `file.read(path)` | whole file as a string, or `""` |
| `file.write(path, text)` | overwrite file; `1` on success, `0` on failure |
| `file.append(path, text)` | append text; `1` / `0` |
| `file.exists(path)` | `1` if the path exists, else `0` |
| `file.remove(path)` | delete the file; `1` on success, `0` when it is missing or locked |
| `file.rename(path, newPath)` | move or rename the file; `1` on success, `0` on failure |
| `file.copy(path, newPath)` | copy the file; overwrites the destination; `1` on success, `0` on failure |
| `file.list(path)` | names in the directory as a string array, sans `.` and `..`; empty array when missing |
| `file.size(path)` | byte size of the file, or `0` when it is missing or unreadable |
| `file.isdir(path)` | `1` when the path is a directory, else `0` |
| `file.lines(path)` | whole file as a string array split on line breaks, without the breaks; empty array when missing |
| `input.line()` | one line from stdin without trailing CR/LF, or `""` on EOF |

`file.read` rejects files larger than 64 MiB and returns `""`. There is no binary
mode, seek API, or open-handle table in this build.

`env.get(name)` reads one environment variable — handy for backend settings
like ports and keys without a config file:

~~~kith
port = env.get("PORT")
if string.length(port) == 0 {
    port = "8080"
}
~~~

A missing variable returns `""`, the same failure style as the file builtins.
`env.set(name, value)` writes one for the current process and returns `1`
on success, which is how a program passes settings to tools it launches.

`rand.int(min, max)` returns one integer in `[min, max]` from a fast
built-in generator (no OS call on the hot path):

~~~kith
roll = rand.int(1, 6)
backoff = rand.int(100, 500)
~~~

When `max` sits below `min` the call returns `min`, so a flipped range can
never trap or loop. `rand.float()` returns a double in `[0, 1)` from the
same generator without touching the operating system.

## Built-in functions

For simple duration measurements, `time.start(unit)` starts a high-resolution timer and `time.stop()` stops it and prints the elapsed duration automatically. The zero in the unit literal selects the output unit; it is not a sleep duration:

~~~kith
time.start(0_ms) .// milliseconds
.// or time.start(0_s) for seconds
.// or time.start(0_ns) for nanoseconds

repeat 100000 {
    result = result + x + y
}

time.stop()
~~~

Supported timer unit selectors are `0_ms`, `0_s`, and `0_ns`. The `time.stop()` output starts with `elapsed: `, then the value, the selected unit and a newline. Millisecond and second values are rounded to two fractional digits, and nanoseconds are printed as an integer.

For lower-level measurements, `time.nanos()` and `time.micros()` return monotonic timestamps scaled to nanoseconds and microseconds. `time.ticks()` reads raw Windows performance-counter ticks and `time.frequency()` returns ticks per second. Convert differences after measuring so timestamp conversion is not part of the timed section. `time.now()` returns wall-clock milliseconds since the Unix epoch, handy for backend timestamps and log lines. `time.date()` and `time.clock()` format the same wall clock for humans as `YYYY-MM-DD` and `HH:MM:SS`.

The timer's physical resolution depends on Windows and the hardware; more decimal places do not create finer physical precision. A single tiny operation can measure as zero ticks, so use repeated iterations and compare repeated runs for microbenchmarks.

## Draw and color

Import with `#draw`. It works on Windows and Linux. Drawing goes to a
transparent top-most overlay that mouse clicks pass through. The hot path keeps
colors as packed `AARRGGBB` integers — no heap, no string parse at draw time.

On Linux the overlay is an X11 window, so it also works on Wayland desktops
that run Xwayland. Kith loads `libX11` when the program first draws, so
programs that do not draw never need it. The overlay is only see-through when
a compositor is running, which every common desktop does. When there is no X
display or no 32-bit visual, `draw.begin()` prints why and returns `0`, and
drawing does nothing.

### Color forms

~~~kith
#draw

a = color(0, 255, 0)          .// r, g, b → opaque
b = color(0x00FF00)           .// 24-bit RGB hex → opaque
c = color(0x8000FF00)         .// 32-bit AARRGGBB hex (alpha kept)
d = color(0, 255, 0, 128)     .// r, g, b, a
e = 0xFF00FF00                .// raw packed value, no call
~~~

All of these produce the same integer type. Prefer a raw `0xAARRGGBB`
literal or a constant `color(...)` call when the value never changes; both are
plain integers after packing. Packing a color stays on the integer ALU and
never touches the heap.

### Circle and line

`draw.circle(x, y, radius, color)` and `draw.line(x1, y1, x2, y2, color)` use
screen pixels from the top-left:

~~~kith
#draw

draw.begin()
draw.circle(960, 540, 120, color(0, 255, 0))
draw.line(100, 100, 500, 400, color(255, 0, 0))
draw.present()
~~~

`draw.begin()` clears the overlay to transparent. Circles and lines write into
an off-screen buffer (midpoint / Bresenham). `draw.present()` shows that
buffer at once: with `UpdateLayeredWindow` on Windows and `XPutImage` on
Linux. Batch every shape for a frame between `begin`
and `present` — that is the fast path. Calling present per shape forces a full
screen update each time and is deliberately not the default style.

### Overlay target

By default the overlay is fullscreen. Bind it to a game window so world-to-screen
coordinates match the client area:

~~~kith
draw.attach(proc)              .// main window of an opened process
draw.target("AssaultCube")     .// or find by title
w = draw.width()
h = draw.height()
~~~

Each `draw.begin()` repositions and resizes the overlay to that client rectangle.
`draw.target` finds a window whose title contains the text on Linux and has
exactly that title on Windows. On Linux, `draw.attach` finds the window
through its `_NET_WM_PID`, which GTK, Qt, SDL and most other toolkits set.
On Windows, `sleep` pumps window messages while waiting so the overlay does
not freeze.

### ESP helpers

~~~kith
draw.load_matrix(proc, base + 0x17DFD0)
if draw.project(x, y, z) {
    draw.box(proj.x() - 10, proj.y(), proj.x() + 10, proj.y() + 40, color(255, 0, 0))
}
~~~

`draw.load_matrix` caches sixteen float32s from the target. `draw.project`
writes screen pixels read back with `proj.x()` / `proj.y()` and returns 0 when
the point is behind the camera. `draw.box` draws four lines in one call.

## Process information

Import the process module with `#process`. It works on Windows and
on x86-64 Linux (kernel 5.3 or newer), with the same functions and results;
see "Process memory on Linux" for the differences. Without the directive, the process
names below are rejected with a diagnostic that names the missing module, so a
program cannot silently call into the module by accident.

~~~kith
#process

func main() {
    pid = process.current_id()
    output.line("Current process ID: {pid}")
}
~~~

`process.current_id()` returns the Windows process ID of the current program as a
64-bit integer. It is the only process function that does not need the module
import.

Command-line arguments arrive as strings, index 0 being the program itself:

~~~kith
host = arg(1, "127.0.0.1")
port = arg(2, 8080)
output.line("hello, {host}")
~~~

`sys.args_count()` is the argument count including the program name.
`arg(i, default)` reads argument `i`, or uses `default` when that slot is
missing — text default for text, number default for a whole number.
`sys.args(i)` / `sys.args(i, default)` and `sys.int(i, default)` still work
when you want the longer names. Spaces inside one argument need double
quotes on the command line:

~~~console
program.exe "hello world" 8080
~~~

There is deliberately no `argv` array to walk: indexed reads keep argument
handling one obvious call, the same way `array(n)` keeps allocation to one
call.

Running a child process is one call too. `sys.exec(command)` starts the
program (directly on Windows, through `sh` on Linux), waits for it, and returns its exit
code, or `-1` when the program could not start:

~~~kith
code = sys.exec("cmd /c exit 42")
output.line("child said: {code}")
~~~

`os.run(command)` runs any terminal command, waits for it and returns its
exit code. It uses the system shell (`sh` on Linux, `cmd` on Windows), so
pipes, `&&` and shell commands such as `dir` work. Input and output are
connected to the terminal as usual:

~~~kith
code = os.run("git status")
os.run("echo one && echo two")
~~~

`os.output(command)` works the same way, but returns what the command
printed as text, without line breaks at the end. Error messages still go to
the terminal:

~~~kith
branch = os.output("git branch --show-current")
~~~

Commands differ between systems. Each call starts a new shell, so `cd` does
not affect the next one. Never build a command from text you do not trust,
such as a web request: the shell would run whatever it contains. In a
`together` loop, command output appears as it happens, not in loop order.

With `sys.exec`, the window stays hidden while the child runs, so backend tools and build
scripts stay quiet. Quote program paths with spaces the same way as on the
command line; shell builtins such as `dir` need an explicit `cmd /c` front,
because no shell expands them otherwise.

Resolving a name to an address is the same shape. `net.resolve(host)`
returns the first IPv4 address as dotted text, or `""` when the name does
not resolve:

~~~kith
ip = net.resolve("localhost")
output.line("local: {ip}")
~~~

An empty host resolves to the local machine address, which is handy for
logging which interface a backend binds. Only IPv4 comes back; a name with
only IPv6 records resolves as missing.

Text that travels gets encoded in one call. `string.encode64` and
`string.decode64` move bytes through standard base64 for tokens, data URLs,
and basic auth headers, and `string.hash` folds any text into one 64-bit
FNV-1a fingerprint for checksums and table keys:

~~~kith
token = string.encode64("user:secret")
back = string.decode64(token)
key = string.hash("users:42")
output.line("{back} {key}")
~~~

Decoding rejects anything that is not canonical base64 — wrong length,
misplaced padding, or foreign bytes all come back as `""` rather than
guessing. Hashing is intentionally not cryptographic; it trades strength
for a few nanoseconds per byte when all that matters is spreading keys
evenly. Hex is the same idea in a smaller alphabet:
`string.encode_hex` doubles each byte into lowercase pairs and
`string.decode_hex` folds pairs back, returning `""` on odd length or a
non-hex digit. And `string.lines` splits any text into a string array the
same way `file.lines` splits a file.

The machine itself answers three calls. `sys.cpu()` is the processor
count for sizing worker pools, `sys.uptime()` is milliseconds since boot
for dashboards, and `sys.hostname()` is the computer name for log lines:

~~~kith
output.line("workers: {sys.cpu()}")
output.line("up: {sys.uptime()} ms on {sys.hostname()}")
~~~

Calendars stay as short as clocks. `time.date()` is the local day as
`YYYY-MM-DD` and `time.clock()` is the local time as `HH:MM:SS`, both
zero-padded so logs sort as text:

~~~kith
output.line("{time.date()} {time.clock()}")
~~~

Windows programs can also hand a document to the desktop. `sys.open(path)`
asks the shell to open a file, folder, or URL with its default app and
returns `1`, or `0` when nothing handles it:

~~~kith
ok = sys.open("report.html")
~~~

Sockets stay one call per step too. A client connects, sends, reads, and
closes; every call takes a small integer handle and a bad handle simply
yields `0` or `""`:

~~~kith
c = net.connect("example.com", 80)
sent = net.send(c, "GET / HTTP/1.0\r\nHost: example.com\r\n\r\n")
page = net.recv(c)
closed = net.close(c)
~~~

To only ask "is this port open?", use one call: `net.open(host, port)`
connects, closes right away, and returns `1` or `0`:

~~~kith
if net.open("127.0.0.1", 80) {
    output.line("web server is up")
}
~~~

A full scan stays small. `#net`, then name the hosts and the port
range, then `net.scan` runs a block for every open port (`together` uses
every core). IPv4 addresses may be written without quotes.
`.len` is short for `.length`:

~~~kith
#net
host = net.host(127.0.0.1)
ports = net.ports(1, 1024)
open = net.scan(host, ports, together) {
    output.line("open: {port}")
}
output.line("done, {open.len} open")
~~~

`net.send` returns the bytes handed over, `net.recv` returns up to 64 KiB
as a string (`""` when the peer closed or the handle is bad), and
`net.close` returns `1`. Servers flip the shape: `net.listen(port)` binds
and listens, `net.accept(handle)` blocks until a client arrives and
returns its handle:

~~~kith
srv = net.listen(8080)
peer = net.accept(srv)
msg = net.recv(peer)
net.send(peer, "hi")
net.close(peer)
net.close(srv)
~~~

A web server answers in one call: `net.reply(client, text)` sends `text`
as a complete HTTP response (status `200 OK` with the right
`Content-Length`), closes the connection, and returns the bytes sent:

~~~kith
server = net.listen(8080)
while true {
    client = net.accept(server)
    net.reply(client, "hello from kith")
}
~~~

Handles live in a 64-slot table like process handles; closing frees the
slot.

When `net.listen` cannot open its port — another program already uses it,
or the system does not allow it — the program stops with exit code 1 and
says so on stderr:

~~~console
error: cannot listen on port 8080 (another program is using it, or it is not allowed)
~~~

## Process memory and modules

With `#process` active, Kith can open another process by image name or by
process ID and read or write its memory. Every call that targets another process
takes a handle as its first argument.

~~~kith
#process

func main() {
    proc = open("testgame.exe")
    if proc == 0 {
        output.line("process is not running")
        return 1
    }

    base = module(proc, "game.exe")
    value = read64(proc, base + 0x100)
    output.line("value: {value}")

    write64(proc, base + 0x100, value + 1)
    close(proc)
}
~~~

The example above is the complete program: `open` resolves the image name through
a toolhelp snapshot and opens the process with query, VM operation, read and write
access. `module` walks the target's module list with `K32EnumProcessModules` and
returns the base address of the named image, which is the value offsets are added
to. `read64` and `write64` transfer through `ReadProcessMemory` and
`WriteProcessMemory`. `close` releases the handle.

### Handles

`open` and `open_id` return a small integer handle index, not a raw operating
system handle. Index `0` means the call failed — for example because the image is
not running or because the access rights were denied. The compiler keeps the real
handle in an internal table, so a wrong index cannot reach an unrelated kernel
object, and `close` clears the slot so the index can be reused. At most 64 handles
can be open at once; `open` returns `0` when the table is full. A program that
does not close its handles releases them when it exits.

Ending a process takes the same handle. `open` requests terminate rights
alongside the memory rights, so `kill` works on anything the program could
open:

~~~kith
#process

proc = open("testgame.exe")
if proc != 0 {
    kill(proc)
    close(proc)
}
~~~

`kill(handle)` (or `process.kill(handle)`) returns `1` when the target was
signaled and `0` for a bad handle or a denied request. It only terminates —
closing the handle stays explicit, the same as after a read or write.

### Reading and writing values

| Call | Meaning |
|------|---------|
| `read(handle, address)` | width taken from the target's bitness; returns the value |
| `write(handle, address, value)` | width taken from the target's bitness; returns the value written, or 0 on failure |
| `read8(handle, address)` | one byte |
| `read16(handle, address)` | 16-bit integer |
| `read32(handle, address)` | 32-bit integer |
| `read64(handle, address)` | 64-bit integer |
| `read_float(handle, address)` | 32-bit IEEE-754 value, widened to a Kith float |
| `read_double(handle, address)` | 64-bit IEEE-754 value |
| `write8(handle, address, value)` | writes the low byte of the value |
| `write16(handle, address, value)` | writes the low 16 bits |
| `write32(handle, address, value)` | writes the low 32 bits |
| `write64(handle, address, value)` | writes the full 64-bit value |
| `write_float(handle, address, value)` | writes the value as a 32-bit float |
| `write_double(handle, address, value)` | writes the value as a 64-bit float |

Integer reads return zero when the transfer fails and floating-point reads return
`0.0`. Write calls return `1` when the whole value was transferred and `0` when it
was not. A failed transfer never terminates the program, so a probe into an
unmapped address is a normal `0` result.

### Automatic width

`read` and `write` take their access width from the target process instead of from
the call, which is what a script needs when the same code has to work against both
32- and 64-bit images:

~~~kith
#process

proc = open("ac_client.exe")
base = module(proc, "ac_client.exe")
localplayer = read(proc, base + 0x0017E0A8)
health = read(proc, localplayer + 0xEC)
output.line("health: {health}")
close(proc)
~~~

The bitness is resolved once, when `open` or `open_id` succeeds, with a single
`IsWow64Process` query, and cached next to the handle. Against a 32-bit target
`read` transfers four bytes and zero-extends the result; against a 64-bit target it
transfers eight. Because AssaultCube is a 32-bit image, its `LocalPlayer` pointer is
four bytes wide, so `read` returns the correct address where `read64` would have
folded the neighbouring bytes into it.

Use the explicit widths when the field you touch has a known size regardless of the
process: a health value is a 32-bit integer in a 32-bit game, and `read32` says that
more directly than `read` does.

Addresses are ordinary 64-bit integers. `memory.allocate` returns a pointer, and
pointer plus integer arithmetic stays a pointer, so
`read64(handle, memory.allocate(8))` and `read32(handle, base + 0x3c)` both work
without a cast.

### Blocks of memory

~~~kith
#process

func main() {
    proc = open("testgame.exe")
    base = module(proc, "testgame.exe")

    buffer = memory.allocate(64)
    copied = read_bytes(proc, base, buffer, 64)
    output.line("copied {copied} bytes")

    memory.write64(buffer, 0x41424344)
    write_bytes(proc, base + 0x200, buffer, 8)

    memory.free(buffer)
    close(proc)
}
~~~

`read_bytes(handle, address, buffer, bytes)` returns the number of bytes actually
transferred. `write_bytes(handle, address, buffer, bytes)` returns `1` or `0`. The
destination buffer for a read must be memory this program owns, such as an
allocation from `memory.allocate`; the compiler passes the address straight to the
operating system without any bounds check.

### Modules

| Call | Meaning |
|------|---------|
| `main_module(handle)` | base address of the first module, which is the main image |
| `module(handle, name)` | base address of the named module, or `0` |
| `module_size(handle, name)` | size of the module image in bytes, or `0` |

Module names are compared case-insensitively against the base file name,
so `"game.exe"` matches `GAME.EXE`. The enumeration is capped at 256 modules, and
a module that is not loaded yields `0` rather than an error.

### Discovery

~~~kith
#process

func main() {
    names = process.list()
    output.line("running: {names.length}")
    pid = process.id("testgame.exe")
    if pid != 0 {
        output.line("found: {pid}")
    }
}
~~~

`process.list()` returns every running image name as a string array, so a
program can discover targets instead of guessing them. `process.id(name)`
returns the matching process ID or `0`, which feeds straight into
`open_id`. Both compare case-insensitively like `open` does.

### The process. prefix

Every function above is also available with an explicit prefix, which makes a
program easier to scan when it mixes process calls with the rest of the standard
library:

~~~kith
#process

func main() {
    proc = process.open("testgame.exe")
    base = process.module(proc, "game.exe")
    value = process.read64(proc, base + 0x100)
    process.write64(proc, base + 0x100, value + 1)
    process.close(proc)
}
~~~

`process.open`, `process.open_id`, `process.close`, `process.kill`,
`process.module`, `process.module_size`, `process.main_module` and the typed
read/write names all
exist. The short forms are aliases for exactly the same functions.
A program function with the same name always wins: declaring `func read64(a, b)`
shadows the intrinsic for that program, which keeps existing code working when the
module is imported later.

### Process memory on Linux

The module uses normal Linux system calls and follows the system's
permission rules:

- Many systems set `kernel.yama.ptrace_scope` to `1`. A program can then
  access its own memory, programs it started itself, and programs that allow
  it. For any other program, `open` returns `0` unless Kith runs as root or
  with the `CAP_SYS_PTRACE` capability.
- `open` also returns `0` when only stopping the program would be allowed.
- Linux shortens program names to 15 characters, so Kith also compares the
  executable's file name and the start command. This finds long names, and
  usually Windows programs running in Wine or Proton.
- Use Linux module names, such as `"libc.so.6"`. A module's size runs from
  its first to its last mapping of the file.
- Before a write or `kill`, Kith checks that the handle still belongs to the
  same process. Reads skip this check.
- `read` and `write` take their width from the executable file. 32-bit
  Windows programs started by a 64-bit Wine count as 64-bit, so use
  `read32` and `write32` for them.
- Pattern search skips unreadable memory inside the region.

### Limits

The module is a thin layer over system calls, so the usual rules of remote
memory apply. Reading an address that is not mapped returns zero, but writing
into executable or read-only memory of a live process fails like it would for any
other caller. Processes that forbid the requested access, such as most protected
anti-cheat clients, refuse `open` outright and the handle comes back as `0`.

## Memory

### Automatic freeing

Kith frees text, lists, maps and structs for you. The compiler works out
where a value is needed for the last time and frees it when its variable
gets a new value or the function ends. There is no garbage collector, so
programs never pause for it:

~~~kith
func label(number) {
    name = string.upper("item {number}")
    return "<{name}>"
}

total = 0
for i = 0 to 1000000 {
    total += label(i).length
}
output.line("{total}")
~~~

This also works for data inside other data, such as lists of lists and
trees, and in `together` loops. An item that is replaced, removed or taken
out, as with `names[i] = x`, `pet.name = x`, `m[key] = x`, `m.remove(key)`
or `list.pop()`, is freed too, together with the text key of a removed map
entry:

~~~kith
names = ["a", "b", "c"]
seen = {}
for i = 0 to 1000000 {
    names[i % 3] = "item {i}"
    seen["visit {i}"] = i
    seen.remove("visit {i}")
}
~~~

When Kith is not sure that a value is no longer needed, it keeps the value
until the program ends. This includes:

- top-level variables that functions use;
- replaced, removed or taken items when the list, map or struct is not a
  local variable that owns all its items, or when another name may still
  refer to the old item;
- values that may be stored in more than one place.

Use `free` to release such a value as soon as you are done with it.

### Freeing a value yourself

When you know a value is no longer needed, `free` releases it right away
instead of waiting for Kith:

~~~kith
grid = load_level()
draw_level(grid)
free grid

names[3] = "temporary {count}"
free names[3]
pet = Pet("rex", ["tag"])
free pet.tags
~~~

`free` releases the value and everything inside it: rows of a grid, the text
in a list, the values of a map and the fields of a struct. A row or text that
appears in several places inside the value is released only once. After
`free name`, the variable is empty; after `free list[i]`, `free map[key]` or
`free pet.field`, that slot is empty. Freeing an empty value again does
nothing.

Other names that still refer to the freed value, or to something inside it,
must not be used afterwards. Kith leaves the value and its later contents to
you once you free it, so free them yourself when you are done.

`free` is rejected when:

- it is followed by nothing (K126), or `free` is used as a variable name (K126);
- the value is a number, a call or a list literal instead of a variable, a
  list item or a field, or it holds memory from `memory.allocate` (K270);
- the freed variable may be used again before it gets a new value (K271).

Inside a `together` loop, a round may free the values it made itself and its
own slot, such as `free results[i]`. Freeing a value that other rounds can
see is rejected (K262).

`memory.free(x)` still works for memory from `memory.allocate`. Memory from
`memory.alloc` is never freed automatically.

### Raw memory

~~~kith
buffer = memory.allocate(64)
memory.clear(buffer, 64)
memory.write(buffer + 0x8, 77)
value = memory.read(buffer + 0x8)

other = memory.allocate(64)
memory.copy(other, buffer, 64)
comparison = memory.compare(buffer, other, 64)

buffer = memory.resize(buffer, 128)
memory.protect(buffer, 8, read, write)

memory.free(other)
memory.free(buffer)
~~~

`memory.allocate(bytes)` allocates process-heap memory; `memory.alloc(bytes)` remains as a compatibility alias. `memory.resize(pointer, bytes)` resizes an allocation and returns its new pointer. `memory.read(address)` and `memory.write(address, value)` access 64-bit values; the explicit `read8`, `read64`, `write8`, and `write64` variants remain available. `memory.copy(destination, source, bytes)` copies bytes, `memory.clear(buffer, bytes)` sets bytes to zero, `memory.fill(buffer, bytes, value)` fills every byte with the low 8 bits of `value`, and `memory.compare(first, second, bytes)` returns -1, 0, or 1.

C strings in raw memory — the kind foreign APIs and games keep in structs — move through two helpers:

~~~kith
name = memory.read_string(player + 0x40)
output.line("name: {name}")

written = memory.write_string(buf, "Kith")
~~~

`memory.read_string(address)` copies bytes up to the first NUL (at most 64 KiB) into a fresh heap string; an unterminated region reads as `""`. `memory.write_string(address, text)` copies the text plus its terminator and returns the byte count without it. The destination needs room for the text plus one terminator byte.

`memory.protect(address, bytes, read)`, `memory.protect(address, bytes, execute)`, and `memory.protect(address, bytes, read, write)` change page permissions (`VirtualProtect` on Windows, `mprotect` on Linux). Other accepted mode names are `write` and `noaccess`. The function returns 1 on success and 0 on failure. Protection changes apply to whole memory pages, not just the exact byte range.

`memory.info(address)` reads the current page protection back, with the same numbers on Windows and Linux — `4` for ordinary read/write heap memory, `2` for read-only pages, `16` for executable code — or `0` when the address cannot be queried at all. It pairs with `protect` to check a change landed:

~~~kith
buf = memory.allocate(64)
before = memory.info(buf)
memory.protect(buf, 64, read)
after = memory.info(buf)
memory.protect(buf, 64, read, write)
memory.free(buf)
~~~

Restore writability before freeing or exiting: a heap page left read-only
faults when the runtime releases it, so the check-protect-restore-free order
above is the safe shape.

Pattern scanning finds bytes in another process without reading it home first:

~~~kith
#process

proc = open("testgame.exe")
base = module(proc, "testgame.exe")
hit = memory.find(proc, base, module_size(proc, "testgame.exe"), "48 8B ?? ?? 75")
if hit != 0 {
    output.line("signature at: {hit}")
}
close(proc)
~~~

`memory.find(handle, base, size, pattern)` reads the region once and returns
the address of the first match, or `0`. Bytes are hex pairs, spaces separate
them, and `?` or `??` matches any byte; anything else ends the pattern and
fails the call. Patterns hold at most 64 bytes and regions at most 256 MiB,
which covers whole game modules in one call.

Raw pointer operations are intentionally low level and unsafe. Use only valid addresses and allocations owned by the current process; invalid, freed, or incorrectly protected memory can crash or corrupt the program.
