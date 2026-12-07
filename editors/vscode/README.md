# Kith for VS Code

Syntax highlighting for `.kth` files: keywords, strings with interpolation
and format specs, numbers (decimal, hex, binary, and the `_ms`/`_s`/`_ns`
timer suffixes), comments (`.//` and nested `/* */`), enum members
(`Color.Red`), function calls, built-in modules and functions (`output.`,
`string.`, `math.`, `color`, ...), and bracket/comment editor behavior
including folding, auto-closing pairs and comment continuation.

## Try it without installing

1. Open this folder (`editors/vscode`) in VS Code.
2. Press F5 (Run Extension). A new VS Code window opens with the extension
   loaded.
3. Open any `.kth` file, such as one from `../../tests/cases/`.

## Install locally

```bash
cd editors/vscode
npx @vscode/vsce package
code --install-extension kith-lang-0.1.0.vsix
```

## What this is not

This is syntax highlighting only — regular-expression based, like every
TextMate grammar, so it can be wrong in genuinely ambiguous cases (for
example, the editor cannot always tell a struct name from a function name
by pattern alone). It has no diagnostics, completion, or go-to-definition;
that would need a language server. See `docs/ROADMAP.md`.
