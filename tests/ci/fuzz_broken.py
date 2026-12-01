import random
import re
import subprocess
import sys

import kith

SECONDS = 10
MEMORY = 1 << 30
PIECE = re.compile(r"\w+|\s+|[^\w\s]")
EXTRA = ["{", "}", "(", ")", "[", "]", "\"", ",", ":", ".", "=", "{}", "struct", "func", "for",
         "in", "if", "else", "match", "together", "return", "global", "\n", "/*", "0x", "1.5"]


def limit_memory():
    import resource
    resource.setrlimit(resource.RLIMIT_AS, (MEMORY, MEMORY))


def damage(source, choose):
    pieces = PIECE.findall(source)
    start = choose.randrange(len(pieces))
    if choose.random() < 0.5:
        pieces = pieces[start:start + choose.randint(20, 400)]
    for _ in range(choose.randint(1, 4)):
        if not pieces:
            break
        at = choose.randrange(len(pieces))
        action = choose.randrange(4)
        if action == 0:
            del pieces[at:at + choose.choice([1, 1, 3, 15])]
        elif action == 1:
            pieces.insert(at, choose.choice(EXTRA))
        elif action == 2:
            other = choose.randrange(len(pieces))
            pieces[at], pieces[other] = pieces[other], pieces[at]
        else:
            pieces = pieces[:at]
    return "".join(pieces)


def main():
    first = int(sys.argv[1])
    count = int(sys.argv[2])
    checks = kith.Checks()
    folder = kith.workspace()
    sources = [path.read_text(encoding="utf-8")
               for path in sorted((kith.ROOT / "tests" / "cases").glob("*.kth"))]
    options = {} if kith.WINDOWS else {"preexec_fn": limit_memory}
    for seed in range(first, first + count):
        choose = random.Random(seed)
        source = damage(choose.choice(sources), choose)
        path = folder / "broken.kth"
        path.write_text(source, encoding="utf-8", newline="\n")
        try:
            result = kith.run([kith.COMPILER, "--check", path], timeout=SECONDS, **options)
            problem = "" if result.returncode in (0, 1) else f"exit code {result.returncode}"
        except subprocess.TimeoutExpired:
            problem = f"still running after {SECONDS} seconds"
        checks.check(f"broken seed {seed}", not problem, f"{problem}\n{source}")
    kith.remove(folder)
    checks.finish("damaged programs")


if __name__ == "__main__":
    main()
