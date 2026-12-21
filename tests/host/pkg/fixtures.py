"""Creates the keys, packages and repositories used by the package tests:
    fixtures.py ROOT WORK      ROOT plays "/" of MiniOS"""
import json
import os
import shutil
import subprocess
import sys
import zipfile

sys.path.insert(0, "tools")
import mkpkg  # noqa: E402
import mkrepo  # noqa: E402
import p256  # noqa: E402

ROOT, WORK = sys.argv[1:3]
KEYS = {}


def key(name, trusted):
    private = os.path.join(WORK, name + ".key")
    public = os.path.join(ROOT, "System/Config/keys" if trusted else "../untrusted", name + ".json")
    mkpkg.genkey(private, public, name, "Key of " + name)
    KEYS[name] = mkpkg.load_key(private)


def package(pid, version, kind="data", depends=None, files=None, commands=None, signer="main",
            file=None, **more):
    files = dict(files or {"data.txt": "%s %s\n" % (pid, version), "sub/more.txt": "more " * 500})
    if kind == "app":
        files.setdefault("app.json", json.dumps({"id": pid, "name": pid, "version": version}))
        files.setdefault(pid, "#!program " + version)
    files = {k: v.encode() if isinstance(v, str) else v for k, v in files.items()}
    info = dict({"id": pid, "name": pid.capitalize(), "version": version, "type": kind,
                 "summary": "Package " + pid, "developer": "Tests", "licence": "MIT",
                 "architecture": "any", "dependencies": depends or {}, "commands": commands or {}}, **more)
    manifest = mkpkg.make_manifest(info, files, "i686")
    signature = mkpkg.signature_json(KEYS[signer], mkpkg.to_json(manifest)) if signer else None
    path = os.path.join(WORK, file or "%s-%s.mpk" % (pid, version))
    mkpkg.write_package(path, manifest, signature, files)
    return path


def rewrite(source, target, change):
    """Copies a package entry by entry; change(name, data) -> data or None, and extra
    entries from change(None, None)."""
    with zipfile.ZipFile(os.path.join(WORK, source)) as z, \
            zipfile.ZipFile(os.path.join(WORK, target), "w", zipfile.ZIP_DEFLATED) as out:
        for i in z.infolist():
            data = change(i.filename, z.read(i))
            if data is not None:
                out.writestr(i, data)
        for name, data in change(None, None) or ():
            out.writestr(name, data)


def repository(name, packages, signer="main", generated=1000):
    mkrepo.create(os.path.join(WORK, name), KEYS[signer], name, packages, generated)


p256.self_test()
key("main", True)
key("second", True)
key("stranger", False)
os.makedirs(os.path.join(ROOT, "System/Commands"), exist_ok=True)
with open(os.path.join(ROOT, "System/Commands/ls"), "w") as f:
    f.write("ls")
with open(os.path.join(ROOT, "System/Config/system-release"), "w") as f:
    f.write('NAME="MiniOS"\nVERSION="0.2.0"\nARCH="i686"\n')

tool = {"bin/hello": "#!hello 1", "share/text": "x"}
lib1 = package("lib", "1.0.0")
lib11 = package("lib", "1.1.0")
lib2 = package("lib", "2.0.0", files={"data.txt": "lib 2", "new.txt": "new"})
tool1 = package("tool", "1.0.0", "tool", {"lib": "^1.0"}, tool, {"hello": "bin/hello", "hi": "bin/hello"})
tool2 = package("tool", "2.0.0", "tool", {"lib": ">=2"}, {"bin/hello": "#!hello 2"}, {"hello": "bin/hello"})
app1 = package("game", "1.0.0", "app", {"lib": "*"}, icon="icon.svg",
               files={"icon.svg": "<svg xmlns='http://www.w3.org/2000/svg'/>"},
               description="A game about\ntesting.", keywords=["puzzle"])
app2 = package("game", "1.1.0", "app", {"lib": "*"})
beta = package("game", "2.0.0-beta.1", "app")
needs_old = package("old-friend", "1.0.0", "data", {"lib": "~1.0.0"})
loop = [package("ring-a", "1.0.0", depends={"ring-b": "*"}), package("ring-b", "1.0.0", depends={"ring-c": "*"}),
        package("ring-c", "1.0.0", depends={"ring-a": "*"})]
lonely = package("lonely", "1.0.0", depends={"nowhere": "^3"})
clash = package("clash", "1.0.0", depends={"tool": "=1.0.0", "wants-two": "*"})
wants_two = package("wants-two", "1.0.0", depends={"lib": "^2"})
# The newest "picky" needs lib 1.0.x, an older one is happy with lib 2.
picky2 = package("picky", "2.0.0", depends={"lib": "~1.0.0"})
picky1 = package("picky", "1.0.0", depends={"lib": ">=1"})
combo = package("combo", "1.0.0", depends={"picky": "*", "wants-two": "*"})
steal = package("steal", "1.0.0", "tool", files={"x": "x"}, commands={"hello": "x"})
shadow = package("shadow", "1.0.0", "tool", files={"x": "x"}, commands={"ls": "x"})
future = package("future", "1.0.0", minimumSystem="9.0.0")
package("unsigned", "1.0.0", signer=None)
package("strange", "1.0.0", signer="stranger")
package("game", "1.1.0", "app", signer="stranger", file="forged-game.mpk")
foreign = package("foreign", "1.0.0")

manifest = mkpkg.make_manifest({"id": "foreign", "name": "Foreign", "version": "1.0.1", "type": "data",
                                "summary": "x", "developer": "x", "licence": "x",
                                "architecture": "x86_64"}, {"a": b"a"}, "x86_64")
mkpkg.write_package(os.path.join(WORK, "foreign-64.mpk"), manifest,
                    mkpkg.signature_json(KEYS["main"], mkpkg.to_json(manifest)), {"a": b"a"})


def tampered(name, data):
    return data.replace(b"lib 1.0.0", b"LIB 1.0.0") if name == "Payload/data.txt" else data if name else None


rewrite("lib-1.0.0.mpk", "tampered-payload.mpk", tampered)
rewrite("lib-1.0.0.mpk", "tampered-manifest.mpk",
        lambda n, d: d.replace(b"Package lib", b"Package LIB") if n == "META/manifest.json" else d)
rewrite("lib-1.0.0.mpk", "extra-file.mpk", lambda n, d: d if n else [("Payload/evil", b"evil")])
rewrite("lib-1.0.0.mpk", "extra-meta.mpk", lambda n, d: d if n else [("install.sh", b"evil")])
rewrite("lib-1.0.0.mpk", "missing-file.mpk", lambda n, d: None if n == "Payload/data.txt" else d)
rewrite("lib-1.0.0.mpk", "swapped-key.mpk",
        lambda n, d: d.replace(b'"main"', b'"second"') if n == "META/signature.json" else d)


def hostile(target, change):
    """Correctly signed, but with a manifest that mkpkg would never write."""
    raw, _, files = mkpkg.read_package(os.path.join(WORK, "lib-1.0.0.mpk"))
    m = json.loads(raw)
    change(m)
    mkpkg_modes = dict(m, files=[f for f in m["files"] if f["path"] in files])
    path = os.path.join(WORK, target)
    data = mkpkg.to_json(m)
    mkpkg.write_package(path, mkpkg_modes, b"", {f["path"]: files[f["path"]] for f in mkpkg_modes["files"]})
    rewrite(target, target + ".new", lambda n, d: data if n == "META/manifest.json" else d if n else
            [("META/signature.json", mkpkg.signature_json(KEYS["main"], data))])
    os.replace(path + ".new", path)


hostile("bad-id.mpk", lambda m: m.update(id="../../etc"))
hostile("bad-path.mpk", lambda m: m["files"][0].update(path="../data.txt"))
hostile("bad-command.mpk", lambda m: m.update(commands={"../x": "data.txt"}))
hostile("bad-mode.mpk", lambda m: m["files"][0].update(mode="4755"))
hostile("bad-type.mpk", lambda m: m.update(type="driver"))

everything = [lib1, lib11, lib2, tool1, tool2, app1, app2, beta, needs_old, lonely, clash, wants_two,
              picky1, picky2, combo, steal, shadow, future, foreign, os.path.join(WORK, "foreign-64.mpk")] + loop
repository("repo", everything)
repository("repo-old", [lib1, tool1, app1])
repository("repo-stranger", [lib1], "stranger")
repository("repo-second", [lib1], "second", 5)
for name in ("repo-edited", "repo-swapped"):
    shutil.copytree(os.path.join(WORK, "repo-old"), os.path.join(WORK, name))
edited = os.path.join(WORK, "repo-edited/index.json")
with open(edited, "rb") as f:
    text = f.read()
with open(edited, "wb") as f:
    f.write(text.replace(b"Package lib", b"Package bil"))
shutil.copyfile(os.path.join(WORK, "lib-1.1.0.mpk"), os.path.join(WORK, "repo-swapped/lib-1.0.0-any.mpk"))

# The real sample packages, with small pictures and without real programs.
for pid, program in (("json", "bin/json"), ("lighthouse", "lighthouse"), ("wallpapers-ridge", None)):
    extra = os.path.join(WORK, "extra", pid)
    if program:
        os.makedirs(os.path.dirname(os.path.join(extra, program)))
        with open(os.path.join(extra, program), "wb") as f:
            f.write(b"program " + pid.encode())
    else:
        subprocess.run([sys.executable, "packages/%s/build.py" % pid, extra, "64", "40"], check=True)
    mkpkg.build("packages/" + pid, KEYS["main"], "i686", os.path.join(WORK, pid + ".mpk"), [extra])
repository("samples", [os.path.join(WORK, p + ".mpk") for p in ("json", "lighthouse", "wallpapers-ridge")])
