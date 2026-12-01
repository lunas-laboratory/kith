import re

import kith

CODE = {".cpp", ".hpp", ".c"}
SCRIPTS = {".sh", ".ps1", ".py", ".yml"}
PRIVATE = ["AGENTS.md", "examples/backend.kth", "backend", "kith"]
RAW = re.compile(r'R"([A-Z]*)\((.*?)\)\1"', re.S)
LITERAL_LIMIT = 15500


def tracked():
    result = kith.run(["git", "ls-files"], cwd=kith.ROOT)
    return kith.text(result.stdout).split("\n")[:-1]


def without_strings(code):
    code = re.sub(r'"(?:\\.|[^"\\\n])*"', '""', code)
    return re.sub(r"'(?:\\.|[^'\\\n])'", "''", code)


def comment_lines(path, content):
    if path.suffix in CODE:
        for kind, body in RAW.findall(content):
            if kind in ("LLVM", "ASM"):
                for line in re.sub(r'"[^"\n]*"', '""', body).split("\n"):
                    if ";" in line:
                        yield line
            if kind == "KITH":
                yield from marked(body)
        yield from marked(RAW.sub('""', content))
    elif path.suffix == ".kth":
        yield from marked(content)
    elif path.suffix in SCRIPTS:
        for number, line in enumerate(content.split("\n")):
            if line.lstrip().startswith("#") and not (number == 0 and line.startswith("#!")):
                yield line


def marked(code):
    for line in without_strings(code).split("\n"):
        if "//" in line or "/*" in line:
            yield line


def sources(script, separator):
    content = (kith.ROOT / "scripts" / script).read_text(encoding="utf-8")
    return {name.replace(separator, "/")
            for name in re.findall(r"src[\\/][\w\\/]+\.cpp", content)}


def main():
    checks = kith.Checks()
    files = tracked()
    checks.check("git lists files", len(files) > 20)
    for name in files:
        path = kith.ROOT / name
        if path.suffix not in CODE | SCRIPTS | {".kth"} or not path.exists():
            continue
        content = path.read_text(encoding="utf-8")
        found = list(comment_lines(path, content))
        checks.check(f"{name} contains comments", not found, "\n".join(found[:5]))
        if path.suffix == ".cpp":
            largest = max((len(body.encode()) for _, body in RAW.findall(content)), default=0)
            checks.check(f"{name} has a text block too large for MSVC",
                         largest <= LITERAL_LIMIT, f"{largest} bytes")
    for name in PRIVATE:
        checks.check(f"{name} must not be in the repository", name not in files)
    for name in files:
        junk = "__pycache__" in name or name.startswith("build/") or \
            name.endswith((".pyc", ".o", ".obj", ".exe", ".log", ".kithmeta"))
        checks.check(f"{name} is a generated file", not junk)
    on_disk = {path.relative_to(kith.ROOT).as_posix()
               for path in (kith.ROOT / "src").rglob("*.cpp")}
    for script, separator in (("build.sh", "/"), ("build.ps1", "\\")):
        listed = sources(script, separator)
        checks.check(f"{script} does not list every source file", listed == on_disk,
                     f"different: {sorted(listed ^ on_disk)}")
    checks.finish("source rules")


if __name__ == "__main__":
    main()
