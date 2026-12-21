"""Shared helpers of the tool tests: temporary files and running the tools.

Run everything with   python3 -m unittest discover -s tests/tools
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, "tools")
sys.path.insert(0, TOOLS)
sys.dont_write_bytecode = True


class ToolTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.mkdtemp(prefix="minios-test-")
        self.addCleanup(shutil.rmtree, self.directory, ignore_errors=True)

    def path(self, name):
        return os.path.join(self.directory, name)

    def write(self, name, data):
        os.makedirs(os.path.dirname(self.path(name)), exist_ok=True)
        with open(self.path(name), "wb") as out:
            out.write(data)
        return self.path(name)

    def read(self, name):
        with open(self.path(name), "rb") as source:
            return source.read()

    def tool(self, name, *args, status=0):
        """Output of tools/<name>; fails unless it exits with `status`."""
        result = subprocess.run([sys.executable, "-B", os.path.join(TOOLS, name)] + list(args),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
        self.assertEqual(result.returncode, status, "%s %s:\n%s" % (
            name, " ".join(args), result.stdout.decode("utf-8", "replace")))
        return result.stdout

    def command(self, *args, status=0, **options):
        result = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120,
                                **options)
        self.assertEqual(result.returncode, status, result.stdout.decode("utf-8", "replace"))
        return result.stdout


def needs(*programs):
    missing = [p for p in programs if not shutil.which(p)]
    return unittest.skipIf(missing, "not installed: " + ", ".join(missing))
