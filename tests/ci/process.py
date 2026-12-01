import ctypes
import subprocess
import sys

import kith

EXPECTED = """found: 1
opened: 1 1 1
read: 1 4242 30600 136 4242
module: 1 1 1 0
find: 1 0
bytes: 8 1
write: 1 1 1.500000000 1 2.500000000
sizes: 1 44 1 4464 1 4294967295 1 -1
signal: 99
listed: 1
invalid: 0 0 0
kill: 1
after: 0 0
close: 1 0 1
"""


def allow_access():
    ctypes.CDLL(None).prctl(0x59616D61, ctypes.c_ulong(-1).value, 0, 0, 0)


def main():
    checks = kith.Checks()
    folder = kith.workspace()
    here = kith.ROOT / "tests" / "ci"
    target, built_target = kith.build(here / "process_target.kth",
                                      folder / "kith_process_target_program")
    driver, built_driver = kith.build(here / "process_driver.kth", folder / "driver")
    for built in (built_target, built_driver):
        if built.returncode != 0:
            print(kith.text(built.stdout + built.stderr))
            sys.exit(1)
    options = {} if kith.WINDOWS else {"preexec_fn": allow_access}
    running = subprocess.Popen([str(target)], stdout=subprocess.PIPE, cwd=folder, **options)
    try:
        pid, cell = kith.text(running.stdout.readline()).split()
        result = kith.run([driver, pid, cell, target.name])
        got = kith.text(result.stdout)
        for number, (want, line) in enumerate(zip(EXPECTED.splitlines(),
                                                  got.splitlines() + [""] * 20), 1):
            checks.check(f"line {number}", want == line, f"  want {want}\n  got  {line}")
        checks.check("driver exit code", result.returncode == 0, str(result.returncode))
        checks.check("target was stopped", running.wait(timeout=10) != 0)
        seen = kith.text(running.stdout.read())
        checks.check("target saw the new values", seen == "saw 99 77\n", seen)
    finally:
        if running.poll() is None:
            running.kill()
            running.wait()
    kith.remove(folder)
    checks.finish("process memory")


if __name__ == "__main__":
    main()
