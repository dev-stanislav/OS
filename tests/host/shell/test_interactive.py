"""Programs on a terminal: line editor, history, completion and jobs of the
shell, less, edit and top.  Keys go in, and the results are read from the
screen output or from the files that appear."""
import os
import re

from common import SANITIZER, Terminal

UP, DOWN, RIGHT, LEFT = "\033[A", "\033[B", "\033[C", "\033[D"
HOME, END, DELETE = "\033[H", "\033[F", "\033[3~"
CTRL_LEFT, CTRL_HOME, CTRL_END = "\033[1;5D", "\033[1;5H", "\033[1;5F"
PASTE, PASTED = "\033[200~", "\033[201~"


def ctrl(letter):
    return chr(ord(letter) & 31)


class Shell(Terminal):
    def __init__(self, suite, cwd, **env):
        environment = {"PS1": "READY> ", "HOME": cwd, "PATH": "/usr/bin:/bin"}
        environment.update(env)
        super().__init__(suite, ["sh"], cwd=cwd, env=environment)
        self.ready = self.wait("READY> ")

    def line(self, keys):
        """Type a line; the next prompt shows that it is done."""
        self.quiet(0.03)
        self.seen = b""
        self.send(keys + "\r")
        return self.wait(r"\n[^\n]*READY> ")


def written(path):
    try:
        with open(path, encoding="utf-8", newline="") as f:
            return f.read()
    except OSError:
        return None


# (name, keys, what the command writes into the file "out")
EDITING = [
    ("insert in the middle", "echo ac >out" + CTRL_LEFT + CTRL_LEFT + RIGHT + "b", "abc\n"),
    ("backspace and delete", "echo abXc >out" + CTRL_LEFT * 2 + RIGHT * 3 + "\x7f" + LEFT + DELETE, "ac\n"),
    ("home and end", "cho a >o" + HOME + "e" + END + "ut", "a\n"),
    ("Ctrl-A, Ctrl-K, Ctrl-Y", "abc" + ctrl("a") + ctrl("k") + "echo " + ctrl("y") + ctrl("y") + " >out", "abcabc\n"),
    ("Ctrl-U", "rubbish" + ctrl("u") + "echo ok >out", "ok\n"),
    ("Ctrl-W", "echo one two three" + ctrl("w") * 2 + ">out", "one\n"),
    ("letters of several bytes", "echo приві >out" + CTRL_LEFT * 2 + RIGHT * 5 + "т" + LEFT * 2 + "\x7f" + "В", "приВіт\n"),
    ("history", UP + UP + DOWN + HOME + DELETE * 4 + "printf %s", "приВіт"),
    ("search in the history", ctrl("r") + "rubb" + ctrl("g") + ctrl("r") + "one", "one\n"),
    ("a pasted text", PASTE + "echo first >out\necho second >>out\n" + PASTED, "first\nsecond\n"),
    ("two lines", "echo 'a\rb' >out", "a\nb\n"),
    ("end of the input inside", "echo x" + ctrl("d") + " >out", "x\n"),
    ("completion of a file", "cat uniq\t>out", "contents\n"),
    ("completion with special characters", "cat with\t>out", "spaced\n"),
    ("completion of a directory", "cat dir/ins\t>out", "inside\n"),
    ("completion of a common part", "echo two-\ta >out", "two-parts-a\n"),
    ("completion of a command", "ech\tok >out", "ok\n"),
    ("completion of a variable", "LONGNAME=v; echo $LONGN\t>out", "$\n"),
]


def test_editing(suite):
    d = suite.directory()
    os.mkdir(os.path.join(d, "dir"))
    for name, text in (("uniquefile", "contents\n"), ("with space (1)", "spaced\n"), ("dir/inside", "inside\n"),
                       ("two-parts-a", ""), ("two-parts-b", "")):
        with open(os.path.join(d, name), "w", encoding="ascii") as f:
            f.write(text)
    out = os.path.join(d, "out")
    sh = Shell(suite, d)
    suite.check("interactive prompt", sh.ready, repr(sh.output))
    for name, keys, expected in EDITING:
        if "$LONG" in keys:                             # the variable has to exist first
            sh.line("LONGNAME=value")
            keys, expected = "echo $LONGN\t>out", "value\n"
        if os.path.exists(out):
            os.unlink(out)
        done = sh.line(keys)
        sh.quiet(0.05)
        suite.check("interactive " + name, done and written(out) == expected, "%r\n%r" % (written(out), sh.output[-600:]))
    sh.send("half a line" + ctrl("c"))
    suite.check("interactive Ctrl-C drops the line", sh.wait("READY> ") and sh.line("echo $? >out") and written(out) == "130\n",
                "%r %r" % (written(out), sh.output[-300:]))
    sh.send(ctrl("d"))
    suite.check("interactive Ctrl-D ends the shell", sh.finish() == 0 and not SANITIZER.search(sh.output), repr(sh.output[-2000:]))
    sh = Shell(suite, d)
    sh.line(UP + UP)
    history = [n for n in os.listdir(d) if "history" in n]
    suite.check("interactive history file", history and "completion" not in written(os.path.join(d, history[0])) and
                "uniquefile" in written(os.path.join(d, history[0])), str(history))
    suite.check("interactive history is private", os.stat(os.path.join(d, history[0])).st_mode & 0o77 == 0)
    sh.send("exit 3\r")
    suite.check("interactive exit status", sh.finish() == 3)


def test_jobs(suite):
    d = suite.directory()
    sh = Shell(suite, d)

    def step(name, keys, pattern):
        sh.quiet(0.03)
        sh.seen = b""
        sh.send(keys)
        suite.check("interactive " + name, sh.wait(pattern), repr(sh.output[-500:]))
    step("a program in the foreground", "sleep 100\r", r"sleep 100[^\n]*\r\n")
    sh.quiet()
    step("Ctrl-C stops it", ctrl("c"), r"READY> ")
    step("its status", "echo =$?=\r", r"=130=.*READY> ")
    sh.send("sleep 100\r")
    sh.quiet()
    step("Ctrl-Z", ctrl("z"), r"(?i)stopped.*sleep 100.*READY> ")
    step("bg", "bg\r", r"sleep 100.*READY> ")
    step("jobs", "jobs\r", r"(?i)running\s+sleep 100.*READY> ")
    step("fg", "fg\r", r"\n[^\n]*sleep 100")
    sh.quiet()
    step("Ctrl-C after fg", ctrl("c"), r"READY> ")
    step("no jobs left", "jobs; echo =end=\r", r"\r\n=end=.*READY> ")
    step("a job in the background", "sleep 0.2 &\r", r"\[1\].*READY> ")
    sh.quiet(0.4)
    step("the message about its end", "\r", r"(?i)done.*sleep 0\.2.*READY> ")
    step("a stopped pipeline", "sleep 100 | cat\r", r"\n")
    sh.quiet()
    step("Ctrl-Z for a pipeline", ctrl("z"), r"(?i)stopped.*READY> ")
    step("kill %1", "kill %1; wait; echo =gone=\r", r"\r\n.*=gone=.*READY> ")
    step("reading from the terminal", "read x; echo =$x=\r", r"\n")
    step("read got the line", "typed\r", r"=typed=.*READY> ")
    sh.send("sleep 100\r")
    sh.quiet()
    sh.send(ctrl("z"))
    sh.wait("READY> ")
    step("exit with stopped jobs warns", "exit\r", r"(?i)stopped.*READY> ")
    sh.send("exit\r")
    suite.check("interactive the second exit", sh.finish() is not None and not SANITIZER.search(sh.output))


def screen(data, rows=24, cols=80):
    """The picture that the output of a full-screen program leaves."""
    text = data.decode(errors="replace")
    lines = [[" "] * cols for _ in range(rows)]
    y = x = 0
    for part in re.finditer(r"\033\[([?\d;]*)([a-zA-Z])|\033.|\r|\n|\t|[^\033\r\n\t]", text):
        code, letter = part.group(1), part.group(2)
        if letter == "H":
            numbers = [int(n or 1) for n in (code or "1;1").split(";")] + [1]
            y, x = min(numbers[0], rows) - 1, min(numbers[1], cols) - 1
        elif letter == "K":
            lines[y][x:] = [" "] * (cols - x)
        elif letter == "J":
            for line in range(rows) if code == "2" else range(y + 1, rows):
                lines[line] = [" "] * cols
            if code != "2":
                lines[y][x:] = [" "] * (cols - x)
        elif part.group() == "\r":
            x = 0
        elif part.group() == "\n":
            if y == rows - 1:
                lines = lines[1:] + [[" "] * cols]
            y = min(y + 1, rows - 1)
        elif not letter and part.group()[0] != "\033" and x < cols:
            lines[y][x] = part.group()
            x += 1
    return ["".join(line).rstrip() for line in lines]


def test_less(suite):
    d = suite.directory()
    with open(os.path.join(d, "text"), "w", encoding="utf-8") as f:
        f.write("".join("line %d\n" % n for n in range(1, 101)) + "Привіт last\n")
    t = Terminal(suite, ["less", "text"], cwd=d)

    def press(name, keys, first, last=None):
        t.send(keys)
        t.quiet(0.1)
        picture = screen(t.output)
        suite.check("interactive less " + name, picture[0] == first and (last is None or picture[22] == last),
                    "\n".join(picture))
    press("first page", "", "line 1", "line 23")
    press("Space", " ", "line 24", "line 46")
    press("Down", DOWN + "j", "line 26")
    press("b", "b", "line 3")
    press("G", "G", "line 79", "Привіт last")
    press("stays at the end", " " + DOWN, "line 79")
    press("g", "g", "line 1")
    press("50g", "50g", "line 50")
    press("search", "/line 7\r", "line 70")
    press("n", "nn", "line 72")
    press("N", "N", "line 71")
    press("search backwards", "?LINE 12$\r", "line 71")
    press("small letters find both", "?привіт\r", "line 71")
    press("search with an expression", "g/^l.*9{2}$\r", "line 99")
    t.send("/nothing like this\r")
    t.quiet(0.1)
    suite.check("interactive less not found", "not found" in screen(t.output)[23], screen(t.output)[23])
    t.send("q")
    suite.check("interactive less q", t.finish() == 0 and t.output.endswith(b"\033[?1049l\033[?25h") and
                not SANITIZER.search(t.output), repr(t.output[-2000:]))
    # A pipe: keys come from /dev/tty, and endless input is no problem.
    t = Terminal(suite, ["sh", "-c", "yes endless | %s" % suite.program("less")], env={"PATH": "/usr/bin:/bin"})
    t.quiet(0.2)
    suite.check("interactive less with endless input", screen(t.output)[0] == "endless", "\n".join(screen(t.output)))
    t.send("q")
    suite.check("interactive less ends the pipe", t.finish() == 0)
    suite.expect("interactive less without a terminal", suite.run(["less"], data="plain\n"), "plain\n")


def test_edit(suite):
    d = suite.directory()
    path = os.path.join(d, "text")

    def session(name, before, keys, after, status=0):
        if os.path.exists(path):
            os.unlink(path)
        if before is not None:
            with open(path, "w", encoding="utf-8", newline="") as f:
                f.write(before)
            os.chmod(path, 0o640)
        t = Terminal(suite, ["edit", "text"], cwd=d)
        t.quiet(0.1)
        for part in keys if isinstance(keys, tuple) else (keys,):
            t.send(part)
            t.quiet(0.05)
        end = t.finish(5)
        good = end == status and written(path) == after and not SANITIZER.search(t.output)
        suite.check("interactive edit " + name, good, "%s %r\n%s" % (end, written(path), "\n".join(screen(t.output))))
        suite.check("interactive edit %s: no temporary files" % name, set(os.listdir(d)) <= {"text"}, str(os.listdir(d)))
        return t
    save = ctrl("s") + ctrl("q")
    session("a new file", None, "Hello\rworld" + save, "Hello\nworld\n")
    session("an existing file", "one\ntwo\n", DOWN + END + "!" + save, "one\ntwo!\n")
    suite.check("interactive edit keeps permissions", os.stat(path).st_mode & 0o777 == 0o640)
    session("a file without a last newline", "one", "x" + save, "xone")
    session("Windows line ends", "a\r\nb\r\n", "x" + save, "xa\r\nb\r\n")
    session("joining lines", "one\ntwo\n", DOWN + "\x7f" + CTRL_END + "\x7f" + HOME + DELETE + save, "netw\n")
    session("letters of several bytes", "привіт\n", END + "\x7f" + HOME + RIGHT + DELETE + "日" + save, "п日иві\n")
    session("undo and redo", "abc\n", "xyz " + END + "\rnew" + ctrl("z") * 2 + ctrl("y") + save, "xyz abc\n\n")
    session("undo up to the saved text", "abc\n", "q" + ctrl("z") + ctrl("q"), "abc\n")
    session("cut and insert", "1\n2\n3\n4\n", ctrl("k") * 2 + DOWN + ctrl("v") + save, "3\n1\n2\n4\n")
    session("indentation", "  a\n", END + "\rb" + save, "  a\n  b\n")
    session("find", "a b\nc Needle\n", (ctrl("f"), "needle\r", "X", save), "a b\nc XNeedle\n")
    session("replace all", "aa b\nab\n", (ctrl("r"), "a\r", "xy\r", "a", save), "xyxy b\nxyb\n")
    session("replace some", "a a a\n", (ctrl("r"), "a\r", "aa\r", "y", "n", "y", save), "aa a aa\n")
    session("quit without saving", "abc\n", ("x" + ctrl("q"), "n"), "abc\n")
    session("quit with saving", "abc\n", ("x" + ctrl("q"), "y"), "xabc\n")
    session("pasting", "", PASTE + "  a\n  b" + PASTED + save, "  a\n  b\n")
    session("go to a line", "1\n2\n3\n", (ctrl("g"), "3\r", "x", save), "1\n2\nx3\n")
    session("long lines", "x" * 300 + "\n", END + "end" + HOME + "start" + save, "start" + "x" * 300 + "end\n")
    t = session("the picture", "one\n\ttab\n", ctrl("q"), "one\n\ttab\n")
    picture = screen(t.output.split(b"\033[?2004l")[0])
    suite.check("interactive edit line numbers", picture[0] == "  1 one" and picture[1] == "  2     tab" and
                "line 1 of 2" in picture[22], "\n".join(picture))
    # Another program changed the file meanwhile.
    t = Terminal(suite, ["edit", "text"], cwd=d)
    t.quiet(0.1)
    with open(path, "w", encoding="ascii") as f:
        f.write("changed\n")
    os.utime(path, (1, 1))
    t.send("x" + ctrl("s"))
    good = t.wait("changed by another program")
    t.send("n" + ctrl("q"))
    t.wait("Save the changes")
    t.send("n")
    suite.check("interactive edit warns about foreign changes", good and t.finish() == 0 and written(path) == "changed\n")
    # The terminal disappears: the text is kept.
    t = Terminal(suite, ["edit", "text"], cwd=d)
    t.quiet(0.1)
    t.send("precious ")
    t.quiet(0.1)
    os.kill(t.pid, 15)
    t.finish()
    suite.check("interactive edit rescues the text", written(path + ".rescue") == "precious changed\n")


def test_top(suite):
    t = Terminal(suite, ["top", "-d", "0.2"])
    t.quiet(0.1)
    picture = screen(t.output)
    suite.check("interactive top", picture[0].startswith("top - ") and picture[4].lstrip().startswith("PID USER") and
                "sh" in picture[5], "\n".join(picture))
    t.send("N")
    t.quiet(0.1)
    suite.check("interactive top sorted by number", "init" in screen(t.output)[5], "\n".join(screen(t.output)))
    t.send("q")
    suite.check("interactive top q", t.finish() == 0 and not SANITIZER.search(t.output))


def test_stty(suite):
    t = Terminal(suite, ["sh", "-c", "%(p)s size; %(p)s -echo intr ^X; %(p)s -a; %(p)s sane; %(p)s -a"
                         % {"p": suite.program("stty")}])
    t.finish()
    text = t.output.decode()
    suite.check("interactive stty", text.startswith("24 80\r\n") and "intr = ^X" in text and "\n-echo " in text and
                re.search(r"intr = \^C(.|\n)*\necho ", text), text)


def run(suite):
    if not suite.wanted("interactive"):
        return
    for part in (test_editing, test_jobs, test_less, test_edit, test_top, test_stty):
        part(suite)
