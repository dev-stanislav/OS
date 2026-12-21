#!/usr/bin/env python3
"""Repository checks that need no build: `make lint`, also run by CI.

    tools/lint.py [--analyze] [--list]

  files      names that work on every platform, line ends, stray conflict marks,
             tabs, long lines, no keys or generated files under version control
  honesty    no unfinished work left in code (T O D O and friends)
  abi        system call numbers are unique; structures of include/minios and
             include/luma have the same layout on i686 and x86_64
  manifests  app.json, *.lang and other JSON files are well formed
  docs       relative links in Markdown files exist
  python     all scripts compile
  analyze    (--analyze) the clang static analyser on our C sources

A line containing "lint: allow" is exempt from the text checks.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = (".c", ".h", ".cpp", ".asm", ".py", ".ld", ".mk")
# The frozen 0.1 kernel and code of other projects keep their own style.
OLD = ("kernel/src/", "kernel/boot/", "kernel/Makefile", "kernel/minios.")
WORDS = re.compile(r"\b(TODO|FIXME|XXX|HACK|TBD)\b|\bnot (yet )?implemented\b|\blorem ipsum\b", re.I)  # lint: allow
SECRETS = re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY|\bgh[pousr]_[A-Za-z0-9]{30,}|\bAKIA[0-9A-Z]{16}\b"
                     r"|\bxox[bp]-[0-9A-Za-z-]{20,}|\bsk-[A-Za-z0-9_-]{32,}")
GENERATED = re.compile(r"(^|/)(__pycache__|build|\.vscode|\.idea)/|\.(o|a|d|pyc|elf|iso|img|log)$")
problems = []


def report(path, line, text):
    problems.append("%s:%s: %s" % (path, line, text) if line else "%s: %s" % (path, text))


def tracked_files():
    out = subprocess.run(["git", "ls-files", "-z"], cwd=ROOT, stdout=subprocess.PIPE, check=True).stdout
    return [name for name in out.decode("utf-8").split("\0") if name and os.path.isfile(os.path.join(ROOT, name))]


def vendored_directories(files):
    """A directory with its own licence file holds third-party code."""
    found = {os.path.dirname(f) + "/" for f in files
             if re.match(r"(LICEN[SC]E|COPYING|COPYRIGHT)([.-].*)?$", os.path.basename(f)) and "/" in f}
    recorded = read("THIRD_PARTY.md").decode("utf-8")
    for directory in sorted(found):
        parts = directory.rstrip("/").split("/")
        if not any("`%s`" % "/".join(parts[:n]) in recorded for n in range(1, len(parts) + 1)):
            report(directory, 0, "third-party code missing from THIRD_PARTY.md")
    return tuple(found)


def read(path):
    with open(os.path.join(ROOT, path), "rb") as handle:
        return handle.read()


def check_files(files, vendored):
    seen = {}
    for path in files:
        if re.search(r'[:*?"<>|\\]|[ .]$|(^|/)(con|prn|aux|nul|com\d|lpt\d)(\.|/|$)', path, re.I):
            report(path, 0, "file name does not work on Windows")
        if len(path) > 180:
            report(path, 0, "path too long")
        other = seen.setdefault(path.lower(), path)
        if other != path:
            report(path, 0, "differs from %s only in case" % other)
        if GENERATED.search(path) and not path.startswith(OLD) and not path.startswith("tests/host/"):
            report(path, 0, "generated file under version control")
        if not path.endswith(SOURCE + (".md", ".json", ".cfg", ".yml", ".lang", ".svg", ".manifest")):
            continue
        data = read(path)
        if SECRETS.search(data.decode("utf-8", "replace")) and path != "tools/lint.py":
            report(path, 0, "looks like a secret key")
        if path.startswith(OLD) or path.startswith(vendored):
            continue
        if b"\r" in data:
            report(path, 0, "CR line ends")
        try:
            text = data.decode("utf-8")
        except UnicodeDecodeError:
            report(path, 0, "not UTF-8")
            continue
        if text and not text.endswith("\n"):
            report(path, 0, "no newline at the end")
        if re.search(r"origin: |From musl |Copyright \(c\)", text):
            continue                                    # adapted from another project
        code = path.endswith(SOURCE)
        wide = "enerated by" in text[:400] or path.startswith("tools/assets/")      # data tables
        test = path.startswith("tests/")            # scripts and expected output are kept as they are
        for number, line in enumerate(text.split("\n"), 1):
            if re.match(r"(<{7}|>{7}) ", line):
                report(path, number, "merge conflict mark")
            if "lint: allow" in line or not code:
                continue
            if "\t" in line and not test and not path.endswith((".mk", ".asm")):
                report(path, number, "tab character")
            if line != line.rstrip() and not test:
                report(path, number, "trailing blanks")
            limit = 180 if test else 130
            if len(line) > limit and not wide:
                report(path, number, "line longer than %d characters" % limit)
            found = WORDS.search(line)
            if found:
                report(path, number, "unfinished work: " + found.group(0))


def record_layouts(header, target, scratch):
    """{record name: normalised field offsets} as seen by clang for `target`."""
    source = os.path.join(scratch, "probe.c")
    with open(source, "w") as out:
        out.write('#include "%s"\n' % header)
    command = ["clang", "--target=" + target, "-std=gnu11", "-nostdinc", "-fsyntax-only",
               "-Xclang", "-fdump-record-layouts-complete", "-Iinclude", "-isystem",
               subprocess.run(["clang", "-print-resource-dir"], stdout=subprocess.PIPE,
                              check=True).stdout.decode().strip() + "/include", source]
    result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode:
        report(header, 0, "does not compile alone for %s:\n%s" % (target, result.stderr.decode()))
        return {}
    layouts, name, body = {}, None, []
    for line in result.stdout.decode().split("\n"):
        if line.startswith("*** Dumping AST Record Layout"):
            name, body = None, []
        elif re.match(r"\s*0 \| (struct|union) \S+", line) and name is None:
            name = line.split("|", 1)[1].strip()
            body = []
        elif name and "|" in line:
            # Offsets, types and the total size count; i686 aligns 64-bit
            # integers to 4 bytes, which is harmless while offsets agree.
            line = re.sub(r"\s+", " ", re.sub(r", (nv)?align=\d+", "", line)).strip()
            body.append(line)
            layouts[name] = body
    return layouts


def check_abi():
    numbers = {}
    with open(os.path.join(ROOT, "include/minios/syscall.h"), encoding="utf-8") as header:
        for match in re.finditer(r"^#define\s+(SYS_\w+)\s+(\d+)", header.read(), re.M):
            other = numbers.setdefault(match.group(2), match.group(1))
            if other != match.group(1):
                report("include/minios/syscall.h", 0, "%s and %s share number %s" % (other, match.group(1), match.group(2)))
    if not shutil.which("clang"):
        report("abi", 0, "clang not found, layouts not compared")
        return
    with tempfile.TemporaryDirectory() as scratch:
        for directory in ("minios", "luma"):
            for name in sorted(os.listdir(os.path.join(ROOT, "include", directory))):
                header = "%s/%s" % (directory, name)
                small = record_layouts(header, "i686-none-elf", scratch)
                large = record_layouts(header, "x86_64-none-elf", scratch)
                for record in sorted(set(small) & set(large)):
                    # Structures holding addresses and sizes only ever travel
                    # inside one system, they naturally follow the machine word.
                    native = any(re.search(r"\*|\b(size_t|ssize_t|uintptr_t|intptr_t|long)\b", field)
                                 for field in small[record])
                    a, b = small[record], large[record]
                    if any(field.endswith("[]") or re.search(r"\[\]", field) for field in a):
                        a, b = a[:-1], b[:-1]       # padding before a flexible array
                    if a != b and not native and "__" not in record \
                            and "unnamed" not in record:
                        report("include/" + header, 0, "%s differs between i686 and x86_64" % record)


def check_manifests(files):
    for path in files:
        if path.endswith(".json"):
            try:
                value = json.loads(read(path).decode("utf-8"))
            except ValueError as error:
                report(path, 0, "bad JSON: %s" % error)
                continue
            if os.path.basename(path) == "app.json":
                directory = os.path.basename(os.path.dirname(path))
                for key in ("id", "name", "version", "category", "icon"):
                    if not isinstance(value.get(key), str) or not value[key]:
                        report(path, 0, 'missing "%s"' % key)
                if value.get("id") != directory:
                    report(path, 0, "id differs from the directory name")
        elif path.endswith(".lang"):
            keys = {}
            for number, line in enumerate(read(path).decode("utf-8").split("\n"), 1):
                if not line.strip() or line.startswith("#"):
                    continue
                parts = re.split(r"(?<!\\) = ", line, maxsplit=1)
                if len(parts) != 2:
                    report(path, number, "expected 'text = translation'")
                    continue
                if keys.setdefault(parts[0], parts[1]) != parts[1]:
                    report(path, number, "second translation of " + parts[0])
                if sorted(re.findall(r"%[-0-9.]*[a-z]+", parts[0].split("|")[0])) != \
                        sorted(re.findall(r"%[-0-9.]*[a-z]+", parts[1].split("|")[0])):
                    report(path, number, "format codes differ")


def check_docs(files):
    for path in files:
        if not path.endswith(".md") or path.startswith(OLD):
            continue
        text = re.sub(r"```.*?```|`[^`\n]*`", "", read(path).decode("utf-8", "replace"), flags=re.S)
        for target in re.findall(r"\]\(([^)\s]+)\)", text):
            target = target.split("#", 1)[0]
            if target and not re.match(r"[a-z]+:", target) and \
                    not os.path.exists(os.path.join(ROOT, os.path.dirname(path), target)):
                report(path, 0, "broken link " + target)


def check_python(files):
    for path in files:
        if path.endswith(".py"):
            try:
                compile(read(path), path, "exec")
            except SyntaxError as error:
                report(path, error.lineno, error.msg)


def analyze(files, vendored):
    """clang --analyze; its findings are printed as they are."""
    wanted = [f for f in files if f.endswith((".c", ".cpp")) and not f.startswith(OLD + vendored)
              and f.split("/")[0] in ("kernel", "lib", "services", "userspace", "apps")]
    for arch in ("i686", "x86_64"):
        objects = [f for f in wanted if "/arch/" not in f]
        command = ["make", "-k", "-j%d" % (os.cpu_count() or 2), "ARCH=" + arch, "MODE=release",
                   "CC=clang --analyze -Xanalyzer -analyzer-output=text",
                   "CXX=clang++ --analyze -Xanalyzer -analyzer-output=text"]
        with tempfile.TemporaryDirectory() as scratch:
            command += ["B=" + scratch] + [os.path.join(scratch, "obj", f + ".o") for f in objects]
            result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        lines = [l for l in result.stdout.decode(errors="replace").split("\n") if re.search(r"warning: .*\[", l)]
        for line in sorted(set(lines)):
            problems.append(line)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--analyze", action="store_true")
    args = parser.parse_args()
    files = tracked_files()
    vendored = vendored_directories(files)
    check_files(files, vendored)
    check_abi()
    check_manifests([f for f in files if not f.startswith(vendored)])
    check_docs([f for f in files if not f.startswith(vendored)])
    check_python(files)
    if args.analyze:
        analyze(files, vendored)
    for problem in problems:
        print(problem)
    print("lint: %d files, %d problems" % (len(files), len(problems)))
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
