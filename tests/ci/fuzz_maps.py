import random
import sys

import kith


def generate(seed):
    choose = random.Random(seed)
    use_text = seed % 2 == 1
    span = choose.choice([5, 40, 700])
    lines = ["m = {}", "t = 0"]
    expected = {}
    total = 0
    for _ in range(choose.choice([50, 300])):
        number = choose.randrange(span) * choose.choice([1, 16, 1024])
        key = f"k{number}" if use_text else number
        written = f'"{key}"' if use_text else str(key)
        action = choose.random()
        if action < 0.5:
            value = choose.randrange(1000)
            expected[key] = value
            lines.append(f"m[{written}] = {value}")
        elif action < 0.85:
            removed = 1 if expected.pop(key, None) is not None else 0
            total = (total * 3 + removed) & 0xFFFFFF
            lines.append(f"t = (t * 3 + m.remove({written})) & 0xFFFFFF")
        else:
            total = (total * 5 + expected.get(key, 7)) & 0xFFFFFF
            lines.append(f"t = (t * 5 + m.get({written}, 7)) & 0xFFFFFF")
    lines += ["for k in m {", '    output.write("{k}={m[k]} ")', "}",
              'output.line("{m.length} {t}")', ""]
    wanted = "".join(f"{key}={value} " for key, value in expected.items())
    return "\n".join(lines), f"{wanted}{len(expected)} {total}\n"


def main():
    first = int(sys.argv[1])
    count = int(sys.argv[2])
    checks = kith.Checks()
    folder = kith.workspace()
    for seed in range(first, first + count):
        source, wanted = generate(seed)
        path = folder / "program.kth"
        path.write_text(source, encoding="utf-8", newline="\n")
        program, built = kith.build(path, folder / "program")
        if built.returncode != 0:
            checks.check(f"map seed {seed}", False, kith.text(built.stdout + built.stderr))
            continue
        got = kith.text(kith.run([program]).stdout)
        checks.check(f"map seed {seed}", got == wanted, f"{source}\nwant {wanted}got  {got}")
    kith.remove(folder)
    checks.finish("random map programs")


if __name__ == "__main__":
    main()
