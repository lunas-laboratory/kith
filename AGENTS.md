# Development rules for Kith

- Kith is its own language. Do not use an existing language parser, transpiler, interpreter or compiler frontend as its implementation base.
- Keep source readable and organized by compiler phase. Prefer descriptive names and small functions over compressed code.
- Preserve source locations through lexing, parsing and semantic analysis.
- Never call generated Kith code an interpreter or VM. Code generation targets native x64: Win64 assembly through MASM, or LLVM IR for both Windows and Linux.
- Run scripts/build.ps1 and tests/smoke.ps1 (Windows) or scripts/build.sh and tests/run.sh (Linux) after changes to compiler behavior.
- Any new syntax must have tests, a language reference update and a useful diagnostic for invalid input.
- Measure compile and runtime performance instead of claiming the language is universally fastest.
- Keep platform-specific ABI code isolated in the backend.
- Avoid unrelated project edits and never overwrite generated user artifacts outside D:\Kith.
- Always try to make it a normal progamming lanuage like c++ and think always about the user that he is trusted so there is no problem with riscy implementations and more (in c++ you can do anything also something illegal we dont block illegal thinks we just dont say what a user needs to do to do them like in c++).