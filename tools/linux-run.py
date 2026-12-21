#!/usr/bin/env python3
"""Runs MiniOS programs directly on Linux, for quick tests without QEMU.

  tools/linux-run.py [options] program.c [more.c ...] [-- arguments]
  tools/linux-run.py [options] --build DIR program.c ...   only build

The sources are compiled with the flags of the MiniOS user space and linked
with the MiniOS C library and tests/host/libc/linux/personality.c, which
translates system calls to Linux.  See docs/LIBC.md.
"""
import argparse
import os
import platform
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PERSONALITY = "tests/host/libc/linux/personality.c"


def run(cmd):
    result = subprocess.run([str(c) for c in cmd], cwd=ROOT)
    if result.returncode:
        sys.exit(result.returncode)


class Builder:
    def __init__(self, arch):
        self.arch = arch
        self.build = ROOT / "build" / f"{arch}-debug"
        karch = "i386" if arch == "i686" else "x86_64"
        self.crt0 = self.build / f"obj/lib/c/arch/{karch}/crt0.asm.o"
        resource = subprocess.check_output(["clang", "-print-resource-dir"], text=True).strip()
        self.flags = [f"--target={arch}-none-elf", "-O2", "-g", "-D__minios__=1", "-nostdinc",
                      "-Wall", "-Wextra", "-Wno-unused-parameter", "-fno-pic", "-fno-pie",
                      "-fno-stack-protector", "-fno-omit-frame-pointer", "-fno-common",
                      "-ffunction-sections", "-fdata-sections", "-fno-asynchronous-unwind-tables"]
        if arch == "i686":
            self.flags += ["-march=i686", "-msse2", "-mfpmath=sse"]
        self.c_include = [i for lib in sorted((ROOT / "lib").iterdir())
                          if (lib / "include").is_dir()
                          for i in ("-isystem", f"{lib}/include")]
        self.c_include += ["-isystem", f"{resource}/include", f"-I{ROOT}/include"]

    def libraries(self, names):
        libs = [self.build / f"lib/lib{n}.a" for n in names]
        run(["make", "--no-print-directory", "-j2", f"ARCH={self.arch}",
             *[os.path.relpath(p, ROOT) for p in [*libs, self.crt0]]])
        return libs

    def compile(self, source, out, extra=()):
        source = Path(source).resolve()
        cxx = source.suffix == ".cpp"
        cmd = ["clang++" if cxx else "clang", *self.flags, *extra]
        if cxx:
            cmd += ["-std=c++20", "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics",
                    "-nostdinc++", "-isystem", ROOT / "lib/c/include/c++"]
        else:
            cmd += ["-std=gnu11", "-Werror=implicit-function-declaration"]
        run([*cmd, *self.c_include, "-c", source, "-o", out])
        return out

    def program(self, sources, out, libs=("c",), extra=()):
        with tempfile.TemporaryDirectory(prefix="linux-run-") as tmp:
            archives = self.libraries(libs)
            objects = [self.compile(s, f"{tmp}/{i}.o", extra) for i, s in enumerate(sources)]
            objects.append(self.compile(ROOT / PERSONALITY, f"{tmp}/personality.o",
                                        ["-ffreestanding", "-fno-builtin"]))
            emulation = "elf_i386" if self.arch == "i686" else "elf_x86_64"
            run(["ld.lld", "-m", emulation, "-static", "-nostdlib", "--gc-sections", "-e", "_start",
                 "-z", "max-page-size=4096", "-z", "noexecstack", "-z", "separate-code",
                 "--image-base=0x400000", "-o", out, self.crt0, *objects,
                 "--start-group", *archives, "--end-group"])
        return out


def main():
    argv = sys.argv[1:]
    args = []
    if "--" in argv:
        cut = argv.index("--")
        argv, args = argv[:cut], argv[cut + 1:]
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("sources", nargs="+")
    parser.add_argument("--arch", choices=["i686", "x86_64"], default="i686")
    parser.add_argument("--build", metavar="DIR", help="write the program to DIR, do not run it")
    parser.add_argument("--lib", action="append", default=[], help="also link lib/<name>")
    parser.add_argument("--timeout", type=float, default=60)
    parser.add_argument("-D", action="append", default=[], dest="defines")
    opts = parser.parse_args(argv)
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        sys.exit("linux-run.py needs an x86_64 Linux machine")
    builder = Builder(opts.arch)
    extra = [f"-D{d}" for d in opts.defines]
    name = Path(opts.sources[0]).stem
    if opts.build:
        Path(opts.build).mkdir(parents=True, exist_ok=True)
        builder.program(opts.sources, Path(opts.build).resolve() / name, ["c", *opts.lib], extra)
        return 0
    with tempfile.TemporaryDirectory(prefix="linux-run-") as tmp:
        program = builder.program(opts.sources, f"{tmp}/{name}", ["c", *opts.lib], extra)
        try:
            code = subprocess.run([program, *args], timeout=opts.timeout).returncode
        except subprocess.TimeoutExpired:
            print(f"linux-run.py: {name} timed out", file=sys.stderr)
            return 124
    if code < 0:
        print(f"linux-run.py: {name} died from signal {-code}", file=sys.stderr)
        return 128 - code
    return code


if __name__ == "__main__":
    sys.exit(main())
