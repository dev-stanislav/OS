"""The utilities, compared with those of the build machine."""
import os

import scripts
from common import SANITIZER


def fixture(directory):
    for name, text in scripts.FILES.items():
        path = os.path.join(directory, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        os.chmod(path, 0o644)


def compare(suite, name, script):
    """The same script with our programs and with the system's."""
    results = []
    for path in (suite.bin, "/usr/bin:/bin"):
        directory = suite.directory()
        fixture(directory)
        results.append(suite.run(["/bin/sh", "-c", script], cwd=directory, env={"PATH": path}, ours=False))
    ours, theirs = results
    good = ours.out == theirs.out and ours.status == theirs.status and not SANITIZER.search(ours.err)
    suite.check(name, good, "  script   %s\n  ours     %s %r\n  expected %s %r\n  stderr   %s" % (
        script, ours.status, ours.out[:1500], theirs.status, theirs.out[:1500],
        ours.err.decode(errors="replace")[-1500:]))


def run(suite):
    for number, script in enumerate(scripts.split(scripts.SCRIPTS)):
        name = "utility %d: %s" % (number + 1, script.split("\n")[0][:60])
        if suite.wanted(name):
            compare(suite, name, script)
