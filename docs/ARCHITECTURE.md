# Kith compiler architecture

## Compilation pipeline

1. **Load sources** — read the entry `.kth` file and every `#use "file.kth"` it transitively requests, resolve paths relative to the importer, detect cycles, and merge into one `Program`.
2. **Lex** — produce tokens with file, line and column information per loaded source.
3. **Parse** — build an owned AST using a recursive-descent parser. Arithmetic precedence is handled separately from statements. Only the entry file may contain top-level statements or `main`. Convenience syntax is lowered here so the later phases and both backends never see it: `x op= v` becomes `x = x op v`, `match` becomes a temporary plus an `if`/`elif` chain, and `for x in a` becomes an index loop. A function inside a struct becomes an ordinary function named `Struct.method` with `self` as its first parameter, `value.method(...)` becomes a call that the analyzer resolves later, an enum becomes one program constant per member, and `{value:spec}` in a string becomes an internal `_kith.format` call.
4. **Resolve constants** — fold every program constant (top-level `fixed` with a literal-only value, and enum members, from any file) and substitute the literal at each use (`semantic/constants.cpp`). Default values of parameters and fields are checked to be constant here, and `Enum.name(value)` gets its function.
5. **Analyze** — collect function signatures and stack slots, infer expression/parameter/return types, validate built-in signatures, reject unknown names and check definite assignment across the merged program. A `Type` (`frontend/type.hpp`) describes a whole value: its kind, the struct name, and shared cells for map keys and for list items or map values. Values that may be the same list or map share their cells, so a type learned through one name or nested path holds for all of them (`semantic/type_rules.cpp`). Joining cells never builds a type that contains itself; only structs, which are referred to by name, can be recursive. Inference runs to a fixed point three times: from stored and passed values, then from how still-unknown values are used, then with whole numbers for the rest. During inference, `semantic/analyzer_calls.cpp` turns a method call into a call of `Struct.method`, `array.f` or `string.f` once the receiver's type is known, puts named and default arguments in place, finishes `for a, b in` loops for lists or maps, and replaces a `_kith.format` call with a call into the format runtime.
6. **Lower together loops** — `semantic/effects.cpp` summarizes every function (globals read and written, containers changed, values stored in containers, what its result and its contents may refer to, blocking built-ins) to a fixed point over the call graph. `semantic/together_plan.cpp` uses that to prove a loop safe or report why not, with `semantic/together_maps.cpp` recognizing the map updates that can be combined, and `semantic/together_lower.cpp` moves the loop body into a task function. The parser only sets a flag on an ordinary `for`, so every earlier check treats it as a normal loop.
7. **Free memory automatically** — `semantic/release_temporaries.cpp` gives every new text, list, map or struct that is used without a variable a hidden one. `semantic/release_plan.cpp` then finds which variables own their values, using liveness (`semantic/liveness.cpp`) and the same effect summaries, extended to text. A variable stops owning a value that may be stored elsewhere, unless that is its last use; then ownership moves to the new place. `semantic/release.cpp` inserts the frees where a variable is replaced and where a function returns, but only when no variable that is still needed can reach the value. If the analysis is unsure, the value is not freed. There is no reference counting and no garbage collector.
8. **Lower library calls** — `semantic/library.cpp` holds the list, format, number-parsing and text-builder runtimes, written in Kith and added before analysis when a program may use them. Just before freeing is planned, a loop that only appends to a local text variable gets a text builder instead, so the loop runs in linear time. After freeing is planned, `array.sort`, `array.find`, `array.insert` and the other list helpers become calls to it, and the parts of both runtimes that nothing calls are dropped.
9. **Lower maps** — `semantic/maps.cpp` holds the map runtime, written in Kith and added before analysis to programs that use maps. After the together checks, map operations become calls to it and the map type becomes a plain pointer. An update such as `m[k] = m.get(k, 0) + 1` or `m[k] += x` on a map of numbers, whose right side only does arithmetic, becomes one lookup that returns the address of the value, a read and a write. Whole-number keys take a direct probe loop instead of the general hash and compare helpers. Backends only add `_kith.bits`, `_kith.value` and `_kith.fail` for this step. A map keeps its own copy of each text key, except fixed text from the program itself.
10. **Optimize** — apply local constant folding before code generation.
11. **Emit** — produce x64 MASM instructions and small native helpers, or LLVM IR.
12. **Native code** — the default backend is Kith's own: it turns the emitted user code into machine code and writes the executable itself, with no assembler, compiler or linker involved (see *Native backend*). `--backend llvm` hands the whole program to clang instead, and `--backend masm` uses Microsoft's x64 assembler and linker. Without a runtime object, Linux falls back to LLVM and Windows to MASM.

The entry shim calls the compiled Kith main and exits with its result. Kith
source is never interpreted at runtime.

## Native backend

The runtime (text, lists, files, network, workers) is written once, as LLVM
IR inside the emitter. The build scripts compile it a single time with clang
into `kith-runtime-linux.o` or `kith-runtime-windows.obj`, next to the `kith`
binary. The parts of the runtime written in Kith (maps, list helpers,
formats, printing whole values, the text builder, number parsing and the
helpers of `free` and `together`) are compiled into the same object, so a
program that uses them only declares them and builds as fast as one that
does not. Building a program
then needs no outside tool at all:

1. `backend/native_parse.cpp` reads the IR that the emitter writes for the
   program's own functions (`EmitMode::Program`). Local variables whose
   address never escapes become registers.
2. `backend/native_inline.cpp` copies small functions (up to 20 instructions
   after cleanup, such as methods, getters and the helpers of the map
   runtime) into their callers, callees first. Recursive functions and
   functions with stack slots are left as calls.
3. `backend/native_optimize.cpp` folds constants and copies, removes dead and
   repeated work, writes results straight into variables, merges blocks,
   threads `&&`/`||` branches, turns small `if`/`else` blocks into
   conditional moves, uses known low bits (an even number divided by 2 is a
   shift), and turns `return f(a) + f(b)` recursion into a loop with an
   accumulator.
4. `backend/native_loops.cpp` finds loops with dominators, moves
   loop-invariant work and list-header loads before them, keeps struct fields
   in registers inside loops without calls, keeps decimal constants in
   registers, and checks the loop condition at the bottom.
5. `backend/native_codegen.cpp` lays out blocks (error paths last), computes
   liveness and allocates registers with linear scan: values that live across
   calls go into callee-saved registers, call arguments are placed directly
   into their argument registers, and compares fuse with branches, `test` and
   `cmov`. 64-bit division takes a 32-bit path when both numbers fit, and division by a constant becomes a multiplication by a fixed reciprocal and a shift.
6. `backend/native_x64.cpp` encodes the instructions. `backend/native_elf.cpp`
   (Linux) and `backend/native_pe.cpp` (Windows) link them with the runtime
   object: they keep only the runtime functions the program reaches, lay out
   the sections, apply the relocations and write the executable. Linux
   programs call the C library through `ld.so`; Windows programs import from
   `KERNEL32`, `WS2_32`, `SHELL32`, `USER32` and `GDI32` only when they use
   them. Code follows the System V calling convention on Linux and the
   Windows x64 convention on Windows, including the 32-byte shadow area,
   saved `xmm6`-`xmm15` and stack probes for frames of 4 KB or more.

`scripts/build.ps1` writes `kith-runtime-windows.obj` the same way with the
clang from Visual Studio or LLVM.

## Ownership and data structures

The parser owns its AST through std::unique_ptr nodes. Function declarations are move-only to prevent accidental deep copies of the tree. Source positions are attached at token/expression/statement boundaries so diagnostics can identify the relevant expression.

Local variables and parameters are assigned fixed stack slots before emission. Scratch slots are reserved for expression evaluation and nested loops, which avoids a heap-allocating operand stack in generated programs.

## Native ABI

Two backends, one runtime design.

`--backend masm` targets Windows x64:
- integer arguments use RCX, RDX, R8 and R9;
- floating-point arguments use XMM0 through XMM3 in the matching argument positions;
- 64-bit integer results use RAX and floating-point results use XMM0;
- each compiled function reserves stack space for locals, scratch slots and outgoing call shadow space.

`--backend llvm` emits IR and lets clang pick the ABI for the host, so the
same source builds on Linux with the System V ABI.

Runtime helpers follow one rule: the shared IR runtime only talks to a small
set of OS primitives, so the Windows build links kernel32/user32/gdi32 and
the Linux build supplies libc implementations of the same names (see
`LlvmEmitter::posixRuntime`). Everything above that seam — strings, arrays,
files, math, formatting — is one body of code used by both platforms.

Standard output goes through a 64 KiB buffer in both runtimes
(`kith_print` / `kith_out_flush`): line-buffered when stdout is a console
(`GetConsoleMode`, `isatty` on POSIX), block-buffered otherwise, and flushed
before stderr output, stdin reads, `sys.exec`, `sleep` and process exit.
Anything new that writes to stdout or ends the process must keep that rule.

On POSIX the entry point is a normal `main(argc, argv)`, so `sys.args` sees
the exact argument vector; Windows splits `GetCommandLineA` like the C
runtime does.

### Lists

A list is a pointer to a header that never moves: length, pointer to the
items, and room for items. A new list keeps its items right after the header,
in one allocation. When it needs more room, the items move to their own
block, and every name for the list still points to the same header. Room at
least doubles each time. LLVM IR marks header, item and struct-field accesses
with separate TBAA tags, so storing an item does not force a reload of the
items pointer.

### Workers

A lowered `together` loop stores its bounds and captured values in a frame
and calls `kith_together(task, frame)`, the only operation each backend adds
for it (`llvm_workers.cpp`, `masm_workers.cpp`). The result is a list with
one record of partial results per chunk. Ordinary generated code combines
the records in chunk order, which keeps lists ordered and ties stable.

Each chunk that changes a map gets its own empty map. Ordinary generated
code then goes through these maps in chunk order and reuses their stored
hashes. If two names may refer to the same list or map, the loop is
generated twice: a check at the start runs the plain copy when they do.

- The chunk count depends only on the number of rounds and the kind of
  loop (at most 256 chunks, or 4096 for waiting loops), never on the
  number of cores. Decimal sums and random numbers rely on that.
- Every chunk gets its own random seed, derived from the program's seed and
  the chunk number, on the parallel and the one-at-a-time path.
- Workers claim chunks from an atomic counter. The calling thread works too
  and only waits for workers that joined. The pool is kept between loops.
- With 256 chunks, the first one is timed on the calling thread; the rest
  is shared only if it would take longer than about 40 microseconds.
- All job state is written while holding `kith_pool_lock`, because an idle
  worker may wake at any time and read it.
- A worker's output is held per chunk and printed in chunk order.
  `kith_print`, `kith_print_err`, `kith_out_flush` and the random functions
  ask `kith_worker_context` whether they run on a worker. Runtime code that
  writes output or keeps shared state must do the same, or take
  `kith_shared_lock`.

### Practical constraints
- In LLVM IR helpers, every `alloca` must sit in the `entry` block: allocas in later blocks lower to dynamic stack allocation, which needs `__chkstk` — a symbol the freestanding Windows link line does not provide, so the build fails at link time.
- A `getelementptr` used as an operand must be its own instruction, not nested inside a `load`.
- MSVC limits one string literal to about 16 KB; split longer runtime text with `)LLVM" R"LLVM(`.
- Every MASM routine must keep the stack 16-byte aligned at each `call`: 8 bytes for the return address, 8 per `push`, plus the `sub rsp` amount must be a multiple of 16. Windows often tolerates a mistake until a system function uses aligned SSE instructions.
- In MASM, never pass an out-pointer into the callee's 32-byte shadow area (`[rsp]`–`[rsp+18h]` after the reserving `sub`): the callee owns that space and may clobber it. Route out-params through frame temps (`[rbp-x]`) or `[rsp+20h]` and above.
- Inline x87 assembly must carry the `inteldialect` keyword (clang parses inline asm as AT&T otherwise).
- The Windows prelude defines its own `memset`/`memcpy` (`nobuiltin`, plain loops) so optimizer-synthesized memory calls resolve locally instead of dragging in CRT objects that need more CRT symbols.
- With `#use process` active, the generated program also contains process helpers that wrap `OpenProcess`, `CreateToolhelp32Snapshot`, `K32EnumProcessModules`, `K32GetModuleBaseNameA`, `K32GetModuleInformation`, `ReadProcessMemory`, `WriteProcessMemory` and `CloseHandle`, plus a 64 slot handle table that maps integer handle indexes to native handles. On Linux, `semantic/linux_memory.cpp` supplies the same functions, written in Kith on top of `_kith.syscall` (x86-64 numbers). Its handle table stores a pidfd per process. `memory.info` reads `/proc/self/maps` through `mmap`, never the heap, because heap pages may be read-only at that moment.

## Performance approach

- Keep compiler startup and front-end passes allocation-light.
- Resolve local variables to stack slots instead of runtime maps.
- Home the hottest word-sized locals in callee-saved registers (`rbx`, `rsi`, `rdi`, `r12`-`r14`) picked by use count; `r15` is reserved as a call-safe spill slot for left operands that survive calls. Every saved register is pushed in the prologue and popped in the epilogue, so the design stays within the Win64 callee-saved contract and recursion stays correct.
- The frame reserves the 32-byte call shadow at its base, so calls with four or fewer arguments need no per-call `sub`/`add rsp`; only calls with stack-passed arguments adjust `rsp`.
- Call arguments go straight into their home registers when no later argument can clobber them (checked with the same predicate as the left-operand fast path); otherwise they stage through a temp slot as before.
- A `return f(...)` to a user function with four or fewer arguments skips the `call` entirely: arguments are set up as usual, the frame is torn down in place, and control jumps to the target. Tail recursion therefore runs in constant stack instead of overflowing it.
- `while`/`for`/`repeat` tops are 16-byte aligned for stable loop performance.
- Fold constant integer, float and logic expressions, plus no-op arithmetic identities (`x + 0`, `x * 1`), before emitting instructions.
- Emit direct arithmetic and control-flow instructions.
- Use the native assembler/linker and their code-layout/link optimizations.
- Keep the bootstrap compiler optimized with MSVC /O2.

These are design choices, not proof of world-leading speed. Proper comparisons need pinned compiler versions, equivalent optimization settings, a representative benchmark suite, correctness checks, warm-up where relevant and repeated measurements. Measure before claiming anything.
