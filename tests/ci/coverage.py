import re

import kith

NAMESPACES = ("array compiler time process sys net output memory file env rand input "
              "string math os map draw proj").split()
BARE = ["array", "int", "float", "sleep", "read", "write", "color"]


def read(pattern):
    return "\n".join(path.read_text(encoding="utf-8")
                     for path in sorted(kith.ROOT.glob(pattern)))


def builtins():
    analyzer = read("src/semantic/analyzer.cpp")
    table = read("src/core/builtins.hpp")
    names = set(BARE)
    names |= set(re.findall(r'"((?:' + "|".join(NAMESPACES) + r')\.[a-z_0-9]+)"',
                            analyzer + table))
    names |= {"process." + name for name in re.findall(r'shortName == "([a-z_0-9]+)"', table)}
    return names


def is_called(name, programs):
    forms = [r"(?<![\w.])" + re.escape(name) + r"\("]
    if name.startswith("process."):
        forms.append(r"(?<![\w.])" + name[8:] + r"\(")
    if name.startswith("map."):
        forms.append(r"\w\." + name[4:] + r"\(")
    return any(re.search(form, programs) for form in forms)


def main():
    checks = kith.Checks()
    programs = read("tests/cases/*.kth") + read("tests/builtins/*.kth") + read("tests/ci/*.kth")
    for name in sorted(builtins()):
        checks.check(f"built-in {name} has no test", is_called(name, programs))
    tested = set(re.findall(r"^=== (K\d+)", read("tests/diagnostics.txt"), re.M))
    for code in sorted(set(re.findall(r'"(K\d{3})"', read("src/**/*.cpp")))):
        checks.check(f"error {code} has no test", code in tested)
    linux = read("tests/run.sh")
    windows = read("tests/smoke.ps1")
    for path in sorted((kith.ROOT / "tests" / "cases").glob("*.kth")):
        imported = f'"./{path.name}"' in programs
        checks.check(f"{path.name} does not run on Linux",
                     imported or f"run_case {path.stem} " in linux)
        checks.check(f"{path.name} does not run on Windows",
                     imported or f'Invoke-KithCase "{path.stem}"' in windows)
    for path in sorted((kith.ROOT / "tests" / "builtins").glob("*.kth")):
        checks.check(f"{path.name} has no expected output", path.with_suffix(".out").exists())
    checks.finish("coverage")


if __name__ == "__main__":
    main()
