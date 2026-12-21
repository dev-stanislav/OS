"""Compares lib/archive with Python's zlib, zipfile, tarfile and gzip, and feeds it
hostile archives.  Started by the test program: cross.py PROGRAM DIRECTORY"""
import gzip
import io
import os
import random
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import warnings
import zipfile
import zlib

TOOL, WORK = sys.argv[1:3]
random.seed(7)
warnings.simplefilter("ignore")          # duplicate names are written on purpose


def run(*args, data=None):
    p = subprocess.run([TOOL, *args], input=data, stdout=subprocess.PIPE)
    return p.returncode, p.stdout


def path(name):
    return os.path.join(WORK, name)


def fresh(name):
    shutil.rmtree(path(name), ignore_errors=True)
    return path(name)


def expect_refusal(archive, reason, command="extract"):
    """The archive must be refused, with nothing written anywhere."""
    outside = fresh("cage")
    os.mkdir(outside)
    code, out = run(command, archive, os.path.join(outside, "in"))
    text = out.decode("utf-8", "replace")
    assert code == 1, (archive, reason, code, text)
    assert reason in text, (archive, reason, text)
    assert os.listdir(outside) == [], (archive, os.listdir(outside))


def deflate():
    with open("Makefile", "rb") as f:
        text = f.read()
    samples = [b"", b"a", b"abc" * 5, text * 3, bytes(200000), random.randbytes(70000),
               bytes(min(255, int(random.expovariate(0.5) ** 2)) for _ in range(100000)),
               b"".join(random.choice([random.randbytes(random.randrange(4000)),
                                       text[random.randrange(9000):][:random.randrange(9000)],
                                       bytes([random.randrange(256)]) * random.randrange(70000)])
                        for _ in range(40))]
    for sample in samples:
        for fmt, wbits in ((0, -15), (1, 15), (2, 31)):
            for level in (0, 1, 2, 3, 4, 6, 8, 9):
                code, out = run("deflate", str(fmt), str(level), data=sample)
                assert code == 0 and zlib.decompress(out, wbits) == sample
                ours, theirs = len(out), len(zlib.compress(sample, level))
                assert level == 0 or ours <= theirs * 1.03 + 32, (level, ours, theirs)
            for strategy in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_FIXED, zlib.Z_HUFFMAN_ONLY, zlib.Z_RLE):
                for level in (0, 1, 9):
                    c = zlib.compressobj(level, 8, wbits, 9, strategy)
                    packed = c.compress(sample[:1000]) + c.flush(zlib.Z_FULL_FLUSH) + \
                        c.compress(sample[1000:]) + c.flush()
                    assert run("inflate", str(fmt), data=packed) == (0, sample)


def make_tree(root):
    os.makedirs(root + "/docs/" + "x" * 120)
    for name, data in (("docs/a.txt", b"hello\n" * 5000), ("docs/noise", random.randbytes(200000)),
                       ("docs/" + "x" * 120 + "/" + "y" * 150, b"long"),
                       ("docs/\u0457\u0436\u0430\u043a.txt", b"unicode"), ("empty", b""), ("bin", b"#!")):
        with open(os.path.join(root, name), "wb") as f:
            f.write(data)
    os.chmod(root + "/bin", 0o755)
    os.symlink("a.txt", root + "/docs/link")


def snapshot(root):
    result = {}
    for directory, names, files in os.walk(root):
        for n in names + files:
            p = os.path.join(directory, n)
            st = os.lstat(p)
            rel = os.path.relpath(p, root)
            if stat.S_ISLNK(st.st_mode):
                result[rel] = ("link", os.readlink(p))
            elif stat.S_ISDIR(st.st_mode):
                result[rel] = ("dir", st.st_mode & 0o777)
            else:
                with open(p, "rb") as f:
                    result[rel] = ("file", st.st_mode & 0o777, int(st.st_mtime), f.read())
    return result


def round_trips():
    tree = fresh("py")
    make_tree(tree)
    want = snapshot(tree)
    # Ours, read by Python.
    for fmt in ("zip", "tar", "tgz"):
        out = path("ours." + fmt)
        assert run("pack", fmt, tree, out)[0] == 0
        got = {}
        if fmt == "zip":
            with zipfile.ZipFile(out) as z:
                assert z.testzip() is None
                for i in z.infolist():
                    mode = i.external_attr >> 16
                    name = i.filename.rstrip("/")
                    if stat.S_ISLNK(mode):
                        got[name] = ("link", z.read(i).decode())
                    elif i.is_dir():
                        got[name] = ("dir", mode & 0o777)
                    else:
                        got[name] = ("file", mode & 0o777, want[name][2], z.read(i))
        else:
            with tarfile.open(out) as t:
                for i in t:
                    if i.issym():
                        got[i.name] = ("link", i.linkname)
                    elif i.isdir():
                        got[i.name] = ("dir", i.mode)
                    else:
                        got[i.name] = ("file", i.mode, int(i.mtime), t.extractfile(i).read())
        assert got == want, fmt
    # Python's, read by us.
    def unpack(archive, expected=want):
        target = fresh("unpacked")
        code, out = run("extract", archive, target)
        assert code == 0, (archive, out)
        got = snapshot(target)
        assert got == expected, (archive, set(got) ^ set(expected))
        assert run("test", archive)[0] == 0
    for fmt in (tarfile.USTAR_FORMAT, tarfile.GNU_FORMAT, tarfile.PAX_FORMAT):
        for mode in ("w", "w:gz"):
            if fmt == tarfile.USTAR_FORMAT:
                continue                        # cannot store the long name
            out = path("theirs.tar")
            with tarfile.open(out, mode, format=fmt) as t:
                for name in sorted(want):
                    t.add(os.path.join(tree, name), name, recursive=False)
            unpack(out)
    for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
        out = path("theirs.zip")
        with zipfile.ZipFile(out, "w", method) as z:
            for name in sorted(want):
                kind = want[name][0]
                p = os.path.join(tree, name)
                if kind == "link":
                    i = zipfile.ZipInfo(name)
                    i.create_system = 3
                    i.external_attr = (stat.S_IFLNK | 0o777) << 16
                    z.writestr(i, want[name][1])
                else:
                    z.write(p, name)
        target = fresh("unpacked")
        assert run("extract", out, target)[0] == 0
        got = snapshot(target)
        assert {k: (v[0], v[-1]) for k, v in got.items()} == {k: (v[0], v[-1]) for k, v in want.items()}

    # Data descriptors: zipfile writes them to streams it cannot seek.
    class Pipe(io.RawIOBase):
        def __init__(self):
            self.data = bytearray()

        def writable(self):
            return True

        def write(self, b):
            self.data += bytes(b)
            return len(b)
    pipe = Pipe()
    with zipfile.ZipFile(pipe, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("one", b"1" * 9999)
        with z.open("two", "w", force_zip64=True) as f:
            f.write(b"2" * 100)
    save("stream.zip", bytes(pipe.data))
    unpack_simple("stream.zip", {"one": b"1" * 9999, "two": b"2" * 100})
    # Something in front of and behind the archive.
    save("shifted.zip", b"#!/bin/sh\nexit\n" + bytes(pipe.data) + b"\n\n")
    unpack_simple("shifted.zip", {"one": b"1" * 9999, "two": b"2" * 100})
    # gzip with two members.
    save("two.gz", gzip.compress(b"first ") + gzip.compress(b"second"))
    unpack_simple("two.gz", {"two": b"first second"})
    zip64()
    # Appended TAR entries replace earlier ones; hard links.
    with tarfile.open(path("dup.tar"), "w") as t:
        add(t, "a", b"old")
        add(t, "b", b"b")
        add(t, "a", b"new!")
        i = tarfile.TarInfo("sub/hard")
        i.type, i.linkname = tarfile.LNKTYPE, "a"
        t.addfile(i)
    unpack_simple("dup.tar", {"a": b"new!", "b": b"b", "sub/hard": b"new!"})
    # Code page 437 and backslashes from old DOS programs.
    with zipfile.ZipFile(path("dos.zip"), "w") as z:
        i = zipfile.ZipInfo("placeholder")
        i.filename = "DIR\\\x81.TXT"
        i.create_system = 0
        z.writestr(i, b"dos")
    with open(path("dos.zip"), "rb") as f:
        data = f.read().replace("\x81".encode("utf-8"), b"\x81X").replace(b"\x00\x08\x00\x00", b"\0\0\0\0")
    save("dos.zip", patch_flags(data))
    unpack_simple("dos.zip", {"DIR/\u00fcX.TXT": b"dos"})


def patch_flags(data):
    """Clears the UTF-8 flag in all headers."""
    b = bytearray(data)
    for sig, off in ((b"PK\3\4", 6), (b"PK\1\2", 8)):
        at = b.find(sig)
        while at >= 0:
            b[at + off + 1] &= ~8
            at = b.find(sig, at + 4)
    return bytes(b)


def zip64():
    """A small archive that uses the 64-bit records everywhere."""
    data, name = b"zip64 data", b"file"
    crc = zlib.crc32(data)
    big = 0xFFFFFFFF
    sizes = struct.pack("<HHQQ", 1, 16, len(data), len(data))
    local = struct.pack("<IHHHHHIIIHH", 0x04034B50, 45, 0, 0, 0, 0x21, crc, big, big, len(name),
                        len(sizes)) + name + sizes + data
    extra = struct.pack("<HHQQQ", 1, 24, len(data), len(data), 0)
    central = struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, 45, 45, 0, 0, 0, 0x21, crc, big, big,
                          len(name), len(extra), 0, 0, 0, 0, big) + name + extra
    where = len(local) + len(central)
    end64 = struct.pack("<IQHHIIQQQQ", 0x06064B50, 44, 45, 45, 0, 0, 1, 1, len(central), len(local))
    locator = struct.pack("<IIQI", 0x07064B50, 0, where, 1)
    end = struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, 0xFFFF, 0xFFFF, big, big, 0)
    save("big.zip", local + central + end64 + locator + end)
    unpack_simple("big.zip", {"file": data})
    broken = struct.pack("<IIQI", 0x07064B50, 0, 2 ** 63, 1)
    save("big.zip", local + central + end64 + broken + end)
    expect_refusal(path("big.zip"), "ZIP64")


def save(name, data):
    with open(path(name), "wb") as f:
        f.write(data)


def unpack_simple(name, files):
    target = fresh("unpacked")
    code, out = run("extract", path(name), target)
    assert code == 0, (name, out)
    got = {k: v[3] for k, v in snapshot(target).items() if v[0] == "file"}
    assert got == files, (name, got)


def add(t, name, data=b"", **fields):
    i = tarfile.TarInfo(name)
    i.size = len(data)
    for k, v in fields.items():
        setattr(i, k, v)
    t.addfile(i, io.BytesIO(data))


def zip_of(entries, name="evil.zip"):
    with zipfile.ZipFile(path(name), "w", zipfile.ZIP_DEFLATED) as z:
        for n, data, mode in entries:
            i = zipfile.ZipInfo("placeholder")
            i.filename = n
            i.create_system = 3
            i.external_attr = mode << 16
            i.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(i, data)
    return path(name)


def tar_of(entries, name="evil.tar", mode="w"):
    with tarfile.open(path(name), mode) as t:
        for n, data, fields in entries:
            add(t, n, data, **fields)
    return path(name)


def hostile():
    f, link = stat.S_IFREG | 0o644, stat.S_IFLNK | 0o777
    sym, hard = {"type": tarfile.SYMTYPE}, {"type": tarfile.LNKTYPE}
    for name in ("../evil", "/tmp/evil", "a/../../evil", "a/..", "a\nb"):
        expect_refusal(zip_of([("good", b"", f), (name, b"x", f)]), "unsafe name")
        expect_refusal(tar_of([("good", b"", {}), (name, b"x", {})]), "unsafe name")
        expect_refusal(tar_of([("good", b"", {}), (name, b"x", {})], "evil.tgz", "w:gz"), "unsafe name")
    # Writing through a link made by the archive itself.
    expect_refusal(zip_of([("dir", b"../..", link), ("dir/evil", b"x", f)]), "refused")
    expect_refusal(zip_of([("dir", b"sub", link), ("dir/evil", b"x", f)]), "a file and a folder")
    expect_refusal(tar_of([("dir", b"", dict(sym, linkname=".")), ("dir/evil", b"x", {})]),
                   "a file and a folder")
    for target in ("/etc", "..", "../x", "a/../../x", "x/.."):
        expect_refusal(tar_of([("l", b"", dict(sym, linkname=target))]), "leaves the folder")
        expect_refusal(zip_of([("l", target.encode(), link)]), "leaves the folder")
    for target in ("/etc/passwd", "../x"):
        expect_refusal(tar_of([("l", b"", dict(hard, linkname=target))]), "leaves the folder")
    expect_refusal(tar_of([("l", b"", dict(hard, linkname="missing"))]), "missing in the archive")
    # link -> link chains: a hard link to a symbolic link must not be followed.
    expect_refusal(tar_of([("s", b"", dict(sym, linkname="x")), ("h", b"", dict(hard, linkname="s"))]),
                   "missing in the archive")
    for kind in (tarfile.CHRTYPE, tarfile.BLKTYPE, tarfile.FIFOTYPE):
        expect_refusal(tar_of([("dev", b"", {"type": kind})]), "special file")
    expect_refusal(zip_of([("dev", b"", stat.S_IFCHR | 0o666)]), "special file")
    expect_refusal(zip_of([("a", b"1", f), ("a", b"2", f)]), "more than once")
    expect_refusal(zip_of([("a", b"1", f), ("./a", b"2", f)]), "more than once")
    expect_refusal(tar_of([("a", b"1", {}), ("a", b"", {"type": tarfile.DIRTYPE})]), "more than once")
    # set-user-id bits are dropped.
    target = fresh("unpacked")
    assert run("extract", tar_of([("su", b"x", {"mode": 0o6777})]), target)[0] == 0
    assert os.stat(target + "/su").st_mode & 0o7777 == 0o755

    # Bombs: a real one, a lying size, overlapping entries.
    bomb = path("bomb.zip")
    with zipfile.ZipFile(bomb, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        with z.open("zeros", "w", force_zip64=True) as out:
            for _ in range(200):
                out.write(bytes(1 << 20))
    expect_refusal(bomb, "unreasonable size")
    with gzip.open(path("bomb.gz"), "wb", 9) as out:
        for _ in range(200):
            out.write(bytes(1 << 20))
    expect_refusal(path("bomb.gz"), "unreasonable size")
    good = zip_of([("one", b"A" * 5000, f), ("two", b"B" * 5000, f)], "good.zip")
    with open(good, "rb") as inp:
        data = bytearray(inp.read())
    c1 = data.find(b"PK\1\2")
    c2 = data.find(b"PK\1\2", c1 + 4)
    b = bytearray(data)
    struct.pack_into("<I", b, c1 + 24, 100)
    save("lie.zip", b)
    expect_refusal(path("lie.zip"), "larger than declared")
    b = bytearray(data)
    struct.pack_into("<I", b, c1 + 24, 5001)
    save("lie.zip", b)
    expect_refusal(path("lie.zip"), "size differs")
    b = bytearray(data)
    b[c2 + 42:c2 + 46] = b[c1 + 42:c1 + 46]
    save("overlap.zip", b)
    expect_refusal(path("overlap.zip"), "overlap")
    b = bytearray(data)
    b[c1 + 16] ^= 1
    save("crc.zip", b)
    expect_refusal(path("crc.zip"), "checksum mismatch")
    b = bytearray(data)
    b[30] ^= 1                                  # name in the local header
    save("name.zip", b)
    expect_refusal(path("name.zip"), "differ")
    b = bytearray(data)
    b[c1 + 8] |= 1
    save("crypt.zip", b)
    expect_refusal(path("crypt.zip"), "encrypted")
    for method in (zipfile.ZIP_BZIP2, zipfile.ZIP_LZMA):
        with zipfile.ZipFile(path("method.zip"), "w", method) as z:
            z.writestr("x", b"x" * 100)
        expect_refusal(path("method.zip"), "unsupported compression")
    # Truncation.
    for cut in (0, 1, 21, 40, len(data) // 2, len(data) - 1):
        save("cut.zip", data[:cut])
        assert run("extract", path("cut.zip"), fresh("cage"))[0] == 1
    with open(tar_of([("one", b"A" * 5000, {})]), "rb") as inp:
        data = inp.read()
    for cut in (1, 511, 700, 5000):
        save("cut.tar", data[:cut])
        assert run("extract", path("cut.tar"), fresh("cage"))[0] == 1
        save("cut.tgz", gzip.compress(data)[:-9])
        assert run("extract", path("cut.tgz"), fresh("cage"))[0] == 1
    for name in ("evil.tar", "evil.zip"):
        assert not os.path.exists(path("evil")) and not os.path.exists("/tmp/evil")


deflate()
round_trips()
hostile()
print("archive: cross-checks passed")
