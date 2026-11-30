# Kith compiler architecture

## Compilation pipeline

1. **Load sources** — read the entry `.kth` file and every `#use "file.kth"` it transitively requests, resolve paths relative to the importer, detect cycles, and merge into one `Program`.
2. **Lex** — produce tokens with file, line and column information per loaded source.
3. **Parse** — build an owned AST using a recursive-descent parser. Arithmetic precedence is handled separately from statements. Only the entry file may contain top-level statements or `main`. Convenience syntax is lowered here so the later phases and both backends never see it: `x op= v` becomes `x = x op v`, `match` becomes a temporary plus an `if`/`elif` chain, and `for x in a` becomes an index loop.
4. **Resolve constants** — fold every program constant (top-level `fixed` with a literal-only value, from any file) and substitute the literal at each use (`semantic/constants.cpp`).
5. **Analyze** — collect function signatures and stack slots, infer expression/parameter/return types, validate built-in signatures, reject unknown names and check definite assignment across the merged program.
6. **Optimize** — apply local constant folding before code generation.
7. **Emit** — produce x64 MASM instructions and small native helpers, or LLVM IR.
8. **Assemble/link** — the Windows path invokes Microsoft's x64 assembler and linker; the Linux path hands LLVM IR to clang and links against libc.

The entry shim calls the compiled Kith main and exits with its result. Kith
source is never interpreted at runtime.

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

Practical constraints worth remembering:
- In LLVM IR helpers, every `alloca` must sit in the `entry` block: allocas in later blocks lower to dynamic stack allocation, which needs `__chkstk` — a symbol the freestanding Windows link line does not provide, so the build fails at link time.
- A `getelementptr` used as an operand must be its own instruction, not nested inside a `load`.
- In MASM, never pass an out-pointer into the callee's 32-byte shadow area (`[rsp]`–`[rsp+18h]` after the reserving `sub`): the callee owns that space and may clobber it. Route out-params through frame temps (`[rbp-x]`) or `[rsp+20h]` and above.
- Inline x87 assembly must carry the `inteldialect` keyword (clang parses inline asm as AT&T otherwise).
- The Windows prelude defines its own `memset`/`memcpy` (`nobuiltin`, plain loops) so optimizer-synthesized memory calls resolve locally instead of dragging in CRT objects that need more CRT symbols.
- With `#use process` active, the generated program also contains process helpers that wrap `OpenProcess`, `CreateToolhelp32Snapshot`, `K32EnumProcessModules`, `K32GetModuleBaseNameA`, `K32GetModuleInformation`, `ReadProcessMemory`, `WriteProcessMemory` and `CloseHandle`, plus a 64 slot handle table that maps integer handle indexes to native handles. These helpers are Windows-only.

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
