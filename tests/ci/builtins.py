import re
import sys

import kith

PROGRAMS = kith.ROOT / "tests" / "builtins"
ARGUMENTS = {"system": ["hello world", "no_such_program_kith"]}
INPUT = {"system": b"Ada\r\ntwo words\n"}
EXIT = {"system": 21}


def main():
    checks = kith.Checks()
    for source in sorted(PROGRAMS.glob("*.kth")):
        name = source.stem
        folder = kith.workspace()
        program, built = kith.build(source, folder / name)
        if name == "draw" and not kith.WINDOWS:
            checks.check("draw is rejected outside Windows", built.returncode != 0 and
                         "only available on Windows" in kith.text(built.stderr))
            kith.remove(folder)
            continue
        if built.returncode != 0:
            checks.check(name, False, kith.text(built.stdout + built.stderr))
            kith.remove(folder)
            continue
        result = kith.run([program, *ARGUMENTS.get(name, [])], cwd=folder,
                          input=INPUT.get(name, b""))
        output = kith.text(result.stdout)
        if name == "system":
            checks.check("system timer", re.search(r"Laufzeit: \d+\.\d\d s\n$", output), output)
            output = re.sub(r"Laufzeit: .*\n$", "", output)
            checks.check("system stderr", "to stderr\n" in kith.text(result.stderr))
        expected = source.with_suffix(".out").read_text(encoding="utf-8")
        wanted = expected.splitlines()
        lines = output.splitlines()
        for number in range(max(len(wanted), len(lines))):
            want = wanted[number] if number < len(wanted) else "(nothing)"
            got = lines[number] if number < len(lines) else "(nothing)"
            checks.check(f"{name} line {number + 1}", want == got, f"  want {want}\n  got  {got}")
        checks.check(f"{name} exit code", result.returncode == EXIT.get(name, 0),
                     f"exit {result.returncode}")
        kith.remove(folder)
    checks.finish("built-in functions")


if __name__ == "__main__":
    sys.exit(main())
