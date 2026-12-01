import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WINDOWS = os.name == "nt"
COMPILER = Path(os.environ.get("KITH", ROOT / ("kith.exe" if WINDOWS else "kith")))


class Checks:
    def __init__(self):
        self.passed = 0
        self.failures = []

    def check(self, name, ok, detail=""):
        if ok:
            self.passed += 1
            return
        self.failures.append(name)
        print(f"[FAIL] {name}")
        if detail:
            print(detail)

    def finish(self, title):
        print(f"{title}: {self.passed} passed, {len(self.failures)} failed")
        sys.exit(1 if self.failures else 0)


def workspace():
    folder = Path(tempfile.mkdtemp(prefix="kith-check-"))
    return folder


def remove(folder):
    shutil.rmtree(folder, ignore_errors=True)


def run(command, **options):
    options.setdefault("timeout", 60)
    return subprocess.run([str(part) for part in command], capture_output=True, **options)


def text(data):
    return data.decode("utf-8", "replace").replace("\r\n", "\n")


def backend_options():
    options = []
    if os.environ.get("KITH_BACKEND"):
        options += ["--backend", os.environ["KITH_BACKEND"]]
    if os.environ.get("KITH_OPT"):
        options += ["--opt-level", os.environ["KITH_OPT"]]
    return options


def build(source, program, *extra):
    target = Path(str(program) + (".exe" if WINDOWS else ""))
    result = run([COMPILER, "--build", source, "-out", target, "--force",
                  *backend_options(), *extra], timeout=180)
    return target, result
