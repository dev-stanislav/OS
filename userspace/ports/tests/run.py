#!/usr/bin/env python3
"""Tests lua and tcc without QEMU: builds them with the MiniOS C library, runs
them on Linux and runs the programs that tcc produces the same way.

  userspace/ports/tests/run.py [--arch i686|x86_64|all] [--filter TEXT] [-v]
  userspace/ports/tests/run.py --build DIR      only DIR/<arch>/{lua,luac,tcc}

System calls go through tests/host/libc/linux/personality.c (docs/LIBC.md), so
this needs an x86_64 Linux machine that can also run 32-bit programs.
"""
import argparse
import importlib.util
import platform
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
PORTS = HERE.parent
ROOT = PORTS.parent.parent
TESTS2 = PORTS / "tcc/tests/tests2"
TIMEOUT = 60

spec = importlib.util.spec_from_file_location("linux_run", ROOT / "tools/linux-run.py")
linux_run = importlib.util.module_from_spec(spec)
spec.loader.exec_module(linux_run)


class Failure(Exception):
    pass


class System:
    """lua and tcc of one architecture as Linux programs."""

    def __init__(self, arch, makefile, tmp):
        self.arch, self.tmp = arch, tmp
        self.build = ROOT / "build" / f"{arch}-debug"
        self.cpu = "i386" if arch == "i686" else "x86_64"
        subprocess.run(["make", "-j2", "--no-print-directory", "-f", makefile, f"ARCH={arch}", "ports"],
                       cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
        self.developer = self.build / "rootfs/Developer"
        self.builder = linux_run.Builder(arch)
        self.personality = tmp / "personality.o"
        self.clang(ROOT / linux_run.PERSONALITY, self.personality, "-ffreestanding", "-fno-builtin")
        obj = self.build / "obj/userspace/ports"
        lua = [p for p in sorted((obj / "lua/src").glob("*.o"))
               if p.name not in ("lua.c.o", "luac.c.o")]
        self.lua = self.link("lua", [*lua, obj / "lua/src/lua.c.o"])
        self.luac = self.link("luac", [*lua, obj / "lua/src/luac.c.o"])
        self.tcc = self.link("tcc", [*sorted((obj / "tcc").glob("*.o")),
                                     *sorted((obj / "tcc-minios").glob("*.o"))])

    def clang(self, source, out, *flags):
        """Compiles a file like the build of MiniOS does."""
        return self.builder.compile(source, out, flags)

    def link(self, name, objects):
        out = self.tmp / name
        subprocess.run(["ld.lld", "-m", "elf_i386" if self.arch == "i686" else "elf_x86_64", "-static",
                        "-nostdlib", "--gc-sections", "-e", "_start", "-z", "max-page-size=4096",
                        "-z", "noexecstack", "-z", "separate-code", "--image-base=0x400000", "-o", out,
                        self.builder.crt0, self.personality, *objects, self.build / "lib/libc.a"],
                       check=True)
        return out

    def run(self, *command, cwd=None, stdin="", check=False):
        """Returns the exit status and the output with the messages in it."""
        try:
            done = subprocess.run([str(c) for c in command], cwd=cwd or self.tmp, input=stdin.encode(),
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            raise Failure(f"no end after {TIMEOUT} s: {command[0]}")
        text = done.stdout.decode("latin-1")
        status = done.returncode if done.returncode >= 0 else 128 - done.returncode
        if check and status:
            raise Failure(f"{Path(command[0]).name}: exit status {status}\n{text}")
        return status, text

    def symbols(self, file):
        return self.run("llvm-nm", "--defined-only", file, check=True)[1]

    def compile(self, *arguments, **options):
        return self.run(self.tcc, f"-B{self.developer}/lib", *arguments, **options)


# --- Regression programs of the Tiny C Compiler ------------------------------
SKIP = {
    "34_array_assignment": "not C; upstream skips it, too",
    "104+_inline": "second file of 104_inline",
}
ONLY_I386 = {"98_al_ax_extend", "99_fastcall"}
ONLY_X86_64 = {"95_bitfields", "95_bitfields_ms"}       # upstream: on 32 bits only for Windows
FLAGS = {"76_dollars_in_identifiers": ["-fdollars-in-identifiers"]}
ARGUMENTS = {"31_args": ["arg1", "arg2", "arg3", "arg4", "arg5"]}
MORE_FILES = {"104_inline": ["104+_inline.c"]}


# This program looks for constants in .data; here they are in .rodata.
REPLACE = {"96_nodata_wanted": ("  non-zero/non-zero", "  zero/non-zero")}


def tests2(system, tmp, name):
    source = TESTS2 / f"{name}.c"
    expected = (TESTS2 / f"{name}.expect").read_text(encoding="latin-1")
    expected = expected.replace(*REPLACE.get(name, ("", "")))
    flags = [*FLAGS.get(name, []), *(TESTS2 / f for f in MORE_FILES.get(name, []))]
    # Some files contain many small programs, the output names them.
    output = ""
    for part in re.findall(r"^\[(test_\w+)\]$", expected, re.M) or [None]:
        define = [f"-D{part}"] if part else []
        if part:
            output += f"\n[{part}]\n"
            status, messages = system.compile("-c", *define, "-o", tmp / "part.o", source)
            if status or " T main\n" not in system.symbols(tmp / "part.o"):
                output += messages
                continue
        status, messages = system.compile(*define, "-o", tmp / "program", *flags, source,
                                          system.personality)
        output += messages
        if not status:
            status, messages = system.run(tmp / "program", *ARGUMENTS.get(name, []), cwd=tmp)
            output += messages
            if status >= 128 or status and part:
                output += f"[returns {status}]\n"
    compare(expected, output.replace(f"{TESTS2}/", ""))


def compare(expected, actual):
    want = [line.rstrip() for line in expected.strip().splitlines()]
    have = [line.rstrip() for line in actual.strip().splitlines()]
    if want == have:
        return
    import difflib
    diff = difflib.unified_diff(want, have, "expected", "actual", lineterm="", n=1)
    raise Failure("\n".join(list(diff)[:60]))


def tests2_cases(system):
    for source in sorted(TESTS2.glob("*.c")):
        name = source.stem
        if name in SKIP or name in (ONLY_X86_64 if system.arch == "i686" else ONLY_I386):
            continue
        yield f"tcc/{name}", lambda tmp, name=name: tests2(system, tmp, name)


# --- The headers in /Developer/include ----------------------------------------
def public_headers(system):
    include = system.developer / "include"
    return sorted(str(p.relative_to(include)) for p in include.rglob("*.h"))


def each_header(system, tmp):
    """Every header compiles alone, twice in a row, without a warning."""
    problems = []
    for header in public_headers(system):
        (tmp / "header.c").write_text(f"#include <{header}>\n#include <{header}>\n")
        status, messages = system.compile("-Wall", "-c", "-o", tmp / "header.o", tmp / "header.c")
        if status or messages:
            problems.append(f"{header}: {messages}")
    if problems:
        raise Failure("".join(problems))


def members(body):
    """Names of the members of a structure, without bit fields."""
    for declaration in body.split(";"):
        function = re.search(r"\(\*(\w+)\)", declaration)
        if function:
            yield function[1]
        elif ":" not in declaration and declaration.strip():
            for part in declaration.split(","):
                yield re.search(r"(\w+)(?:\s*\[[^]]*\])*\s*$", part)[1]


def layouts(system, tmp):
    """tcc and clang agree about every structure, type and limit."""
    include = system.developer / "include"
    headers = public_headers(system)
    own = {p.name for p in (PORTS / "tcc-minios/include").iterdir()}    # clang has others
    code, names = "", []
    for header in headers:
        text = re.sub(r"/\*.*?\*/|//[^\n]*", "", (include / header).read_text(), flags=re.S)
        types = [(f"struct {name}", body) for name, body in
                 re.findall(r"\bstruct (\w+) \{(.*?)\n?\}[^;]*;", text, re.S)]
        types += [(name, "" if array else body) for body, name, array in
                  re.findall(r"\btypedef (?:struct|union)(?: \w+)? \{(.*?)\} (\w+)(\[1\])?;", text, re.S)]
        for name, body in types:
            code += f'P("{name}", sizeof({name}), _Alignof({name}));\n'
            names.append(name)
            for member in [] if "{" in body or header in own else members(body):
                code += f'P("{name}.{member}", __builtin_offsetof({name}, {member}), 0);\n'
        for name in re.findall(r"^typedef (?!struct)[^{}()]*?(\w+)(?:\[1\])?;", text, re.M):
            code += f'P("{name}", sizeof({name}), _Alignof({name}));\n'
    limits = {"limits.h": "%lld", "stdint.h": "%lld", "float.h": "%La"}
    for header, form in limits.items():
        kind = "(long double)" if form == "%La" else "(long long)"
        for name in re.findall(r"^#define (\w+) ", (include / header).read_text(), re.M):
            # clang thinks that wint_t is int, <wchar.h> says unsigned
            if name not in ("FLT_EVAL_METHOD", "WINT_MIN", "WINT_MAX"):
                code += f'printf("{name} {form} %d\\n", {kind}({name}), (int)sizeof({name}));\n'
    if len(names) < 50:
        raise Failure(f"only {len(names)} structures found")
    lines = [f"#include <{h}>" for h in headers if h not in ("iso646.h",)]
    lines += ["#define P(name, a, b) printf(\"%s %d %d\\n\", name, (int)(a), (int)(b))",
              "int main(void) {", code + "return 0; }"]
    source = tmp / "layouts.c"
    source.write_text("\n".join(lines))
    system.compile("-o", tmp / "by-tcc", source, system.personality, check=True)
    system.clang(source, tmp / "layouts.o", "-w")
    system.link(tmp / "by-clang", [tmp / "layouts.o"])
    compare(system.run(tmp / "by-clang", check=True)[1], system.run(tmp / "by-tcc", check=True)[1])


# --- Lua ------------------------------------------------------------------------
def lua_script(system, tmp, name):
    script = HERE / f"lua/{name}.lua"
    output = system.run(system.lua, script, cwd=tmp, check=True)[1]
    compare(f"{name} ok", output)
    system.run(system.luac, "-o", tmp / "script.luac", script, check=True)
    compare(f"{name} ok", system.run(system.lua, tmp / "script.luac", cwd=tmp, check=True)[1])


def lua_command(system, tmp):
    def lua(*arguments, stdin=""):
        status, text = system.run(system.lua, *arguments, stdin=stdin)
        return f"{status}: " + text.replace(str(system.lua), "lua").replace("\t", " ")
    compare("0: 7 a b", lua("-e", "print(7, 'a', 'b')"))
    compare("0: x 2", lua("-", "x", "y", stdin="print((...), #arg)"))
    compare("3: ", lua("-e", "os.exit(3)"))
    compare("1: lua: (command line):1: boom", lua("-e", "error('boom')").splitlines()[0])
    compare("1: lua: stdin:2: unexpected symbol near '='", lua("-", stdin="x = 1\n= 2").splitlines()[0])
    interactive = lua("-i", stdin="1 + 2\nx = 9\nx\nif x then\n  print('two lines') end\nerror('oops')\n")
    compare("> 3\n> > 9\n> >> two lines\n> stdin:1: oops", interactive.split("\n", 1)[1].split("\nstack")[0])


def other_cases(system):
    yield "headers", lambda tmp: each_header(system, tmp)
    yield "layouts", lambda tmp: layouts(system, tmp)
    yield "lua/command", lambda tmp: lua_command(system, tmp)
    for name in ("language", "library"):
        yield f"lua/{name}", lambda tmp, name=name: lua_script(system, tmp, name)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--arch", choices=["i686", "x86_64", "all"], default="all")
    parser.add_argument("--filter", default="", help="only tests whose names contain this text")
    parser.add_argument("--makefile", default="Makefile", help="instead of the Makefile of MiniOS")
    parser.add_argument("--build", metavar="DIR", help="only write the programs for Linux to DIR")
    parser.add_argument("-j", type=int, default=2, help="tests at the same time")
    parser.add_argument("-v", action="store_true", help="also name the tests that pass")
    options = parser.parse_args()
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        sys.exit("this needs an x86_64 Linux machine")
    archs = ["i686", "x86_64"] if options.arch == "all" else [options.arch]
    if options.build:
        for arch in archs:
            directory = Path(options.build).resolve() / arch
            directory.mkdir(parents=True, exist_ok=True)
            System(arch, options.makefile, directory)
        return 0
    failed = total = 0
    for arch in archs:
        with tempfile.TemporaryDirectory(prefix="ports-") as directory:
            top = Path(directory)
            system = System(arch, options.makefile, top)

            def execute(case):
                name, function = case
                with tempfile.TemporaryDirectory(dir=top) as tmp:
                    try:
                        function(Path(tmp))
                    except Failure as failure:
                        return name, str(failure)
                return name, None

            cases = [c for c in (*other_cases(system), *tests2_cases(system)) if options.filter in c[0]]
            with ThreadPoolExecutor(options.j) as pool:
                for name, problem in pool.map(execute, cases):
                    total += 1
                    if problem is not None:
                        failed += 1
                        print(f"FAIL {arch} {name}\n    " + problem.replace("\n", "\n    "))
                    elif options.v:
                        print(f"ok   {arch} {name}")
    print(f"{total - failed} of {total} tests passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
