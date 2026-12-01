import re

import kith


def load():
    content = (kith.ROOT / "tests" / "diagnostics.txt").read_text(encoding="utf-8")
    for block in re.split(r"^=== ", content, flags=re.M)[1:]:
        code, source = block.split("\n", 1)
        parts = re.split(r"^--- (\S+)\n", source.rstrip("\n") + "\n", flags=re.M)
        files = {"main.kth": parts[0]}
        for name, body in zip(parts[1::2], parts[2::2]):
            files[name] = body
        yield code.strip(), files


def main():
    checks = kith.Checks()
    for number, (code, files) in enumerate(load(), 1):
        folder = kith.workspace()
        for name, body in files.items():
            (folder / name).write_text(body, encoding="utf-8", newline="\n")
        result = kith.run([kith.COMPILER, "--check", folder / "main.kth"])
        output = kith.text(result.stderr)
        located = re.search(r"\(\d+,\d+\): error " + code + ":", output)
        checks.check(f"{code} (program {number})",
                     result.returncode == 1 and located and "help: " in output,
                     f"exit {result.returncode}\n{files['main.kth']}\n{output}")
        kith.remove(folder)
    checks.finish("error messages")


if __name__ == "__main__":
    main()
