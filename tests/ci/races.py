import re
import sys

import kith


def main():
    runs = int(sys.argv[1])
    checks = kith.Checks()
    sources = [kith.ROOT / "tests" / "ci" / "races.kth",
               kith.ROOT / "tests" / "cases" / "together.kth",
               kith.ROOT / "tests" / "cases" / "nested.kth"]
    for source in sources:
        folder = kith.workspace()
        program, built = kith.build(source, folder / "program", "--emit-ir")
        if built.returncode != 0:
            print(kith.text(built.stdout + built.stderr))
            sys.exit(1)
        ir = program.with_suffix(".ll")
        code, count = re.subn(r"^(define [^\n]*) \{$", r"\1 sanitize_thread {",
                              ir.read_text(encoding="utf-8"), flags=re.M)
        ir.write_text(code, encoding="utf-8")
        checked = folder / "checked"
        compiled = kith.run(["clang", "-Wno-override-module", "-x", "ir", "-O1",
                             "-fsanitize=thread", ir, "-o", checked, "-lm", "-pthread"],
                            timeout=180)
        checks.check(f"{source.name} builds with the race detector",
                     count > 5 and compiled.returncode == 0, kith.text(compiled.stderr))
        if compiled.returncode != 0:
            continue
        outputs = set()
        for number in range(1, runs + 1):
            (folder / "races.log").unlink(missing_ok=True)
            result = kith.run(["setarch", "-R", checked], cwd=folder, timeout=180)
            outputs.add(result.stdout)
            errors = kith.text(result.stderr)
            checks.check(f"{source.name} run {number}",
                         result.returncode == 0 and "ThreadSanitizer" not in errors,
                         f"exit {result.returncode}\n{errors[:3000]}")
        checks.check(f"{source.name} prints the same every time", len(outputs) == 1,
                     f"{len(outputs)} different outputs")
        kith.remove(folder)
    checks.finish("race detector")


if __name__ == "__main__":
    main()
