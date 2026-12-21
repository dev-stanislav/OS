#!/usr/bin/env python3
"""Run MiniOS tests in QEMU.

    tests/run.py [--arch i686] [--mode debug] kernel            in-kernel tests
    tests/run.py kernel --filter mm                             only mm_*
    tests/run.py boot | gui [--filter name]                     tests/test_*.py

Exit status 0 only if every selected test ran and passed.  Serial logs and
screenshots are stored in tests/out/.
"""
import argparse
import importlib
import os
import re
import sys
import time
import traceback

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
from tests.harness.qemu import VM, VMError  # noqa: E402


class Context:
    """Passed to every test function."""

    def __init__(self, arch, mode):
        self.arch, self.mode = arch, mode
        self.build = os.path.join(ROOT, "build", "%s-%s" % (arch, mode))
        self.kernel = os.path.join(self.build, "kernel")
        self.initrd = os.path.join(self.build, "initrd.tar")
        self.disk = os.path.join(ROOT, "images", "minios-%s.img" % arch)
        self.iso = os.path.join(self.build, "minios.iso")
        self.out = os.path.join(ROOT, "tests", "out")
        os.makedirs(self.out, exist_ok=True)

    def copy_disk(self, name):
        """A private, sparse copy of the disk image, for tests that must keep
        their changes across several starts (use it with snapshot=False)."""
        path = os.path.join(self.out, "%s-%s.img" % (name, self.arch))
        with open(self.disk, "rb") as source, open(path, "wb") as target:
            while True:
                block = source.read(1 << 20)
                if not block:
                    break
                if block.count(0) == len(block):
                    target.seek(len(block), os.SEEK_CUR)
                else:
                    target.write(block)
            target.truncate()
        return path

    def vm(self, name, **options):
        options.setdefault("kernel", self.kernel)
        return VM(arch=self.arch, name="%s-%s" % (name, self.arch), out_dir=self.out, **options)


def kernel_tests(context, prefix):
    cmdline = "panic=exit ktest" + ("=" + prefix if prefix else "")
    with context.vm("ktest", cmdline=cmdline, memory=256) as vm:
        try:
            done = vm.wait_serial(r"\[KTEST\] DONE passed=(\d+) failed=(\d+)\s", 180, allow_panic=True)
        except VMError as error:
            print(error)
            return 0, 1
        for line in vm.serial.splitlines():
            if "[KTEST] FAIL" in line or "PANIC" in line:
                print(line)
        return int(done.group(1)), int(done.group(2))


def python_tests(context, kind, prefix):
    passed = failed = 0
    for file in sorted(os.listdir(os.path.join(ROOT, "tests"))):
        match = re.match(r"test_(\w+)\.py$", file)
        if not match:
            continue
        module = importlib.import_module("tests.test_" + match.group(1))
        if getattr(module, "KIND", "boot") != kind:
            continue
        for name in [n for n in vars(module) if n.startswith("test_")]:
            if prefix and prefix not in "%s.%s" % (match.group(1), name):
                continue
            start = time.monotonic()
            try:
                vars(module)[name](context)
                passed += 1
                print("ok      %s.%s (%.1fs)" % (match.group(1), name, time.monotonic() - start))
            except Exception:
                failed += 1
                print("FAILED  %s.%s" % (match.group(1), name))
                traceback.print_exc()
            sys.stdout.flush()
    return passed, failed


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("suite", choices=["kernel", "boot", "gui"])
    parser.add_argument("--arch", default="i686", choices=["i686", "x86_64"])
    parser.add_argument("--mode", default="debug", choices=["debug", "release"])
    parser.add_argument("--filter", default="")
    args = parser.parse_args()
    os.chdir(ROOT)
    context = Context(args.arch, args.mode)
    if args.suite == "kernel":
        passed, failed = kernel_tests(context, args.filter)
    else:
        passed, failed = python_tests(context, args.suite, args.filter)
    print("%s tests (%s): %d passed, %d failed" % (args.suite, args.arch, passed, failed))
    sys.exit(0 if failed == 0 and passed > 0 else 1)


if __name__ == "__main__":
    main()
