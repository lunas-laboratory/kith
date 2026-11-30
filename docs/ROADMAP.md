# Kith roadmap

## Near term

- Define integer-division-by-zero and float edge-case semantics (overflow
  wraps and shift counts are masked; see the language reference).
- Improve error recovery and keep every diagnostic tied to a real source position.
- Add bounds-checked array access alongside the existing unchecked `a[i]`.
- Bring the `process` and `draw` modules to Linux (they are Windows-only today).

## Language

- Unsigned and sized integer types (`u8`, `i32`, ...) for packed data.
- Function values and methods on structs.
- Pointer types and a clearer memory model.
- Resizable arrays and slices on top of the current fixed-size heap arrays.
- Packages and visibility on top of `#use "file.kth"`.

## Backend

- A typed IR and basic blocks before any aggressive optimization.
- Liveness analysis and register allocation.
- Debug information (DWARF on Linux, PDB on Windows).

## Tooling

- Editor diagnostics through a language server.
- Formatter and release packaging.

## Performance

Measure compiler phases and generated code separately. No performance claim
counts until it is backed by a reproducible benchmark with pinned compiler
versions and equivalent optimization settings.

