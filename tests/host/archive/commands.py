"""Runs zip, unzip, gzip and gunzip like a user would: commands.py PROGRAM DIRECTORY"""
import gzip
import os
import shutil
import stat
import subprocess
import sys
import tarfile
import zipfile

TOOL = os.path.abspath(sys.argv[1])
HOME = os.path.join(sys.argv[2], "commands")
os.mkdir(HOME)


def run(line, expect=0, data=b"", cwd=HOME):
    p = subprocess.run([TOOL] + line.split(), input=data, cwd=cwd, capture_output=True, check=False)
    assert p.returncode == expect, (line, p.returncode, p.stdout, p.stderr)
    return p.stdout, p.stderr.decode()


def save(name, data, mode=0o644):
    path = os.path.join(HOME, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)
    os.chmod(path, mode)


def load(name):
    with open(os.path.join(HOME, name), "rb") as f:
        return f.read()


def exists(name):
    return os.path.lexists(os.path.join(HOME, name))


TEXT = b"The quick brown fox.\n" * 5000


def test_gzip():
    save("a.txt", TEXT, 0o640)
    os.utime(os.path.join(HOME, "a.txt"), (1700000000, 1700000000))
    run("gzip a.txt")
    st = os.stat(os.path.join(HOME, "a.txt.gz"))
    assert not exists("a.txt") and gzip.decompress(load("a.txt.gz")) == TEXT
    assert stat.S_IMODE(st.st_mode) == 0o640 and st.st_mtime == 1700000000
    assert "exists" not in run("gzip -t a.txt.gz")[1]
    assert "already" in run("gzip a.txt.gz", 1)[1]
    run("gunzip -k a.txt.gz")
    assert load("a.txt") == TEXT and exists("a.txt.gz")
    assert "exists already" in run("gunzip a.txt.gz", 1)[1] and exists("a.txt.gz")
    run("gunzip -f a.txt.gz")
    assert not exists("a.txt.gz")
    assert "smaller" in run("gzip -9kv a.txt")[1]
    assert run("gzip -dc a.txt.gz")[0] == TEXT
    assert gzip.decompress(run("gzip -c a.txt")[0]) == TEXT and exists("a.txt")
    assert gzip.decompress(run("gzip -1", data=TEXT)[0]) == TEXT
    assert run("gunzip", data=gzip.compress(TEXT) + gzip.compress(b"more"))[0] == TEXT + b"more"
    assert run("gzip -n -c a.txt")[0][3:8] == bytes(5)          # neither name nor time
    # Damage: a message, no output file, the original is kept.
    broken = bytearray(load("a.txt.gz"))
    broken[-6] ^= 1
    save("bad.gz", broken)
    assert run("gunzip bad.gz", 1)[1].startswith("gunzip: bad.gz: ") and exists("bad.gz") and not exists("bad")
    save("cut.gz", load("a.txt.gz")[:50])
    run("gunzip -t cut.gz", 1)
    save("text", b"no gzip")
    run("gunzip -c text", 1)
    assert "unknown ending" in run("gunzip text", 1)[1]
    assert "directory" in run("gzip .", 1)[1]
    run("gzip missing", 1)
    run("gzip -Z", 2)


def test_zip():
    save("tree/one.txt", TEXT)
    save("tree/sub/run.sh", b"#!/bin/sh\n", 0o755)
    os.symlink("one.txt", os.path.join(HOME, "tree/link"))
    os.mkdir(os.path.join(HOME, "tree/empty"))
    out = run("zip tree.zip tree ./tree/../text")[0].decode()
    assert "tree/sub/run.sh" in out
    with zipfile.ZipFile(os.path.join(HOME, "tree.zip")) as z:
        assert z.testzip() is None and "text" in z.namelist() and "tree/empty/" in z.namelist()
        assert z.read("tree/one.txt") == TEXT
    run("zip -q backup tree")
    assert zipfile.is_zipfile(os.path.join(HOME, "backup.zip"))
    for name in ("tree.tar", "tree.tgz", "tree.tar.gz"):
        run("zip -q %s tree" % name)
        with tarfile.open(os.path.join(HOME, name)) as t:
            assert t.getmember("tree/link").linkname == "one.txt"
    for name in ("tree.zip", "tree.tar", "tree.tgz"):
        shutil.rmtree(os.path.join(HOME, "out"), ignore_errors=True)
        run("unzip -q -d out " + name)
        assert load("out/tree/one.txt") == TEXT and os.path.isdir(os.path.join(HOME, "out/tree/empty"))
        assert os.readlink(os.path.join(HOME, "out/tree/link")) == "one.txt"
        assert os.stat(os.path.join(HOME, "out/tree/sub/run.sh")).st_mode & 0o777 == 0o755
        assert "no errors" in run("unzip -t " + name)[0].decode()
    listing = run("unzip -l tree.zip")[0].decode()
    assert "105000" in listing and "tree/sub/run.sh" in listing
    assert run("unzip -p tree.zip tree/one.txt")[0] == TEXT
    # Existing files: refused, kept or replaced as asked.
    save("out/tree/one.txt", b"mine")
    run("unzip -q -d out tree.zip", 1)
    assert load("out/tree/one.txt") == b"mine"
    run("unzip -q -n -d out tree.zip")
    assert load("out/tree/one.txt") == b"mine"
    run("unzip -q -o -d out tree.zip")
    assert load("out/tree/one.txt") == TEXT
    run("unzip -q -d only tree.zip tree/sub")
    assert exists("only/tree/sub/run.sh") and not exists("only/tree/one.txt")
    run("unzip -q -j -d flat tree.zip tree/sub")
    assert exists("flat/run.sh")
    run("unzip text", 1)
    run("unzip", 2)
    run("zip x.zip", 2)
    run("zip x.zip missing", 1)
    assert not exists("x.zip")
    if hasattr(os, "mkfifo"):                                   # must not wait for a writer
        os.mkfifo(os.path.join(HOME, "pipe"))
        run("unzip pipe", 1)


test_gzip()
test_zip()
print("archive: commands passed")
