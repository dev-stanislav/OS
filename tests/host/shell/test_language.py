"""The shell language: the same scripts through MiniOS sh and dash."""
import os
import shutil

import snippets


def run(suite):
    dash = shutil.which("dash")
    links = suite.directory()
    ours, theirs = os.path.join(links, "ours"), os.path.join(links, "theirs")
    os.mkdir(ours)
    os.mkdir(theirs)
    os.symlink(suite.program("sh"), os.path.join(ours, "sh"))
    if dash:
        os.symlink(dash, os.path.join(theirs, "sh"))
    scripts = [s.strip("\n") for s in snippets.SAME.split("\n---\n")]
    for index, script in enumerate(scripts):
        name = "language %d: %s" % (index + 1, script.split("\n")[0][:60])
        if not suite.wanted(name):
            continue
        if not dash:
            suite.skipped += 1
            continue
        for how in ("-c", "file", "stdin"):
            results = []
            for shell, path in ((os.path.join(ours, "sh"), ours), (dash, theirs)):
                cwd = suite.directory()
                argv, data = [shell, "-c", script], b""
                if how == "file":
                    with open(os.path.join(suite.root, "script"), "w") as f:
                        f.write(script + "\n")
                    argv = [shell, os.path.join(suite.root, "script")]
                elif how == "stdin":
                    argv, data = [shell], script + "\n"
                results.append(suite.run(argv, cwd=cwd, data=data, env={"PATH": path + ":/usr/bin:/bin"},
                                         ours=False))
            suite.expect("%s (%s)" % (name, how), results[0], results[1].out, results[1].status)
    for index, (script, out, status) in enumerate(snippets.EXPECT):
        name = "extension %d: %s" % (index + 1, script.split("\n")[0][:60])
        if suite.wanted(name):
            env = {"PATH": ours + ":/usr/bin:/bin"}
            suite.expect(name, suite.run(["sh", "-c", script], cwd=suite.directory(), env=env), out, status)
