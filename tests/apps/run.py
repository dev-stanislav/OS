#!/usr/bin/env python3
"""Runs the scenarios of the applications on the headless desktop, without a
virtual machine.

    python3 tests/apps/run.py                   every tests/apps/test_*.py
    python3 tests/apps/run.py editor files      only names containing one of these
    python3 tests/apps/run.py --no-build ...    programs are up to date

A scenario is a function test_*(context):

    PROGRAMS = ["editor"]                       # built before the tests of the file

    def test_save(context):
        with context.server() as server:        # tests.harness.luma.Server
            ui = context.start(server, "editor", "/Users/user/a.txt")   # NativeUI
            ui.click("Save", role="button")
            context.picture(server, "editor-save")      # tests/out/apps/editor-save.png

context.server() takes the options of luma.Server and gives the server a private
MiniOS root with the applications, services and commands that were built.
"""
import argparse
import importlib
import os
import re
import subprocess
import sys
import time
import traceback

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, ROOT)
from tests.harness import luma, ui  # noqa: E402

STAGE = os.path.join(ROOT, "build", "native", "root")


class Server(luma.Server):
    def start(self):
        super().start()
        for name in ("Applications", "System/Services", "System/Commands", "System/Config"):
            source, target = os.path.join(STAGE, name), os.path.join(self.root, name)
            if os.path.exists(source) and not os.path.lexists(target):
                os.symlink(source, target)
        return self


class Context:
    def __init__(self):
        self.stage = STAGE
        self.out = os.path.join(ROOT, "tests", "out", "apps")
        os.makedirs(self.out, exist_ok=True)

    def program(self, name):
        for path in ("Applications/%s.miniapp/%s" % (name, name), "System/Services/" + name,
                     "System/Commands/" + name):
            if os.path.exists(os.path.join(STAGE, path)):
                return os.path.join(STAGE, path)
        raise FileNotFoundError(name + " was not built")

    def server(self, **options):
        options.setdefault("binary", self.program("windowserver"))
        return Server(**options)

    def start(self, server, name, *arguments, wait=True, **options):
        """Starts a program and waits for its first window."""
        server.spawn([self.program(name)] + list(arguments), **options)
        desktop = ui.NativeUI(server)
        if wait:
            server.wait_window(app=name, timeout=30)
        return desktop

    def picture(self, server, name):
        """Takes a screenshot when the applications have answered the last input."""
        path = os.path.join(self.out, name + ".png")
        desktop, before = ui.NativeUI(server), None
        for _ in range(40):
            desktop.windows()                   # answered by the event loops
            server.wait_idle()
            server.screenshot(path)
            with open(path, "rb") as file:
                now = file.read()
            if now == before:
                break
            before = now
            time.sleep(0.06)
        return path


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("names", nargs="*")
    parser.add_argument("--no-build", action="store_true")
    args = parser.parse_args()
    os.chdir(ROOT)
    selected = []
    for file in sorted(os.listdir(os.path.dirname(os.path.abspath(__file__)))):
        match = re.match(r"test_(\w+)\.py$", file)
        if match:
            module = importlib.import_module("tests.apps.test_" + match.group(1))
            tests = [n for n in vars(module) if n.startswith("test_") and callable(vars(module)[n]) and
                     (not args.names or any(a in "%s.%s" % (match.group(1), n) for a in args.names))]
            if tests:
                selected.append((match.group(1), module, tests))
    if not args.no_build:
        programs = sorted({p for _, module, _ in selected for p in getattr(module, "PROGRAMS", [])})
        subprocess.run(["make", "-C", "tests/native", "-j2", "windowserver"] + programs, check=True)
    context, passed, failed = Context(), 0, 0
    for name, module, tests in selected:
        for test in tests:
            start = time.monotonic()
            try:
                vars(module)[test](context)
                passed += 1
                print("ok      %s.%s (%.1fs)" % (name, test, time.monotonic() - start))
            except Exception:
                failed += 1
                print("FAILED  %s.%s" % (name, test))
                traceback.print_exc()
            sys.stdout.flush()
    print("applications: %d passed, %d failed" % (passed, failed))
    sys.exit(0 if passed and not failed else 1)


if __name__ == "__main__":
    main()
