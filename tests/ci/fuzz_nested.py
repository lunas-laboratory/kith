import random
import sys

import kith


def trimmed_decimal(value):
    text = f"{value:.9f}"
    whole, point, fraction = text.partition(".")
    fraction = fraction.rstrip("0") or "0"
    return f"{whole}.{fraction}"

LARGEST = 1500


class Kind:
    count = 0

    def __init__(self, name, **parts):
        Kind.count += 1
        self.id = Kind.count
        self.name = name
        self.item = parts.get("item")
        self.text_keys = parts.get("text_keys", False)
        self.fields = parts.get("fields", [])
        self.decimals = False


class Record:
    def __init__(self, values):
        self.values = values


class Generator:
    def __init__(self, seed):
        Kind.count = 0
        self.choose = random.Random(seed)
        self.kinds = []
        self.names = {}
        self.lines = []

    def make_kind(self, depth):
        if depth == 0 or self.choose.random() < 0.15:
            return Kind(self.choose.choice(["int", "text", "decimal"]))
        name = self.choose.choice(["list", "list", "map", "struct"])
        if name == "struct":
            kind = Kind(name, fields=[self.make_kind(depth - 1)
                                      for _ in range(self.choose.randint(1, 3))])
        else:
            kind = Kind(name, item=self.make_kind(depth - 1),
                        text_keys=self.choose.random() < 0.5)
        self.kinds.append(kind)
        return kind

    def key(self, kind):
        number = self.choose.randrange(6)
        return (f'"k{number}"', f"k{number}") if kind.text_keys else (str(number), number)

    def value(self, kind, least=0):
        if kind.name == "int":
            number = self.choose.randrange(100)
            return str(number), number
        if kind.name == "text":
            word = self.choose.choice(["red", "green", "blue"])
            return f'"{word}"', word
        if kind.name == "decimal":
            if self.choose.random() < 0.3:
                number = self.choose.randrange(9)
                return str(number), number
            kind.decimals = True
            number = self.choose.randrange(40) / 4
            return f"{number:.2f}", number
        if kind.name == "struct":
            parts = [self.value(field, least) for field in kind.fields]
            return (f"S{kind.id}({', '.join(source for source, _ in parts)})",
                    Record([value for _, value in parts]))
        count = self.choose.randint(least, 3)
        if kind.name == "list":
            parts = [self.value(kind.item, least) for _ in range(count)]
            return f"[{', '.join(source for source, _ in parts)}]", [value for _, value in parts]
        result = {}
        written = []
        for key_source, key in dict.fromkeys(self.key(kind) for _ in range(count)):
            source, result[key] = self.value(kind.item, least)
            written.append(f"{key_source}: {source}")
        return "{" + ", ".join(written) + "}", result

    def children(self, source, kind, value):
        if kind.name == "list":
            return [(f"{source}[{index}]", kind.item, value, index)
                    for index in range(len(value))]
        if kind.name == "map":
            return [(f'{source}["{key}"]' if kind.text_keys else f"{source}[{key}]",
                     kind.item, value, key) for key in value]
        if kind.name == "struct":
            return [(f"{source}.f{kind.id}_{index}", field, value.values, index)
                    for index, field in enumerate(kind.fields)]
        return []

    def place(self):
        name = self.choose.choice(list(self.names))
        source, kind, owner, key = name, self.names[name][0], self.names, name
        value = self.names[name][1]
        while True:
            options = self.children(source, kind, value)
            if not options or self.choose.random() < 0.3:
                return source, kind, owner, key, value
            source, kind, owner, key = self.choose.choice(options)
            value = owner[key]

    def same_kind(self, wanted):
        for _ in range(10):
            source, kind, _, _, value = self.place()
            if kind is wanted:
                return source, value
        return self.value(wanted)

    def store(self, owner, key, kind, value):
        owner[key] = (kind, value) if owner is self.names else value

    def change(self):
        source, kind, owner, key, value = self.place()
        action = self.choose.random()
        if kind.name in ("list", "map") and action < 0.7:
            self.change_contents(source, kind, value)
        elif action < 0.85:
            new_source, new_value = self.same_kind(kind)
            self.lines.append(f"{source} = {new_source}")
            self.store(owner, key, kind, new_value)
        elif len(self.names) < 8 and kind.name in ("list", "map", "struct"):
            name = f"v{len(self.names)}"
            self.lines.append(f"{name} = {source}")
            self.names[name] = (kind, value)
        elif kind.name == "int":
            self.lines.append(f"{source} += 3")
            self.store(owner, key, kind, value + 3)

    def change_contents(self, source, kind, value):
        action = self.choose.random()
        adds = action < (0.7 if kind.name == "map" else 0.75)
        item_source, item = self.same_kind(kind.item) if adds else ("", None)
        if kind.name == "map":
            key_source, key = self.key(kind)
            if adds:
                self.lines.append(f"{source}[{key_source}] = {item_source}")
                value[key] = item
            else:
                self.lines.append(f"{source}.remove({key_source})")
                value.pop(key, None)
        elif action < 0.3:
            self.lines.append(f"array.push({source}, {item_source})")
            value.append(item)
        elif action < 0.6:
            self.lines.append(f"grow{kind.id}({source}, {item_source})")
            value.append(item)
        elif adds:
            self.lines.append(f"{source} = array.push({source}, {item_source})")
            value.append(item)
        elif action < 0.85:
            other_source, other = self.value(kind)
            self.lines.append(f"array.concat({source}, {other_source})")
            value.extend(other)
        elif value:
            self.lines.append(f"array.pop({source})")
            value.pop()

    def size(self, kind, value):
        total = 1
        for _, part, owner, key in self.children("", kind, value):
            total += self.size(part, owner[key])
            if total > LARGEST:
                break
        return total

    def shown(self, kind, value):
        if kind.name == "decimal" and kind.decimals:
            return f"{trimmed_decimal(value)},"
        if kind.name in ("int", "text", "decimal"):
            return f"{value},"
        if kind.name == "map":
            parts = [f"{key}:" + self.shown(kind.item, part) for key, part in value.items()]
            return "{" + "".join(parts) + "}"
        if kind.name == "list":
            return "[" + "".join(self.shown(kind.item, part) for part in value) + "]"
        parts = zip(kind.fields, value.values)
        return "(" + "".join(self.shown(field, part) for field, part in parts) + ")"

    def show_call(self, kind, source):
        if kind.name in ("int", "text", "decimal"):
            return f'output.write("{{{source}}},")'
        return f"show{kind.id}({source})"

    def helpers(self):
        lines = []
        for kind in self.kinds:
            if kind.name == "struct":
                fields = [f"    f{kind.id}_{index}" for index in range(len(kind.fields))]
                lines += [f"struct S{kind.id} {{", *fields, "}"]
        for kind in self.kinds:
            if kind.name == "struct":
                body = ['    output.write("(")']
                body += ["    " + self.show_call(field, f"v.f{kind.id}_{index}")
                         for index, field in enumerate(kind.fields)]
                body.append('    output.write(")")')
            elif kind.name == "map":
                body = ['    output.write("\\{")', "    for key in v {",
                        '        output.write("{key}:")',
                        "        " + self.show_call(kind.item, "v[key]"), "    }",
                        '    output.write("\\}")']
            else:
                body = ['    output.write("[")', "    for item in v {",
                        "        " + self.show_call(kind.item, "item"), "    }",
                        '    output.write("]")']
                lines += [f"func grow{kind.id}(list, item) {{", "    array.push(list, item)",
                          "    return 0", "}"]
            lines += [f"func show{kind.id}(v) {{", *body, "    return 0", "}"]
        return lines

    def generate(self):
        for index in range(self.choose.randint(1, 3)):
            kind = self.make_kind(self.choose.randint(2, 4))
            while kind.name in ("int", "text", "decimal"):
                kind = self.make_kind(3)
            source, value = self.value(kind, 1)
            self.lines.append(f"v{index} = {source}")
            self.names[f"v{index}"] = (kind, value)
        for _ in range(self.choose.choice([5, 30, 80])):
            self.change()
            if any(self.size(kind, value) > LARGEST for kind, value in self.names.values()):
                break
        wanted = ""
        for name, (kind, value) in self.names.items():
            self.lines += [f"show{kind.id}({name})", 'output.line("")']
            wanted += self.shown(kind, value) + "\n"
        return "\n".join(self.helpers() + self.lines) + "\n", wanted


def main():
    first = int(sys.argv[1])
    count = int(sys.argv[2])
    checks = kith.Checks()
    folder = kith.workspace()
    for seed in range(first, first + count):
        source, wanted = Generator(seed).generate()
        path = folder / "program.kth"
        path.write_text(source, encoding="utf-8", newline="\n")
        program, built = kith.build(path, folder / "program")
        if built.returncode != 0:
            checks.check(f"nested seed {seed}", False,
                         f"{source}\n{kith.text(built.stdout + built.stderr)}")
            continue
        got = kith.text(kith.run([program]).stdout)
        checks.check(f"nested seed {seed}", got == wanted, f"{source}\nwant {wanted}got  {got}")
    kith.remove(folder)
    checks.finish("random nested programs")


if __name__ == "__main__":
    main()
