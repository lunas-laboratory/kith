import random
import re
import sys

import kith

SAFE = [
    "s += {}", "s -= {}", "pr *= ({} | 1)", "bo |= {}", "bx ^= {}", "hi = math.max(hi, {})",
    "lo = math.min({}, lo)", "li = array.push(li, {})", "last = {}", "tmp = {}", "sl[i] = {}",
    "sl[i] += {}", "hf += helper({})", "s = {} + s", "sh[i + 2] = {}", "s += lookup.get({} & 7, 3)",
    "gr[i][({}) & 3] += 1", "gr[i][2] = {}", "gr[i] = array.push(gr[i], {})", "s += gr[i][1] * ({})",
]
UNSAFE = [
    "s += s", "last = last + {}", "sl[i + 1] = {}", "bump({})", "li = array.push(li, s)",
    "lookup.remove({} & 7)", "s += counts.get(3, 1)", "counts[{} & 7] = counts.get(1, 5) + 1",
    "touch(sl, {})", "other[i] = sl[i] + {}", "dup[i] = other[i + 1] + {}", "lookup[i] = {}",
    "gr[i + 1][0] = {}", "gr[0][1] = {}", "s += gr[i + 1][2] + {}",
]
MAPS = {
    "counts": ["counts[{} & 15] = counts.get({} & 15, 5) + i",
               "counts[{} & 15] = counts.get({} & 15, 5) - {}"],
    "highest": ["highest[{} & 15] = math.max(highest.get({} & 15, 5), {})"],
    "latest": ["latest[{} & 31] = {}", 'latest[{} % 9] = i'],
    "earliest": ["if !earliest.has({} & 15) {\n    earliest[{} & 15] = {}\n}"],
    "known": ["known[{} & 1] += {}"],
    "words": ['words["w{{} & 7}"] = words.get("w{{} & 7}", 0) + 1'],
    "ensured": ["if !ensured.has({} & 7) {\n    ensured[{} & 7] = 3\n}\n"
                "ensured[{} & 7] ^= {}"],
    "chosen": ["if chosen.has({} & 7) {\n    chosen[{} & 7] += i\n} else {\n"
               "    chosen[{} & 7] = i\n}"],
    "groups": ["if !groups.has({} & 7) {\n    groups[{} & 7] = []\n}\n"
               "array.push(groups[{} & 7], {})"],
    "filled": ["array.push(filled[{} & 1], {})", "filled[{} & 1] = array.push(filled[{} & 1], i)"],
}
REJECTED = {"K260", "K261", "K262", "K263"}

HEADER = """func helper(n) {
    t = 0
    for k = 0 to 5 {
        t += (n ^ k) % 7
    }
    return t
}

func bump(n) {
    global s
    s += n
}

func touch(l, n) {
    l[0] = n
}

s = 1
pr = 1
bo = 0
bx = 0
hi = -5
lo = 99999999
bg = 0
wh = -1
li = [7]
last = -3
tmp = -4
hf = 0
c = 9
base = 3
lookup = {1: 10, 2: 20, 5: 50}
counts = {3: 100}
highest = {2: 9}
latest = {4: 1}
earliest = {6: 2}
known = {0: 1, 1: 2}
words = {"w1": 1}
ensured = {1: 1}
chosen = {2: 2}
groups = {5: [1, 2]}
"""

FOOTER = """z = 0
for v in li {
    z = z * 31 + v
}
for v in sl {
    z = z * 31 + v
}
for v in sh {
    z = z * 31 + v
}
for v in rows {
    z = z * 31 + v
}
for row in gr {
    for v in row {
        z = z * 31 + v
    }
}
for v in other {
    z = z * 31 + v
}
for numbers in [counts, highest, latest, earliest, known, ensured, chosen] {
    for key in numbers {
        z = z * 31 + key * 7 + numbers[key]
    }
}
for key in groups {
    for v in groups[key] {
        z = z * 31 + key * 7 + v
    }
}
for key in filled {
    for v in filled[key] {
        z = z * 31 + key * 7 + v
    }
}
for word in words {
    z = z * 31 + string.hash(word) + words[word]
}
output.line("{s} {pr} {bo} {bx} {hi} {lo} {bg} {wh} {last} {tmp} {hf} {c} {li.length} {z}")
"""


class Generator:
    def __init__(self, seed):
        self.choose = random.Random(seed)

    def value(self, names, depth=0):
        if depth > 2 or self.choose.random() < 0.4:
            return self.choose.choice(names + [str(self.choose.randint(0, 20))])
        left = self.value(names, depth + 1)
        right = self.value(names, depth + 1)
        return f"({left} {self.choose.choice('+-*^&|')} {right})"

    def statement(self, names, indent, depth=0):
        pad = "    " * indent
        kind = self.choose.random()
        if depth < 2 and kind < 0.16:
            body = self.statement(names, indent + 1, depth + 1)
            return f"{pad}if {self.value(names)} % 3 == 1 {{\n{body}\n{pad}}}"
        if depth < 2 and kind < 0.24:
            score = self.value(names)
            return (f"{pad}if {score} > bg {{\n{pad}    wh = i\n"
                    f"{pad}    bg = {score}\n{pad}}}")
        if depth < 2 and kind < 0.32:
            body = self.statement(names + ["c"], indent + 1, depth + 1)
            return f"{pad}for c = 0 to 4 {{\n{body}\n{pad}}}"
        if kind < 0.34:
            return f'{pad}output.line("i {{i}} {{{self.value(names)}}}")'
        if kind < 0.36:
            return f"{pad}if i % 7 == 3 {{\n{pad}    continue\n{pad}}}"
        if kind < 0.5:
            return self.map_statement(names, pad)
        forms = UNSAFE if self.choose.random() < 0.1 else SAFE
        if "c" in names and self.choose.random() < 0.3:
            forms = ["rows[i * 4 + c] = {}"]
        return pad + self.choose.choice(forms).replace("{}", self.value(names))

    def map_statement(self, names, pad):
        name = self.choose.choice(list(MAPS))
        form = self.choose.choice(MAPS[name])
        key = self.value(names)
        value = self.value(names)
        for mask in ("& 15", "& 31", "& 7", "& 1", "% 9"):
            form = form.replace("{} " + mask, f"({key}) {mask}")
        lines = form.replace("{}", value).split("\n")
        return "\n".join(pad + line for line in lines)

    def program(self):
        rounds = self.choose.choice([1, 7, 60, 300, 1500])
        body = "\n".join(self.statement(["i", "base", "inp[i]"], 1)
                         for _ in range(self.choose.randint(1, 6)))
        lists = (f"inp = array({rounds} + 1)\nfor q = 0 to {rounds} {{\n"
                 f"    inp[q] = (q * 7919) % 101\n}}\nsl = array({rounds} + 4)\n"
                 f"sh = array({rounds} + 4)\nrows = array({rounds} * 4 + 4)\n"
                 f"other = array({rounds} + 4, 2)\ndup = other\nbump(0)\ntouch(sl, 0)\n"
                 f"gr = array({rounds} + 4, [])\nfor q = 0 to {rounds} + 4 {{\n"
                 f"    gr[q] = array(4, q)\n}}\n")
        if self.choose.random() < 0.25:
            lists += "gr[1] = gr[0]\n"
        first = "[1]"
        second = "[2]"
        if self.choose.random() < 0.4:
            lists += "joined = [4]\n"
            first = second = "joined"
            body += "\n    array.push(filled[i & 1], i)"
        lists += f"filled = {{0: {first}, 1: {second}}}\n"
        return f"{HEADER}{lists}for i = 0 to {rounds} together {{\n{body}\n}}\n{FOOTER}"


def main():
    first = int(sys.argv[1])
    count = int(sys.argv[2])
    checks = kith.Checks()
    folder = kith.workspace()
    accepted = 0
    for seed in range(first, first + count):
        source = Generator(seed).program()
        path = folder / "parallel.kth"
        path.write_text(source, encoding="utf-8", newline="\n")
        parallel, built = kith.build(path, folder / "parallel")
        if built.returncode != 0:
            codes = set(re.findall(r"error (K\d+)", kith.text(built.stderr)))
            checks.check(f"together seed {seed} rejected", codes and codes <= REJECTED,
                         f"{source}\n{kith.text(built.stdout + built.stderr)}")
            continue
        accepted += 1
        path = folder / "single.kth"
        path.write_text(source.replace(" together {", " {"), encoding="utf-8", newline="\n")
        single, built = kith.build(path, folder / "single")
        expected = kith.run([single])
        same = built.returncode == 0 and expected.returncode == 0
        for _ in range(4):
            result = kith.run([parallel])
            same = same and result.returncode == 0 and result.stdout == expected.stdout
        checks.check(f"together seed {seed}", same, source)
    kith.remove(folder)
    checks.check("most programs are accepted", accepted * 2 > count, f"{accepted} of {count}")
    checks.finish(f"random together programs ({accepted} of {count} accepted)")


if __name__ == "__main__":
    main()
