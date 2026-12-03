import os
import subprocess
import sys

import kith

MOST_MEGABYTES = 24
NODE = """struct Node {
    value
    children
}

func build(depth) {
    node = Node(depth, [])
    if depth > 0 {
        array.push(node.children, build(depth - 1))
        array.push(node.children, build(depth - 1))
    }
    return node
}

func total(node) {
    sum = node.value
    for child in node.children {
        sum += total(child)
    }
    return sum
}

"""
PROGRAMS = {
    "text with values": ("", 3000000, 's = "item {i} of {i * 2}"\nn += s.length'),
    "temporary text": ("", 2000000, 'n += string.length(string.upper("item {i}"))'),
    "helper results": ('func tag(name) {\n    upper = string.upper(name)\n'
                       '    return "<{upper}>"\n}\n\n', 2000000, 'n += tag("item").length'),
    "changed parameters": ("func clean(text) {\n    text = string.trim(text)\n"
                           "    text = string.lower(text)\n    return text.length\n}\n\n",
                           2000000, 'n += clean("  Hello  ")'),
    "split text": ("", 400000, 'parts = string.split("a,bb,ccc,dddd", ",")\n'
                               "n += parts[2].length"),
    "lists of lists": ("", 300000, "grid = []\nfor y = 0 to 4 {\n    row = [y, i]\n"
                                   "    array.push(grid, row)\n}\nn += grid[3][0]"),
    "structs": ("struct Pet {\n    name\n    tags\n}\n\n", 500000,
                'name = "p{i}"\npet = Pet(name, ["a", "t{i}"])\nn += pet.tags[1].length'),
    "maps": ("", 150000, 'm = {}\nfor j = 0 to 5 {\n    m["k{j}"] = "v{i}"\n}\n'
                         'n += m["k3"].length'),
    "map counting": ("", 1000000, 'counts["w{i % 5}"] = counts.get("w{i % 5}", 0) + 1'),
    "trees": (NODE, 4000, "n += total(build(7))"),
    "replaced items": ('names = ["a", "b", "c"]\n', 2000000,
                       'names[i % 3] = "item {i}"\nn += names[0].length'),
    "replaced fields": ('struct Pet {\n    name\n    tags\n}\n\npet = Pet("rex", [])\n',
                        1000000, 'pet.name = "rex {i}"\npet.tags = [i, i]\n'
                                 "n += pet.name.length"),
    "nested items": ('grid = [["a"], ["b"]]\n', 2000000,
                     'grid[i % 2][0] = "cell {i}"\nn += grid[0][0].length'),
    "replaced map values": ('labels = {"a": "b"}\n', 2000000,
                            'labels["k{i % 4}"] = "value {i}"\nn += labels.length'),
    "removed entries": ("", 2000000, 'counts["key {i}"] = i\ncounts.remove("key {i}")'),
    "taken items": ("", 2000000, 'stack = ["a {i}", "b {i}"]\nn += stack.pop().length'),
    "together": ("", 2000000, 's = string.upper("item {i}")\nn += s.length'),
}


def peak_megabytes(program):
    process = subprocess.Popen([str(program)], stdout=subprocess.PIPE)
    output = process.stdout.read()
    if not kith.WINDOWS:
        _, status, usage = os.wait4(process.pid, 0)
        return usage.ru_maxrss / 1024, os.waitstatus_to_exitcode(status), output

    import ctypes
    from ctypes import wintypes

    class Counters(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("faults", wintypes.DWORD)] + [
            (name, ctypes.c_size_t) for name in (
                "peak_working_set", "working_set", "peak_paged", "paged", "peak_nonpaged",
                "nonpaged", "pagefile", "peak_pagefile")]

    code = process.wait()
    counters = Counters()
    counters.size = ctypes.sizeof(counters)
    read = ctypes.windll.kernel32.K32GetProcessMemoryInfo
    read.argtypes = [wintypes.HANDLE, ctypes.POINTER(Counters), wintypes.DWORD]
    if not read(int(process._handle), ctypes.byref(counters), counters.size):
        raise ctypes.WinError()
    return counters.peak_working_set / (1 << 20), code, output


def main():
    checks = kith.Checks()
    folder = kith.workspace()
    for name, (start, rounds, body) in PROGRAMS.items():
        together = " together" if name == "together" else ""
        lines = "\n".join("    " + line for line in body.split("\n"))
        source = (f"{start}n = 0\ncounts = {{}}\nfor i = 0 to {rounds}{together} {{\n{lines}\n}}\n"
                  f"output.line(n + counts.length)\n")
        path = folder / "program.kth"
        path.write_text(source, encoding="utf-8", newline="\n")
        program, built = kith.build(path, folder / "program")
        if built.returncode != 0:
            checks.check(name, False, kith.text(built.stdout + built.stderr))
            continue
        used, code, output = peak_megabytes(program)
        checks.check(name, code == 0 and output.strip() and used <= MOST_MEGABYTES,
                     f"exit {code}, used {used:.1f} MB, allowed {MOST_MEGABYTES} MB")
    kith.remove(folder)
    checks.finish("memory use")


if __name__ == "__main__":
    sys.exit(main())
