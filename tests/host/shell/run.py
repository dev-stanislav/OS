#!/usr/bin/env python3
"""Behaviour tests of the shell, the utilities and init, on the build machine.

Called by the host suite with the directory of the compiled programs.  Where
MiniOS follows POSIX the programs are compared with dash and coreutils of the
build machine; everything else has written expectations.

    tests/host/shell/run.py build/host/shell/bin [-v] [filter]
"""
import importlib
import os
import signal
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import common  # noqa: E402


def main():
    # "make ... &" starts programs that ignore Ctrl-C; the tests need the default.
    for number in (signal.SIGINT, signal.SIGQUIT):
        if signal.getsignal(number) == signal.SIG_IGN:
            signal.signal(number, signal.SIG_DFL)
    arguments = [a for a in sys.argv[1:] if a != "-v"]
    suite = common.Suite(os.path.abspath(arguments[0]), "-v" in sys.argv,
                         arguments[1] if len(arguments) > 1 else "")
    for name in ("test_language", "test_utilities", "test_interactive", "test_system", "test_init"):
        if os.path.exists(os.path.join(HERE, name + ".py")):
            importlib.import_module(name).run(suite)
    sys.exit(suite.finish())


main()
