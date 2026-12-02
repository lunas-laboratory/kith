import os
import random
import re
import sys

import kith

TEXT, LIST, GRID, PET, PETS, GROUPS, NAMES = (
    "text", "list", "grid", "pet", "pets", "groups", "names")
KINDS = [TEXT, TEXT, LIST, LIST, GRID, PET, PETS, GROUPS, NAMES]
ITEM = {LIST: TEXT, GRID: LIST, PETS: PET}
VALUE = {GROUPS: LIST, NAMES: TEXT}
MOST_STEPS = 30000
MOST_ITEMS = 12

HEADER = """struct Pet {
    name
    tags
}

func show_text(v) {
    output.write("{v},")
    return 0
}

func show_list(v) {
    output.write("[")
    for item in v {
        show_text(item)
    }
    output.write("]")
    return 0
}

func show_grid(v) {
    output.write("[")
    for item in v {
        show_list(item)
    }
    output.write("]")
    return 0
}

func show_pet(v) {
    show_text(v.name)
    show_list(v.tags)
    return 0
}

func show_pets(v) {
    output.write("[")
    for item in v {
        show_pet(item)
    }
    output.write("]")
    return 0
}

func show_groups(v) {
    for key in v {
        show_text(key)
        show_list(v[key])
    }
    return 0
}

func show_names(v) {
    for key in v {
        show_text(key)
        show_text(v[key])
    }
    return 0
}

func first_text(list) {
    if list.length > 0 {
        return list[0]
    }
    return "none"
}

func first_list(grid) {
    if grid.length > 0 {
        return grid[0]
    }
    return ["empty"]
}

func first_pet(pets) {
    for pet in pets {
        return pet
    }
    return Pet("nobody", [])
}

func same_list(list) {
    return list
}

func wrap(list) {
    return [list]
}

func add_text(list, item) {
    if list.length < 12 {
        array.push(list, item)
    }
    return list.length
}

"""


class Pet:
    def __init__(self, name, tags):
        self.name = name
        self.tags = tags


class Returned(Exception):
    def __init__(self, value):
        self.value = value


class Broke(Exception):
    pass


class Continued(Exception):
    pass


class TooLong(Exception):
    pass


class Machine:
    def __init__(self):
        self.steps = 0
        self.output = []
        self.globals = {}

    def step(self):
        self.steps += 1
        if self.steps > MOST_STEPS:
            raise TooLong()

    def show(self, kind, value):
        self.step()
        if kind == TEXT:
            return f"{value},"
        if kind in ITEM:
            return "[" + "".join(self.show(ITEM[kind], item) for item in value) + "]"
        if kind == PET:
            return self.show(TEXT, value.name) + self.show(LIST, value.tags)
        return "".join(self.show(TEXT, key) + self.show(VALUE[kind], item)
                       for key, item in value.items())


class Scope:
    def __init__(self, machine, values):
        self.machine = machine
        self.values = values

    def get(self, name):
        return (self.machine.globals if name.startswith("g_") else self.values)[name]

    def set(self, name, value):
        (self.machine.globals if name.startswith("g_") else self.values)[name] = value


class Generator:
    def __init__(self, seed):
        self.choose = random.Random(seed)
        self.machine = Machine()
        self.functions = []
        self.names = {}
        self.loops = 0
        self.counter = 0
        self.result = None

    def variables(self, kind):
        return [name for name, known in self.names.items() if known == kind]

    def make(self, kind, depth=0):
        options = [self.fresh] * 3
        if self.variables(kind):
            options += [self.variable] * 4
        if depth < 2:
            options += [self.derived] * 3
            if any(function[2] == kind for function in self.functions):
                options += [self.called] * 2
        return self.choose.choice(options)(kind, depth + 1)

    def variable(self, kind, _):
        name = self.choose.choice(self.variables(kind))
        return name, lambda scope: scope.get(name)

    def key(self):
        if self.choose.random() < 0.5:
            key = self.choose.choice("abc")
            return f'"{key}"', lambda scope: key
        source, run = self.make(TEXT, 2)
        return f"string.slice({source}, 0, 2)", lambda scope: run(scope)[:2]

    def fresh(self, kind, depth):
        if kind == TEXT:
            word = self.choose.choice(["red", "Green", "blue,sky", ""])
            if depth > 2 or self.choose.random() < 0.3:
                return f'"{word}"', lambda scope: word
            source, run = self.make(TEXT, depth)
            return (f'string.slice("{word}{{{source}}}", 0, 9)',
                    lambda scope: (word + run(scope))[:9])
        if kind in ITEM:
            parts = [self.make(ITEM[kind], depth) for _ in range(self.choose.randint(0, 2))]
            return ("[" + ", ".join(source for source, _ in parts) + "]",
                    lambda scope: [run(scope) for _, run in parts])
        if kind == PET:
            name, run_name = self.make(TEXT, depth)
            tags, run_tags = self.make(LIST, depth)
            return f"Pet({name}, {tags})", lambda scope: Pet(run_name(scope), run_tags(scope))
        key, run_key = self.key()
        source, run = self.make(VALUE[kind], depth)
        return f"{{{key}: {source}}}", lambda scope: {run_key(scope): run(scope)}

    def derived(self, kind, depth):
        if kind == TEXT:
            return self.derived_text(depth)
        if kind == LIST:
            return self.derived_list(depth)
        if kind == GRID and self.choose.random() < 0.5:
            source, run = self.make(LIST, depth)
            return f"wrap({source})", lambda scope: [run(scope)]
        if kind in ITEM:
            source, run = self.make(kind, depth)
            return f"array.slice({source}, 0, 2)", lambda scope: run(scope)[:2]
        if kind == PET:
            source, run = self.make(PETS, depth)
            return f"first_pet({source})", lambda scope: (run(scope) or [Pet("nobody", [])])[0]
        return self.fresh(kind, depth)

    def derived_text(self, depth):
        form = self.choose.randrange(6)
        if form == 5:
            source, run = self.make(TEXT, depth)
            spec = self.choose.choice([">6", "<5", "^7", ".3", "^4"])
            return f'"{{{source}:{spec}}}"', lambda scope: format(run(scope), spec)
        if form == 0:
            source, run = self.make(TEXT, depth)
            return f"string.upper({source})", lambda scope: run(scope).upper()
        if form == 1:
            source, run = self.make(LIST, depth)
            return f"first_text({source})", lambda scope: (run(scope) or ["none"])[0]
        if form == 2 and self.variables(PET):
            name = self.choose.choice(self.variables(PET))
            return f"{name}.name", lambda scope: scope.get(name).name
        if form == 3 and self.variables(NAMES):
            name = self.choose.choice(self.variables(NAMES))
            key, run_key = self.key()
            source, run = self.make(TEXT, depth)

            def find(scope):
                owner = scope.get(name)
                wanted = run_key(scope)
                return owner.get(wanted, run(scope))
            return f"{name}.get({key}, {source})", find
        source, run = self.make(LIST, depth)
        return (f'string.slice(string.join({source}, "-"), 0, 9)',
                lambda scope: "-".join(run(scope))[:9])

    def derived_list(self, depth):
        form = self.choose.randrange(7)
        if form == 0:
            source, run = self.make(TEXT, depth)
            return f'string.split({source}, ",")', lambda scope: run(scope).split(",")
        if form == 1:
            source, run = self.make(GRID, depth)
            return f"first_list({source})", lambda scope: (run(scope) or [["empty"]])[0]
        if form == 2 and self.variables(PET):
            name = self.choose.choice(self.variables(PET))
            return f"{name}.tags", lambda scope: scope.get(name).tags
        if form == 3 and self.variables(GROUPS):
            name = self.choose.choice(self.variables(GROUPS))
            key, run_key = self.key()
            source, run = self.make(LIST, depth)

            def find(scope):
                owner = scope.get(name)
                wanted = run_key(scope)
                return owner.get(wanted, run(scope))
            return f"{name}.get({key}, {source})", find
        if form == 4 and self.variables(NAMES):
            name = self.choose.choice(self.variables(NAMES))
            call = self.choose.choice(["keys", "values"])
            return (f"{name}.{call}()",
                    lambda scope: list(getattr(scope.get(name), call)()))
        source, run = self.make(LIST, depth)
        if form == 5:
            return f"same_list({source})", run
        return f"array.slice({source}, 0, 3)", lambda scope: run(scope)[:3]

    def called(self, kind, depth):
        name, kinds, _, call = self.choose.choice(
            [function for function in self.functions if function[2] == kind])
        parts = [self.make(wanted, depth) for wanted in kinds]
        return (f"{name}({', '.join(source for source, _ in parts)})",
                lambda scope: call([run(scope) for _, run in parts]))

    def block(self, depth, most=4):
        names = dict(self.names)
        parts = [self.statement(depth) for _ in range(self.choose.randint(1, most))]
        self.names = names

        def run(scope):
            for _, part in parts:
                scope.machine.step()
                part(scope)
        return ["    " + line for lines, _ in parts for line in lines], run

    def statement(self, depth):
        roll = self.choose.random()
        if depth < 3 and roll < 0.12:
            return self.condition(depth)
        if depth < 3 and roll < 0.26:
            return self.loop(depth)
        if roll < 0.31 and self.loops:
            return self.jump()
        if roll < 0.35 and self.result:
            source, run = self.make(self.result)
            test, check = self.test()

            def leave(scope):
                if check(scope):
                    raise Returned(run(scope))
            return [f"if {test} {{", f"    return {source}", "}"], leave
        if roll < 0.62:
            return self.assignment()
        if roll < 0.9:
            return self.change()
        return self.output()

    def test(self):
        lists = self.variables(LIST)
        if lists and self.choose.random() < 0.25:
            name = self.choose.choice(lists)
            source, run = self.make(TEXT, 1)

            def has(scope):
                values = scope.get(name)
                return run(scope) in values
            return f"{name}.has({source})", has
        source, run = self.make(TEXT, 1)
        size = self.choose.randrange(1, 8)
        if self.choose.random() < 0.5:
            return (f"string.length({source}) < {size}", lambda scope: len(run(scope)) < size)
        return (f"string.length(string.upper({source})) > {size}",
                lambda scope: len(run(scope)) > size)

    def condition(self, depth):
        test, check = self.test()
        then_lines, then_run = self.block(depth + 1)
        else_lines, else_run = self.block(depth + 1)
        return ([f"if {test} {{", *then_lines, "} else {", *else_lines, "}"],
                lambda scope: then_run(scope) if check(scope) else else_run(scope))

    def loop(self, depth):
        self.counter += 1
        number = self.counter
        lists = [name for name, kind in self.names.items() if kind in ITEM]
        self.loops += 1
        if lists and self.choose.random() < 0.5:
            name = self.choose.choice(lists)
            kind = ITEM[self.names[name]]
            item = f"item{number}"
            names = dict(self.names)
            self.names[item] = kind
            lines, body = self.block(depth + 1)
            self.names = names

            def walk(scope):
                values = scope.get(name)
                index = 0
                while index < len(values):
                    scope.machine.step()
                    scope.set(item, values[index])
                    index += 1
                    try:
                        body(scope)
                    except Continued:
                        pass
                    except Broke:
                        break
            result = [f"for {item} in {name} {{", *lines, "}"], walk
        else:
            rounds = self.choose.randint(1, 4)
            lines, body = self.block(depth + 1)

            def repeat(scope):
                for _ in range(rounds):
                    scope.machine.step()
                    try:
                        body(scope)
                    except Continued:
                        pass
                    except Broke:
                        break
            result = [f"for i{number} = 0 to {rounds} {{", *lines, "}"], repeat
        self.loops -= 1
        return result

    def jump(self):
        test, check = self.test()
        word, error = self.choose.choice([("break", Broke), ("continue", Continued)])

        def run(scope):
            if check(scope):
                raise error()
        return [f"if {test} {{", f"    {word}", "}"], run

    def assignment(self):
        name = self.choose.choice([name for name in self.names
                                   if not name.startswith("item")])
        source, run = self.make(self.names[name])
        if self.names[name] == TEXT and self.choose.random() < 0.3:
            if self.choose.random() < 0.5:
                line = f'    {name} = "{{{name}}}{{{source}}}"'
            else:
                line = f"    {name} = string.concat({name}, {source})"

            def grow(scope):
                if len(scope.get(name)) < 200:
                    before = scope.get(name)
                    scope.set(name, before + run(scope))
            return [f"if string.length({name}) < 200 {{", line, "}"], grow
        return [f"{name} = {source}"], lambda scope: scope.set(name, run(scope))

    def change(self):
        names = [name for name, kind in self.names.items() if kind != TEXT]
        if not names:
            return self.assignment()
        name = self.choose.choice(names)
        kind = self.names[name]
        if kind in ITEM:
            return self.change_list(name, ITEM[kind])
        if kind == PET:
            field, part = self.choose.choice([("name", TEXT), ("tags", LIST)])
            source, run = self.make(part)
            return ([f"{name}.{field} = {source}"],
                    lambda scope: self.set_field(scope, name, field, run))
        key, run_key = self.key()
        if self.choose.random() < 0.25:
            return ([f"{name}.remove({key})"],
                    lambda scope: scope.get(name).pop(run_key(scope), None))
        source, run = self.make(VALUE[kind])

        def put(scope):
            owner = scope.get(name)
            if len(owner) < MOST_ITEMS or run_key(scope) in owner:
                owner = scope.get(name)
                wanted = run_key(scope)
                owner[wanted] = run(scope)
        return ([f"if {name}.length < {MOST_ITEMS} || {name}.has({key}) {{",
                 f"    {name}[{key}] = {source}", "}"], put)

    def set_field(self, scope, name, field, run):
        value = run(scope)
        setattr(scope.get(name), field, value)

    def change_list(self, name, part):
        roll = self.choose.random()
        source, run = self.make(part)
        if roll < 0.2:
            source, run = self.make(part, 2)

            def put(scope):
                if len(scope.get(name)) > 1:
                    value = run(scope)
                    scope.get(name)[1] = value
            return [f"if {name}.length > 1 {{", f"    {name}[1] = {source}", "}"], put
        if roll < 0.4:
            targets = [other for other in self.variables(part) if not other.startswith("item")]
            if targets:
                target = self.choose.choice(targets)

                def take(scope):
                    if scope.get(name):
                        scope.set(target, scope.get(name).pop())
                return ([f"if {name}.length > 0 {{", f"    {target} = array.pop({name})", "}"],
                        take)
        if roll < 0.7:
            return self.reorder_list(name, part, source, run)
        if roll < 0.78 and part == TEXT:
            def add(scope):
                owner = scope.get(name)
                value = run(scope)
                if len(owner) < MOST_ITEMS:
                    owner.append(value)
            return [f"add_text({name}, {source})"], add
        assign = self.choose.random() < 0.5 and not name.startswith("item")

        def push(scope):
            if len(scope.get(name)) < MOST_ITEMS:
                owner = scope.get(name)
                owner.append(run(scope))
                if assign:
                    scope.set(name, owner)
        start = f"{name} = " if assign else ""
        return ([f"if {name}.length < {MOST_ITEMS} {{",
                 f"    {start}array.push({name}, {source})", "}"], push)

    def reorder_list(self, name, part, source, run):
        choice = self.choose.randrange(4)
        if choice == 0 and part == TEXT:
            return [f"{name}.sort()"], lambda scope: scope.get(name).sort()
        if choice == 1:
            return [f"{name}.reverse()"], lambda scope: scope.get(name).reverse()
        position = self.choose.randint(0, 2)
        targets = [other for other in self.variables(part) if not other.startswith("item")]
        if choice == 2 and targets:
            target = self.choose.choice(targets)

            def take(scope):
                owner = scope.get(name)
                if len(owner) > position:
                    scope.set(target, owner.pop(position))
            return ([f"if {name}.length > {position} {{",
                     f"    {target} = {name}.pop({position})", "}"], take)

        source, run = self.make(part, 2)

        def put(scope):
            owner = scope.get(name)
            if len(owner) < MOST_ITEMS and len(owner) >= position:
                owner.insert(position, run(scope))
        return ([f"if {name}.length < {MOST_ITEMS} && {name}.length >= {position} {{",
                 f"    {name}.insert({position}, {source})", "}"], put)

    def output(self):
        kind = self.choose.choice(KINDS)
        source, run = self.make(kind)

        def show(scope):
            scope.machine.output.append(scope.machine.show(kind, run(scope)) + "\n")
        return [f"show_{kind}({source})", 'output.line("")'], show

    def declare(self, prefix, kinds):
        lines, steps = [], []
        for index, kind in enumerate(kinds):
            name = f"{prefix}{index}"
            source, run = self.fresh(kind, 2)
            lines.append(f"{name} = {source}")
            steps.append((name, run))
            self.names[name] = kind

        def run_all(scope):
            for name, run in steps:
                scope.set(name, run(scope))
        return lines, run_all

    def function(self, index, globals_):
        name = f"work{index}"
        kinds = [self.choose.choice(KINDS) for _ in range(self.choose.randint(0, 3))]
        parameters = [f"p{number}" for number in range(len(kinds))]
        self.result = self.choose.choice(KINDS)
        self.names = dict(globals_)
        self.names.update(zip(parameters, kinds))
        self.loops = 0
        locals_ = [self.choose.choice(KINDS) for _ in range(self.choose.randint(1, 4))]
        start_lines, start = self.declare("v", locals_)
        body_lines, body = self.block(0, 8)
        source, run = self.make(self.result)

        def call(arguments):
            self.machine.step()
            scope = Scope(self.machine, dict(zip(parameters, arguments)))
            try:
                start(scope)
                body(scope)
                return run(scope)
            except Returned as returned:
                return returned.value
        used = [f"    global {known}" for known in globals_]
        lines = [f"func {name}({', '.join(parameters)}) {{", *used,
                 *["    " + line for line in start_lines], *body_lines,
                 f"    return {source}", "}", ""]
        self.functions.append((name, kinds, self.result, call))
        return lines

    def shown_call(self, kind, call, parts):
        def run(scope):
            value = call([part(scope) for _, part in parts])
            scope.machine.output.append(scope.machine.show(kind, value) + "\n")
        return run

    def generate(self):
        kinds = [self.choose.choice(KINDS) for _ in range(self.choose.randint(0, 2))]
        globals_ = {f"g_{index}": kind for index, kind in enumerate(kinds)}
        lines = []
        for index in range(self.choose.randint(1, 4)):
            lines += self.function(index, globals_)
        self.result = None
        self.names = {}
        global_lines, start_globals = self.declare("g_", kinds)
        local_lines, start = self.declare(
            "v", [self.choose.choice(KINDS) for _ in range(self.choose.randint(2, 5))])
        body_lines, body = self.block(0, 10)
        calls = []
        for name, wanted, kind, call in self.functions:
            for _ in range(2):
                parts = [self.make(part, 1) for part in wanted]
                source = f"{name}({', '.join(text for text, _ in parts)})"
                calls.append(([f"show_{kind}({source})", 'output.line("")'],
                              self.shown_call(kind, call, parts)))
        self.choose.shuffle(calls)
        shown = [line for lines_, _ in calls for line in lines_]
        for name, kind in self.names.items():
            shown += [f"show_{kind}({name})", 'output.line("")']
        scope = Scope(self.machine, {})
        start_globals(scope)
        start(scope)
        body(scope)
        for _, run in calls:
            run(scope)
        for name, kind in self.names.items():
            self.machine.output.append(self.machine.show(kind, scope.get(name)) + "\n")
        maps = ['show_groups({"x": ["y"]})', 'show_names({"x": "y"})', 'output.line("")']
        source = HEADER + "\n".join(
            lines + maps + global_lines + local_lines + [line[4:] for line in body_lines] + shown)
        return source + "\n", "x,[y,]x,y,\n" + "".join(self.machine.output)


def program(seed):
    attempt = seed * 1000
    while True:
        try:
            return Generator(attempt).generate()
        except TooLong:
            attempt += 1


def checked_program(path, folder):
    program_path, built = kith.build(path, folder / "program", "--emit-ir")
    if built.returncode != 0:
        return None, built
    ir = program_path.with_suffix(".ll")
    code, count = re.subn(r"^(define [^\n]*) \{$", r"\1 sanitize_address {",
                          ir.read_text(encoding="utf-8"), flags=re.M)
    ir.write_text(code, encoding="utf-8")
    target = folder / "checked"
    built = kith.run(["clang", "-Wno-override-module", "-x", "ir", "-O1",
                      "-fsanitize=address", ir, "-o", target, "-lm", "-pthread"], timeout=180)
    return (target if count > 2 and built.returncode == 0 else None), built


def main():
    first = int(sys.argv[1])
    count = int(sys.argv[2])
    sanitize = "--sanitize" in sys.argv
    checks = kith.Checks()
    folder = kith.workspace()
    environment = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
    for seed in range(first, first + count):
        source, wanted = program(seed)
        path = folder / "program.kth"
        path.write_text(source, encoding="utf-8", newline="\n")
        if sanitize:
            target, built = checked_program(path, folder)
        else:
            target, built = kith.build(path, folder / "program")
            target = target if built.returncode == 0 else None
        if target is None:
            checks.check(f"memory seed {seed}", False,
                         f"{source}\n{kith.text(built.stdout + built.stderr)}")
            continue
        result = kith.run([target], env=environment)
        got = kith.text(result.stdout)
        checks.check(f"memory seed {seed}", result.returncode == 0 and got == wanted,
                     f"{source}\nexit {result.returncode}\n"
                     f"{kith.text(result.stderr)[:1500]}\nwant {wanted}got  {got}")
    kith.remove(folder)
    checks.finish("random memory programs" + (" with address checks" if sanitize else ""))


if __name__ == "__main__":
    main()
