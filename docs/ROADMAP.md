# Kith roadmap

## Near term

- Improve error recovery and keep every diagnostic tied to a real source position.

## Language

- Unsigned and sized integer types (`u8`, `i32`, ...) for packed data.
- Function values, so a list can be sorted or filtered by a function.
- Pointer types and a clearer memory model.
- Free more values automatically: items replaced through function parameters
  or inside maps of lists, and top-level variables used by functions.
- Packages and visibility on top of `#use "file.kth"`.
- `together` for `while` and C-style loops, and `break` in a `together` loop.
- `together` writes one more level deep, such as `cubes[y][x][z] = v`.
- Report every reason a `together` loop runs serially (small, nested, one
  core), not only shared data, and print the output of finished rounds before
  a crash inside a `together` loop.
- A parallel merge for the maps of a `together` loop.

## Backend

- Debug information (DWARF on Linux, PDB on Windows).

## Tooling

- Editor diagnostics through a language server.
- Formatter and release packaging.

## Performance

Measure compiler phases and generated code separately. No performance claim
counts until it is backed by a reproducible benchmark with pinned compiler
versions and equivalent optimization settings.

