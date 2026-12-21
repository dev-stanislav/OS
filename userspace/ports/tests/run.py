#!/usr/bin/env python3
"""Tests lua and tcc without QEMU: builds them with the MiniOS C library, runs
them on Linux and runs the programs that tcc produces the same way.

  userspace/ports/tests/run.py [--arch i686|x86_64|all] [--filter TEXT] [-v]
  userspace/ports/tests/run.py --build DIR      only DIR/<arch>/{lua,luac,tcc}

System calls go through tests/host/libc/linux/personality.c (docs/LIBC.md), so
this needs an x86_64 Linux machine that can also run 32-bit programs.
"""
import argparse
import errno
import importlib.util
import os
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
        text = done.stdout.decode("utf-8", "surrogateescape")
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
    expected = (TESTS2 / f"{name}.expect").read_text(encoding="utf-8", errors="surrogateescape")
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


# --- Compiling, linking and running with tcc ------------------------------------
SAMPLES = HERE / "tcc"
EXAMPLES = ["hello", "formats", "numbers", "structures", "files", "words", "threads", "json", "calculator"]


def program_output(system, tmp, *arguments, run=(), status=0, stdin=""):
    """Builds a program with tcc, runs it, returns what it prints."""
    messages = system.compile("-Wall", "-o", tmp / "program", *arguments, system.personality, check=True)[1]
    if messages:
        raise Failure(messages)
    actual, text = system.run(tmp / "program", *run, cwd=tmp, stdin=stdin)
    if actual != status:
        raise Failure(f"exit status {actual}, not {status}\n{text}")
    return text


def language(system, tmp):
    system.clang(SAMPLES / "language.c", tmp / "clang.o")
    compare(program_output(system, tmp, tmp / "clang.o"), program_output(system, tmp, SAMPLES / "language.c"))


def combinations(system, tmp, first, second):
    """Both files compiled by clang and tcc: the output of the four programs."""
    objects = {}
    for part in (first, second):
        source = SAMPLES / f"{part}.c"
        objects["clang", part] = system.clang(source, tmp / f"{part}-clang.o")
        objects["tcc", part] = tmp / f"{part}-tcc.o"
        system.compile("-c", "-o", objects["tcc", part], source, check=True)
    for one in ("clang", "tcc"):
        for two in ("clang", "tcc"):
            yield f"{one} {two}", program_output(system, tmp, objects[one, first], objects[two, second])


def abi(system, tmp):
    """Code of tcc and clang call each other."""
    for names, text in combinations(system, tmp, "abi_caller", "abi_callee"):
        compare(f"{names}: 0 errors", f"{names}: {text}")


def thread_local(system, tmp):
    """Code of tcc and clang share thread-local variables."""
    outputs = list(combinations(system, tmp, "thread_main", "thread_other"))
    expected = outputs[0][1]
    if expected.count("end\n") + expected.endswith("end") != 4 or "main: own 100 shared 5 wide -3 calls 1" not in expected:
        raise Failure(expected)
    for names, text in outputs[1:]:
        compare(f"{names}:\n{expected}", f"{names}:\n{text}")


def features(system, tmp, flags):
    system.clang(SAMPLES / "features.cpp", tmp / "cpp.o", *flags)
    system.clang(SAMPLES / "c_thread.c", tmp / "c.o", *flags)
    compare("""order 123, box 42 7, inline 2 3, plugins 300, weak -1 1
bounds 1 1
features 314, overridden 2
common 4 0
thread 42 1049 thread text 0 argument
main 43 1049 thread text 0
destructor 3
destructor function
destructor in C""", program_output(system, tmp, "-pthread", SAMPLES / "features.c", tmp / "cpp.o", tmp / "c.o"))


def executable(system, tmp):
    """What the ELF loader of MiniOS relies on."""
    system.clang(SAMPLES / "features.cpp", tmp / "cpp.o")
    system.clang(SAMPLES / "c_thread.c", tmp / "c.o")
    program_output(system, tmp, "-g", SAMPLES / "features.c", tmp / "cpp.o", tmp / "c.o")
    text = system.run("llvm-readelf", "-hlW", tmp / "program", check=True)[1]
    segments = re.findall(r"^  (\w+) +(0x\w+) (0x\w+) 0x\w+ (0x\w+) (0x\w+) ([RWE ]{3}) (0x\w+)", text, re.M)
    if "EXEC (" not in text or "INTERP" in text or "DYNAMIC" in text:
        raise Failure("not a static executable\n" + text)
    if [s[0] for s in segments] != ["LOAD", "LOAD", "LOAD", "TLS", "GNU_STACK"]:
        raise Failure("unexpected segments\n" + text)
    if [s[5] for s in segments[:3]] != ["R  ", "R E", "RW "]:
        raise Failure("unexpected permissions\n" + text)
    end = 0
    for _, offset, address, in_file, in_memory, _, align in segments[:3]:
        offset, address, in_file, in_memory = (int(v, 16) for v in (offset, address, in_file, in_memory))
        if offset % 4096 or address % 4096 or address < end or int(align, 16) != 4096 or in_file > in_memory:
            raise Failure("bad alignment or order\n" + text)
        end = address + in_memory
    if int(segments[0][2], 16) != 0x400000 or int(segments[0][1], 16) != 0:
        raise Failure("the first segment must start with the ELF header at 0x400000\n" + text)
    size = (tmp / "program").stat().st_size
    system.compile("-s", "-o", tmp / "program", SAMPLES / "features.c", tmp / "cpp.o", tmp / "c.o",
                   system.personality, check=True)
    sections = system.run("llvm-readelf", "-SW", tmp / "program", check=True)[1]
    if ".symtab" in sections or (tmp / "program").stat().st_size >= size:
        raise Failure("-s does not remove the symbols\n" + sections)


def options(system, tmp):
    def tcc(*arguments, stdin="", status=0):
        actual, text = system.compile(*arguments, cwd=tmp, stdin=stdin)
        if actual != status:
            raise Failure(f"tcc {' '.join(map(str, arguments))}: exit status {actual}\n{text}")
        return text.replace("\r", "")
    link = system.personality
    main = "#include <stdio.h>\n#include <stdlib.h>\nint main(int argc, char **argv)\n{\n" \
        "    char line[80] = \"\";\n    fgets(line, sizeof(line), stdin);\n" \
        "    printf(\"%d %s %s %s\", argc, argv[0], argc > 1 ? argv[1] : \"-\", line);\n" \
        "    if (argc > 2) abort();\n    return argc;\n}\n"
    (tmp / "args.c").write_text(main)
    compare("2 args.c one input", tcc(link, "-run", "args.c", "one", stdin="input\n", status=2))
    compare("args.c: Aborted", tcc(link, "-run", "args.c", "one", "two", stdin="input", status=134))
    compare("1 - - ", tcc(link, "-run", "-", stdin=main, status=1))
    (tmp / "double.c").write_text("#include \"double.h\"\nint twice(int x) { return x * FACTOR; }\n")
    (tmp / "other.c").write_text("int missing(int); int other(int x) { return missing(x); }\n")
    (tmp / "main.c").write_text("int twice(int); int main(void) { return twice(21); }\n")
    (tmp / "include").mkdir()
    (tmp / "include/double.h").write_text("#ifndef FACTOR\n#define FACTOR 2\n#endif\n")
    tcc("-c", "double.c", "other.c", "-Iinclude", "-MD")
    compare("double.o: \\\n  double.c \\\n  include/double.h", (tmp / "double.d").read_text())
    system.run(system.tcc, "-ar", "rcs", "libtwo.a", "double.o", "other.o", cwd=tmp, check=True)
    tcc("-o", "a", "main.c", "-L.", "-ltwo", "-lm", "-static", link)
    compare("42", str(system.run(tmp / "a")[0]))
    tcc("-r", "-o", "both.o", "main.c", "double.c", "-Iinclude", "-DFACTOR=3")
    tcc("-o", "b", "both.o", link, "-Wl,-image-base=800000")
    compare("63", str(system.run(tmp / "b")[0]))
    compare("0x800000", hex(int(re.search(r"LOAD +0x0+ (0x\w+)", system.run("llvm-readelf", "-lW", tmp / "b")[1])[1], 16)))
    text = tcc("-E", "double.c", "-Iinclude")
    if '# 1 "double.c"' not in text or "return x * 2;" not in text:
        raise Failure("tcc -E: " + text)
    if "#define __minios__ 1" not in tcc("-E", "-dM", "-") or "MiniOS" not in tcc("-v", "-c", "main.c"):
        raise Failure("tcc -dM or -v")
    assembler = ".globl main\nmain:\n#ifdef __x86_64__\n mov $5, %rax\n#else\n mov $5, %eax\n#endif\n ret\n"
    (tmp / "start.S").write_text(assembler)
    tcc("-o", "c", "start.S", link)
    compare("5", str(system.run(tmp / "c")[0]))


def errors(system, tmp):
    """Messages, line numbers, exit status."""
    other = "x86_64" if system.arch == "i686" else "i686"
    (tmp / "inner.h").write_text("#pragma once\nstruct S { int a; };\n#define BAD(x) x.missing\n")
    linux_run.Builder(other).compile(SAMPLES / "c_thread.c", tmp / "foreign.o")
    system.clang(SAMPLES / "c_thread.c", tmp / "object.o")
    (tmp / "nonsense.o").write_text("this is text\n")
    cases = [
        ("int main(void)\n{\n    return x;\n}\n", "test.c:3: error: 'x' undeclared"),
        ("int main(void)\n{\n    int a = 1\n    return a;\n}\n", "test.c:4: error: ';' expected (got \"return\")"),
        ("#include \"inner.h\"\n\nint f(struct S s)\n{\n    return\n        BAD(s);\n}\n",
         "test.c:6: error: field not found: missing"),
        ("#include \"nothing.h\"\n", "test.c:1: error: include file 'nothing.h' not found"),
        ("int f(int);\n/* a\n comment */ int \\\n g(void) { return f(1, 2); }\n",
         "test.c:4: error: too many arguments to function"),
        ("#if 1\nint x;\n", "test.c:2: error: missing #endif"),
        ("#error out of coffee\n", "test.c:1: error: #error out of coffee"),
        ("int f(void) { char *s = 5; return *s; }\n",
         "test.c:1: warning: assignment makes pointer from integer without a cast"),
        ("int f(void) {}\n", "test.c:1: warning: function might return no value: 'f'"),
        ("int f(int a) { return g(a); }\n", "test.c:1: warning: implicit declaration of function 'g'"),
        ("# 100 \"generated.y\"\nint f(void) { return 1 +; }\n", "generated.y:100: error: identifier expected"),
        ("void f(void) { __asm__(\"nop\\nwrong %eax\"); }\n", None),
        ("_Atomic int a;\n", "test.c:1: error: '_Atomic' is not supported"),
        ("void f(void)\n{\n    _Thread_local int a;\n}\n",
         "test.c:3: error: 'a' cannot be thread-local, only variables with static storage can"),
        ("_Thread_local int f(void);\n",
         "test.c:1: error: 'f' cannot be thread-local, only variables with static storage can"),
        ("int f(_Thread_local int a);\n", "test.c:1: error: a parameter cannot be thread-local"),
        ("struct s { _Thread_local int a; };\n", "test.c:1: error: invalid type for 'a'"),
        ("extern int a;\n_Thread_local int a;\n",
         "test.c:2: error: 'a' is thread-local in only one of its declarations"),
        ("_Thread_local int a;\nint *p = &a;\n", "test.c:2: error: initializer element is not constant"),
    ]
    for source, expected in cases:
        (tmp / "test.c").write_text(source)
        status, text = system.compile("-Wall", "-c", "test.c", cwd=tmp)
        if expected is None:
            if not status or "unknown opcode" not in text and "wrong" not in text:
                raise Failure(text)
            continue
        compare(f"{int(': error' in expected)} {expected}", f"{status} {text}")
    (tmp / "test.c").write_text("int gone(void); extern int lost; int main(void) { return gone() + lost; }\n")
    for arguments, expected in (
        (["test.c"], "tcc: error: undefined symbol 'gone', used in 'main'\ntcc: error: undefined symbol 'lost', used in 'main'"),
        (["-c", "none.c"], "tcc: error: file 'none.c' not found"),
        (["object.o", "object.o"], "".join(f"object.o: error: '{name}' defined twice\n" for name in
                                           ("add_common", "clang_common", "c_thread_number"))),
        (["foreign.o"], "foreign.o: error: invalid object file"),
        (["nonsense.o"], "nonsense.o: error: not an object file or library"),
        (["-lnone", "object.o"], "tcc: error: library 'none' not found"),
        (["-shared", "test.c"], "tcc: error: -shared: MiniOS has no shared libraries"),
        (["object.o"], "tcc: error: undefined symbol 'main', used in '__libc_start'"),
    ):
        status, text = system.compile("-o", "out", *arguments, cwd=tmp)
        compare(f"1 {expected}", f"{status} {text}")
        if (tmp / "out").exists():
            raise Failure(f"{arguments}: wrote a program in spite of errors")
    status, text = system.compile("-o", tmp / "none/out", "-nostdlib", "-xa", "-", stdin=".globl _start\n_start: nop\n")
    compare(f"1 tcc: error: could not write '{tmp}/none/out': No such file or directory", f"{status} {text}")


def example(system, tmp, name):
    """A program of /Developer/examples: the same output with clang and tcc, and the expected one."""
    source = system.developer / "examples/c" / name
    sources = sorted(source.glob("*.c")) if source.is_dir() else [source.with_suffix(".c")]
    objects = []
    for file in sources:
        objects.append(system.clang(file, tmp / f"{file.stem}.o", "-Werror"))
    data = HERE / "examples"
    stdin = (data / f"{name}.in").read_text(encoding="utf-8") if (data / f"{name}.in").exists() else ""
    expected = (data / f"{name}.txt").read_text(encoding="utf-8")
    for files in (objects, sources):
        text = system.compile("-Wall", "-o", tmp / "program", *files, system.personality, check=True)[1]
        if text:
            raise Failure(text)
        compare(expected, system.run(tmp / "program", cwd=tmp, stdin=stdin)[1])


def example_messages(system, tmp):
    """The JSON formatter names the place of mistakes; system.c starts."""
    examples = system.developer / "examples/c"
    system.compile("-o", tmp / "json", examples / "json.c", system.personality, check=True)
    for text, message in (
        ("[1, 2,\n 3,]", "2:4: a value is missing here"), ('{"a" 1}', "1:6: expected ':' after \"a\""),
        ('{"a":1,}', "1:8: expected a name in quotes"), ("[1 2]", "1:4: expected ',' or ']'"),
        ('"abc', "1:5: the string has no end"), ("", "1:1: a value is missing at the end"),
        ("1 2", "1:3: unexpected text after the value"), ("[01]", "1:2: bad number"),
        ('"\\q"', "1:3: unknown escape sequence"), ('"\\u12"', "1:5: \\u needs four hexadecimal digits"),
        ("1e999", "1:1: the number is too large"), ("[" * 201 + "]" * 201, "1:201: more than 200 levels"),
    ):
        compare(f"1 input:{message}", "{} {}".format(*system.run(tmp / "json", stdin=text)))
    compare('0 [1,{"a":"b"}]', "{} {}".format(*system.run(tmp / "json", "-c", stdin='[ 1, {"a" : "b"} ]')))
    # The Linux personality has no list of processes: system.c stops after the first part.
    text = program_output(system, tmp, examples / "system.c", status=1)
    if f"system: {os.strerror(errno.ENOSYS)}\n" not in text or "MiniOS linux-test" not in text:
        raise Failure(text)


def compiles_lua(system, tmp):
    sources = [p for p in sorted((PORTS / "lua/src").glob("*.c")) if p.name != "luac.c"]
    system.compile("-o", tmp / "lua", "-DLUA_USE_POSIX", *sources, system.personality, "-lm", check=True)
    for name in ("language", "library"):
        compare(f"{name} ok", system.run(tmp / "lua", HERE / f"lua/{name}.lua", cwd=tmp, check=True)[1])


def compiles_itself(system, tmp):
    """tcc compiled by itself compiles the same tcc again."""
    names = [f"tcc/{n}.c" for n in ("tcc", "libtcc", "tccpp", "tccgen", "tccelf", "tccasm", f"{system.cpu}-gen",
                                    f"{system.cpu}-link", "i386-asm")]
    arguments = ["-DONE_SOURCE=0", f"-DTCC_TARGET_{system.cpu.upper()}", f"-I{PORTS}/tcc-minios", f"-I{PORTS}/tcc",
                 *(PORTS / n for n in names), *sorted((PORTS / "tcc-minios").glob("*.c")), system.personality]
    system.compile("-o", tmp / "tcc2", *arguments, check=True)
    system.run(tmp / "tcc2", f"-B{system.developer}/lib", "-o", tmp / "tcc3", *arguments, check=True)
    if (tmp / "tcc2").read_bytes() != (tmp / "tcc3").read_bytes():
        raise Failure("the second and the third generation differ")


def other_cases(system):
    yield "headers", lambda tmp: each_header(system, tmp)
    yield "layouts", lambda tmp: layouts(system, tmp)
    yield "language", lambda tmp: language(system, tmp)
    yield "abi", lambda tmp: abi(system, tmp)
    yield "thread-local", lambda tmp: thread_local(system, tmp)
    for flags in ([], ["-fPIE"], ["-O0", "-fcommon"]):
        yield "features" + "".join(flags), lambda tmp, flags=flags: features(system, tmp, flags)
    yield "executable", lambda tmp: executable(system, tmp)
    yield "options", lambda tmp: options(system, tmp)
    yield "errors", lambda tmp: errors(system, tmp)
    for name in EXAMPLES:
        yield f"examples/{name}", lambda tmp, name=name: example(system, tmp, name)
    yield "examples/messages", lambda tmp: example_messages(system, tmp)
    yield "compiles-lua", lambda tmp: compiles_lua(system, tmp)
    yield "compiles-itself", lambda tmp: compiles_itself(system, tmp)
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
    sys.stdout.reconfigure(errors="backslashreplace")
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
