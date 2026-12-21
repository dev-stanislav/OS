"""Programming inside MiniOS: the C compiler (tcc, cc) and Lua, from the
examples in /Developer to programs written at the shell.

The compiler itself is tested much more thoroughly, but on Linux, by
userspace/ports/tests/run.py; this shows that the image contains all it needs
and that the kernel starts and protects the programs that it makes."""
import os
import re

KIND = "boot"
PROMPT = r"[#$] $"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXPECTED = os.path.join(ROOT, "userspace", "ports", "tests", "examples")
EXAMPLES = "/Developer/examples/c"

GREETING_H = """
#define TIMES 2
struct greeting { const char *text; int length; };
struct greeting greet(const char *name);
"""
GREETING_C = """
#include <stdio.h>
#include <string.h>
#include "greeting.h"
struct greeting greet(const char *name)
{
    static char text[64];
    int length = snprintf(text, sizeof(text), "Hi, %s!", name);
    return (struct greeting){ text, length };
}
"""
MAIN_C = """
#include <math.h>
#include <stdio.h>
#include "greeting.h"
int main(int argc, char **argv)
{
    for (int i = 0; i < TIMES; i++) {
        struct greeting g = greet(argv[argc - 1]);
        printf("%s %d %.3f\\n", g.text, g.length, sqrt(g.length));
    }
    return 3;
}
"""
MISTAKES_C = """/* line 1 */
#include <stdio.h>
int main(void)
{
    int x = 1;
    printf("%d\\n", x)
    return y;
}
"""
UNDECLARED_C = """#include <stdlib.h>
int main(void)
{
    exit(missing);
}
"""
UNDEFINED_C = """void elsewhere(void);
int main(void) { elsewhere(); return 0; }
"""
# Every access that a program must not have ends it with signal 11.
PROTECTED_C = """
#include <stdio.h>
#include <string.h>
static const int constant[4] = { 1, 2, 3, 4 };
static unsigned char data[16] = { 0xc3 };       /* the instruction "ret" */
int main(int argc, char **argv)
{
    unsigned char stack[16] = { 0xc3 };
    printf("%s\\n", argv[1]);
    fflush(stdout);
    if (!strcmp(argv[1], "code")) *(volatile char *)main = 1;
    if (!strcmp(argv[1], "constant")) *(volatile int *)&constant[1] = 1;
    if (!strcmp(argv[1], "string")) *(volatile char *)"text" = 1;
    if (!strcmp(argv[1], "data")) ((void (*)(void))data)();
    if (!strcmp(argv[1], "stack")) ((void (*)(void))stack)();
    if (!strcmp(argv[1], "null")) *(volatile int *)0 = 1;
    puts("still running");
    return 0;
}
"""
# Constructors, thread-local data, signals and large memory.
RUNTIME_C = """
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static int order;
static _Thread_local int own = 3;
static volatile sig_atomic_t caught;
static char zeros[300000];
__attribute__((constructor)) static void first(void) { order = 1; }
static void last(void) { puts("atexit"); }
static void handler(int number) { caught = number; }
static void *thread(void *unused) { errno = own = 5; return NULL; }
int main(void)
{
    pthread_t id;
    atexit(last);
    errno = 7;
    pthread_create(&id, NULL, thread, NULL);
    pthread_join(id, NULL);
    signal(SIGUSR1, handler);
    raise(SIGUSR1);
    char *memory = malloc(5000000);
    memset(memory, 1, 5000000);
    int sum = memory[4999999];
    for (size_t i = 0; i < sizeof(zeros); i++) sum += zeros[i];
    pid_t child = fork();
    if (!child) _exit(9);
    printf("constructor %d, errno %d %d, signal %d, sum %d\\n", order, errno, own, caught == SIGUSR1, sum);
    return 0;
}
"""
SCRIPT_LUA = """-- words of a file, sorted by their number
local count = {}
for line in io.lines(arg[1]) do
  for word in line:gmatch("%a+") do count[word:lower()] = (count[word:lower()] or 0) + 1 end
end
local words = {}
for word in pairs(count) do words[#words + 1] = word end
table.sort(words, function(a, b) return count[a] > count[b] or count[a] == count[b] and a < b end)
for i = 1, 3 do print(string.format("%-6s%3d", words[i], count[words[i]])) end
local file <close> = assert(io.open("list.txt", "w"))
file:write(table.concat(words, " "), "\\n")
"""

COMPILER = [
    ("tcc -v", r"tcc version \S+ .*MiniOS.*"),
    ("cc -Wall -o greeting main.c greeting.c && ./greeting you there; echo $?",
     r"Hi, there! 10 3\.162\nHi, there! 10 3\.162\n3"),
    ("cc -c main.c greeting.c && cc -o linked main.o greeting.o && ./linked you", r"(Hi, you! 8 2\.828\n?){2}"),
    ("tcc -ar rcs libgreeting.a greeting.o && cc -o archive main.c -L. -lgreeting && ./archive you | wc -l", r"\s*2"),
    ("cc -g -o greeting main.c greeting.c && ./greeting x | head -n 1", r"Hi, x! 6 2\.449"),
    ("echo 'TIMES + 1' | cc -E -DTIMES=4 - | tail -n 1", r"4 \+ 1"),
    ("cc mistakes.c; echo $?", r"mistakes\.c:7: error: ';' expected \(got \"return\"\)\n1"),
    ("cc undeclared.c; echo $?", r"undeclared\.c:4: error: 'missing' undeclared\n1"),
    ("cc undefined.c; echo $?", r"(?s)tcc: error: .*elsewhere.*\n1"),
    ("cc nosuchfile.c; echo $?", r"tcc: error: file 'nosuchfile\.c' not found\n1"),
    ("ls a.out nosuch.o", r"(ls: .*[Nn]o such file.*\n?){2}"),
    ("tcc -run %s/hello.c MiniOS" % EXAMPLES, r"Hello, MiniOS!"),
    ("tcc -run main.c greeting.c; echo $?", r"(?s).*error.*greet.*\n1"),
    ("echo '#include <stdio.h>\nint main(void) { return !puts(\"from the pipe\"); }' | tcc -run -", r"from the pipe"),
    ("(echo '#!/System/Commands/tcc -run'; cat %s/hello.c) > script; chmod +x script; ./script script" % EXAMPLES,
     r"Hello, script!"),
    ("ls /Temporary | grep -c tcc", r"0"),
]

LUA = [
    ("lua -v", r"Lua 5\.4\.\d.*"),
    ("lua -e 'print(2^53, 7 // 2, 7 / 2, 1 << 40, math.maxinteger)'",
     r"9\.007\d+e\+15\t3\t3\.5\t1099511627776\t9223372036854775807"),
    ("lua words.lua text.txt; cat list.txt", r"the +5\ndog +3\nfox +2\nthe dog fox .*"),
    ("luac -o words.luac words.lua && lua words.luac text.txt | head -n 1", r"the +5"),
    ("echo 'print(#arg, ...)' > a.lua; lua a.lua x 'y z'", r"2\tx\ty z"),
    ("lua -e 'error(\"stop\")'; echo $?", r"(?s)lua: \(command line\):1: stop\nstack traceback:\n.*\n1"),
    ("printf 'x = 1\\ny = = 2\\n' > b.lua; lua b.lua; echo $?", r"lua: b\.lua:2: unexpected symbol near '='\n1"),
    ("lua -e 'os.exit(4)'; echo $?", r"4"),
    ("lua -e 'print(os.execute(\"exit 3\"))'", r"nil\texit\t3"),
    ("lua -e 'local p = io.popen(\"echo one; echo two\"); print(p:read(\"n\", \"a\")); print(p:close())'",
     r"nil(\t\S*)?\n*(one\ntwo\n\n)?true\texit\t0"),
    ("lua -e 'print(os.date(\"%Y\") >= \"2024\", os.getenv(\"HOME\") ~= nil, os.tmpname():match(\"^/Temporary/\"))'",
     r"true\ttrue\t/Temporary/"),
    ("lua -e 'print(pcall(require, \"nosuch\"))' | head -n 1", r"false\tmodule 'nosuch' not found:"),
    ("lua -e 'local t = {} for i = 1, 200000 do t[i] = {i} end print(collectgarbage(\"count\") > 1000, #t)'",
     r"true\t200000"),
]


def shell(vm, timeout=60):
    vm.wait_serial(PROMPT, timeout)
    # No prompt for the further lines of a command: the harness looks for its
    # marks at the beginning of a line.
    run(vm, "PS1='# '; PS2=; mkdir -p /Temporary/work; cd /Temporary/work")


def run(vm, command, timeout=60, check=False):
    """vm.run(), then wait for the prompt: when the next command arrives earlier,
    its echo comes first and the mark follows the prompt in the same line."""
    output = vm.run(command, timeout, check)
    vm.wait_serial(PROMPT, timeout, vm.serial.rfind("\n@>"))
    return output


def system(context, name):
    return context.vm(name, initrd=context.initrd, memory=512, cmdline="console=ttyS0")


def write(vm, name, text):
    run(vm, "{ cat > %s <<'END'\n%s\nEND\n}" % (name, text.strip("\n")), check=True)


def check(vm, table):
    problems = []
    for command, pattern in table:
        output = run(vm, command)
        if not re.fullmatch(pattern, output):
            problems.append("%s\n   expected %s\n   got      %r" % (command, pattern, output[:500]))
    assert not problems, "%d of %d commands:\n%s" % (len(problems), len(table), "\n".join(problems))


def expected(name):
    with open(os.path.join(EXPECTED, name), encoding="utf-8") as file:
        return file.read().strip("\n")


def test_examples(context):
    """All programs in /Developer/examples compile without a warning and work."""
    with system(context, "toolchain-examples") as vm:
        shell(vm)
        programs = run(vm, "(cd %s; echo *.c calculator)" % EXAMPLES).split()
        for name in ("words", "json", "calculator"):
            write(vm, name + ".in", expected(name + ".in"))
        for program in programs:
            name = program.removesuffix(".c")
            sources = "%s/%s%s" % (EXAMPLES, program, "" if program.endswith(".c") else "/*.c")
            assert run(vm, "cc -Wall -o %s %s; echo $?" % (name, sources)) == "0", name
            if name == "system":
                continue
            source = name + ".in" if name in ("words", "json", "calculator") else "/dev/null"
            output = run(vm, "./%s < %s" % (name, source), 120)
            assert output == expected(name + ".txt"), "%s:\n%s" % (name, output)
        output = run(vm, "./system 100")
        for pattern in (r"^MiniOS \S+ on \S+ \(%s\)$" % context.arch, r"^processor: .+ MHz, \d+ CPU$",
                        r"^memory: \d+ MiB, \d+ MiB free", r"^\d+ processes, the largest:$",
                        r"system \(this program\)$", r"^child process: finished, \"answer\"$"):
            assert re.search(pattern, output, re.M), "%s in:\n%s" % (pattern, output)


def test_compiler(context):
    """Programs written at the shell, mistakes in them and the options of the compiler."""
    with system(context, "toolchain-compiler") as vm:
        shell(vm)
        for name, text in (("greeting.h", GREETING_H), ("greeting.c", GREETING_C), ("main.c", MAIN_C),
                           ("mistakes.c", MISTAKES_C), ("undeclared.c", UNDECLARED_C),
                           ("undefined.c", UNDEFINED_C), ("runtime.c", RUNTIME_C)):
            write(vm, name, text)
        check(vm, COMPILER)
        assert run(vm, "cc -o runtime runtime.c && ./runtime") == \
            "constructor 1, errno 7 3, signal 1, sum 1\natexit"
        # An ordinary user has all that is needed as well.
        assert run(vm, "su user -c 'cd /Users/Shared; cc -o hello %s/hello.c && ./hello && rm hello'"
                   % EXAMPLES) == "Hello, world!"


def test_protection(context):
    """Code and constants cannot be changed, data cannot be executed."""
    with system(context, "toolchain-protection") as vm:
        shell(vm)
        write(vm, "protected.c", PROTECTED_C)
        run(vm, "cc -o protected protected.c", check=True)
        assert run(vm, "./protected nothing") == "nothing\nstill running"
        for what in ("code", "constant", "string", "data", "stack", "null"):
            output = run(vm, "./protected %s; echo $?" % what)
            assert re.fullmatch(r"(?s)%s\n(.*\n)?139" % what, output), "%s: %r" % (what, output)
        assert run(vm, "echo fine") == "fine"


def test_lua(context):
    """Scripts, the interpreter's options and a conversation with it."""
    with system(context, "toolchain-lua") as vm:
        shell(vm)
        write(vm, "words.lua", SCRIPT_LUA)
        write(vm, "text.txt", expected("words.in"))
        check(vm, LUA)
        start = len(vm.serial)
        vm.send_serial("lua\n")
        vm.wait_serial(r"^Lua 5\.4.*\n(.*\n)*> $", 20, start)
        for line, answer in (("x = 6 * 7", r"> $"), ("x, _VERSION", r"^42\tLua 5\.4\n> $"),
                             ("for i = 1, 2 do", r"^>> $"), ("print(i) end", r"^1\n2\n> $"),
                             ("nofunction()", r"attempt to call a nil value \(global 'nofunction'\)(.*\n)+> $"),
                             ("os.exit()", PROMPT)):
            start = len(vm.serial) + len(line)
            vm.send_serial(line + "\n")
            vm.wait_serial(answer, 20, start)
        assert run(vm, "echo $?") == "0"
