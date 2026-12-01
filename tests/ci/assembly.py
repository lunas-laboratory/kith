import re
import sys
from pathlib import Path

import kith

SAVED = {
    "rbx": "rbx ebx bx bl bh", "rbp": "rbp ebp bp bpl", "rsi": "rsi esi si sil",
    "rdi": "rdi edi di dil", "r12": "r12 r12d r12w r12b", "r13": "r13 r13d r13w r13b",
    "r14": "r14 r14d r14w r14b", "r15": "r15 r15d r15w r15b",
}
OWNER = {name: full for full, names in SAVED.items() for name in names.split()}
READ_ONLY = {"cmp", "test", "push", "call", "jmp", "mul", "div", "idiv", "ucomisd", "comisd"}
STRING = {"movsb": ("rsi", "rdi"), "movsq": ("rsi", "rdi"), "stosb": ("rdi",), "stosq": ("rdi",)}


def number(value):
    return int(value[:-1], 16) if value.endswith("h") else int(value)


def routines(code):
    for found in re.finditer(r"^(\w+) PROC\n(.*?)^\1 ENDP", code, re.S | re.M):
        yield found.group(1), [line.strip() for line in found.group(2).split("\n") if line.strip()]


def written(line):
    parts = line.replace(",", " ").split()
    operation = parts[0]
    if operation in ("rep", "lock"):
        operation = parts[1]
        parts = parts[1:]
    if operation in STRING:
        return set(STRING[operation])
    if operation in READ_ONLY or operation.startswith("j") or len(parts) < 2:
        return set()
    targets = {OWNER[parts[1]]} if parts[1] in OWNER else set()
    if operation in ("xchg", "xadd") and parts[-1] in OWNER:
        targets.add(OWNER[parts[-1]])
    return targets


def inspect(name, lines):
    problems = []
    pushed = set()
    for line in lines:
        if line.startswith("push "):
            pushed.add(line.split()[1])
    never_returns = not any(line == "ret" for line in lines)
    for line in lines:
        if line.startswith("pop "):
            continue
        for register in written(line) - pushed:
            if not never_returns and name not in ("kith_start", "kith_init_args"):
                problems.append(f"{name} changes {register} without saving it: {line}")
                pushed.add(register)

    depth = 8
    prologue = None
    frame = None
    for line in lines:
        setup = line.startswith(("push ", "sub rsp")) or line == "mov rbp, rsp"
        change = re.match(r"(sub|add) rsp, (\w+)$", line)
        if line.startswith("push "):
            depth += 8
        elif line.startswith("pop "):
            depth -= 8
        elif change:
            depth += number(change.group(2)) * (1 if change.group(1) == "sub" else -1)
        elif line == "mov rbp, rsp":
            frame = depth
        elif line == "mov rsp, rbp" and frame is not None:
            depth = frame
        elif line.startswith("call ") and depth % 16:
            problems.append(f"{name} calls with a misaligned stack: {line}")
        if setup:
            prologue = depth if prologue is None or depth > prologue else prologue
        if line == "ret" or line.startswith("jmp kith_fn_"):
            depth = prologue or 8
    return problems


def main():
    checks = kith.Checks()
    total = 0
    for path in sys.argv[1:]:
        for name, lines in routines(Path(path).read_text(encoding="utf-8", errors="replace")):
            total += 1
            problems = inspect(name, lines)
            checks.check(f"{Path(path).name}: {name}", not problems, "\n".join(problems[:3]))
    checks.check("assembly found", total > 0)
    checks.finish("assembly routines")


if __name__ == "__main__":
    main()
