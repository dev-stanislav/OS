#!/usr/bin/env python3
"""Builds, signs and checks MiniOS packages (.mpk); see docs/PACKAGES.md.

    mkpkg.py genkey --private FILE --public FILE [--id ID] [--name TEXT] [--if-missing]
    mkpkg.py build DIRECTORY --key FILE --arch ARCH --output FILE [--add DIRECTORY ...]
    mkpkg.py verify FILE --public FILE

DIRECTORY holds package.json (the manifest without "files"), payload/** and, for an
application, app.json, which is installed next to the payload.  The
contents of every --add directory (compiled programs, generated files) join the
payload.  Modes come from package.json ("executables", "commands", app.json),
not from the file system of the build machine.
"""
import argparse
import hashlib
import json
import os
import re
import sys
import time
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import p256  # noqa: E402

ALGORITHM = "ecdsa-p256-sha256"
FIELDS = ("format id name names version type architecture minimumSystem summary summaries description "
          "descriptions developer licence homepage category keywords icon dependencies commands").split()
SEMVER = re.compile(r"(0|[1-9]\d{0,8})(\.(0|[1-9]\d{0,8})){0,2}(-[0-9A-Za-z.-]+)?(\+[0-9A-Za-z.-]+)?$")


class PackageError(Exception):
    pass


def valid_id(text):
    return bool(re.fullmatch(r"[a-z0-9]([a-z0-9._-]{0,62}[a-z0-9])?", text)) and ".." not in text and text != "db"


def write_file(path, data, private=False):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    temporary = path + ".tmp"
    if os.path.exists(temporary):
        os.remove(temporary)
    fd = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_BINARY", 0),
                 0o600 if private else 0o644)
    with os.fdopen(fd, "wb") as out:
        out.write(data)
    os.replace(temporary, path)


def to_json(value):
    return (json.dumps(value, indent=1, ensure_ascii=False) + "\n").encode("utf-8")


# --- Keys -------------------------------------------------------------------------
def genkey(private, public, key_id, name, if_missing=False):
    if os.path.exists(private):
        if not if_missing:
            raise PackageError("%s exists already" % private)
        key = load_key(private)
    else:
        key = {"id": key_id, "name": name, "privateKey": "%064x" % p256.generate()}
        write_file(private, to_json(key), private=True)
    data = to_json({"id": key["id"], "name": key["name"],
                    "publicKey": p256.public_key(int(key["privateKey"], 16)).hex()})
    if not os.path.exists(public) or open(public, "rb").read() != data:
        write_file(public, data)


def load_key(path):
    with open(path, encoding="utf-8") as f:
        key = json.load(f)
    if not key.get("id") or not re.fullmatch("[0-9a-f]{64}", key.get("privateKey", "")):
        raise PackageError("%s is not a private key" % path)
    return key


def signature_json(key, data):
    return to_json({"keyId": key["id"], "algorithm": ALGORITHM,
                    "signature": p256.sign(int(key["privateKey"], 16), data).hex()})


def check_signature(public, data, signature):
    s = json.loads(signature)
    return s["keyId"] == public["id"] and s["algorithm"] == ALGORITHM and \
        p256.verify(bytes.fromhex(public["publicKey"]), data, bytes.fromhex(s["signature"]))


# --- Packages ----------------------------------------------------------------------
def collect(directories):
    files = {}
    for directory in directories:
        for base, names, entries in os.walk(directory):
            names.sort()
            for name in sorted(entries):
                path = os.path.join(base, name)
                target = os.path.relpath(path, directory).replace(os.sep, "/")
                if target in files:
                    raise PackageError("%s and %s have the same name" % (path, files[target]))
                files[target] = path
    return files


def make_manifest(info, files, arch):
    """info: package.json; files: {path: bytes}.  Checks what the installer checks."""
    unknown = set(info) - set(FIELDS) - {"executables"}
    if unknown:
        raise PackageError("unknown fields: " + ", ".join(sorted(unknown)))
    if not valid_id(info.get("id", "")):
        raise PackageError("invalid id")
    if not SEMVER.match(info.get("version", "")):
        raise PackageError("invalid version")
    if info.get("type") not in ("app", "tool", "data"):
        raise PackageError("type must be app, tool or data")
    for field in ("name", "summary", "developer", "licence"):
        if not info.get(field):
            raise PackageError("%s is missing" % field)
    if not files:
        raise PackageError("the payload is empty")
    commands = info.get("commands", {})
    executable = set(info.get("executables", [])) | set(commands.values())
    if info["type"] == "app":
        if "app.json" not in files:
            raise PackageError("an application needs app.json")
        app = json.loads(files["app.json"])
        if app.get("id") != info["id"]:
            raise PackageError("app.json has another id")
        executable.add(app.get("executable", app["id"]))
    if executable - set(files):
        raise PackageError("missing programs: " + ", ".join(sorted(executable - set(files))))
    manifest = {k: info[k] for k in FIELDS if k in info}
    manifest["format"] = 2
    manifest["architecture"] = info.get("architecture") or arch
    if manifest["architecture"] not in ("any", arch):
        raise PackageError("the package is for %s only" % manifest["architecture"])
    manifest["installedSize"] = sum(len(d) for d in files.values())
    manifest["files"] = [{"path": p, "size": len(files[p]), "mode": "0755" if p in executable else "0644",
                          "sha256": hashlib.sha256(files[p]).hexdigest()} for p in sorted(files)]
    return manifest


def write_package(output, manifest, signature, files):
    """The archive is the same for the same input: fixed times, sorted names."""
    stamp = time.gmtime(max(int(os.environ.get("SOURCE_DATE_EPOCH", "1767225600")), 315532800))[:6]
    modes = {f["path"]: int(f["mode"], 8) for f in manifest["files"]}
    entries = [("META/manifest.json", to_json(manifest), 0o644)]
    if signature:
        entries.append(("META/signature.json", signature, 0o644))
    entries += [("Payload/" + p, files[p], modes[p]) for p in sorted(files)]
    os.makedirs(os.path.dirname(os.path.abspath(output)), exist_ok=True)
    temporary = output + ".tmp"
    with zipfile.ZipFile(temporary, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name, data, mode in entries:
            info = zipfile.ZipInfo(name, stamp)
            info.create_system = 3
            info.external_attr = (0o100000 | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, data)
    os.replace(temporary, output)


def build(directory, key, arch, output, extra=()):
    with open(os.path.join(directory, "package.json"), encoding="utf-8") as f:
        info = json.load(f)
    payload = os.path.join(directory, "payload")
    paths = collect(([payload] if os.path.isdir(payload) else []) + list(extra))
    app = os.path.join(directory, "app.json")
    if os.path.exists(app) and paths.setdefault("app.json", app) != app:
        raise PackageError("app.json exists twice")
    files = {}
    for target, path in paths.items():
        with open(path, "rb") as f:
            files[target] = f.read()
    manifest = make_manifest(info, files, arch)
    signature = signature_json(key, to_json(manifest)) if key else None
    write_package(output, manifest, signature, files)
    return manifest


def read_package(path):
    """(manifest bytes, signature bytes or None, {path: bytes}) with all checks."""
    with zipfile.ZipFile(path) as z:
        if z.testzip():
            raise PackageError("%s is damaged" % path)
        names = z.namelist()
        raw = z.read("META/manifest.json")
        signature = z.read("META/signature.json") if "META/signature.json" in names else None
        files = {n[8:]: z.read(n) for n in names if n.startswith("Payload/")}
    listed = {f["path"]: f for f in json.loads(raw)["files"]}
    if set(listed) != set(files) or len(names) != len(set(names)):
        raise PackageError("%s: contents and manifest differ" % path)
    for name, data in files.items():
        if hashlib.sha256(data).hexdigest() != listed[name]["sha256"]:
            raise PackageError("%s: %s was modified" % (path, name))
    return raw, signature, files


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("genkey", help="write a new key pair")
    p.add_argument("--private", required=True)
    p.add_argument("--public", required=True)
    p.add_argument("--id", default="minios-development")
    p.add_argument("--name", default="MiniOS development key")
    p.add_argument("--if-missing", action="store_true", help="keep an existing private key")
    p = commands.add_parser("build", help="build and sign a package")
    p.add_argument("directory")
    p.add_argument("--key", help="private key; without it the package is unsigned")
    p.add_argument("--arch", required=True, choices=("i686", "x86_64"))
    p.add_argument("--add", action="append", default=[], metavar="DIRECTORY")
    p.add_argument("--output", required=True)
    p = commands.add_parser("verify", help="check signature and contents")
    p.add_argument("file")
    p.add_argument("--public", required=True)
    args = parser.parse_args()
    try:
        if args.command == "genkey":
            genkey(args.private, args.public, args.id, args.name, args.if_missing)
        elif args.command == "build":
            build(args.directory, load_key(args.key) if args.key else None, args.arch, args.output, args.add)
        else:
            raw, signature, _ = read_package(args.file)
            with open(args.public, encoding="utf-8") as f:
                if not signature or not check_signature(json.load(f), raw, signature):
                    raise PackageError("%s: wrong signature" % args.file)
            info = json.loads(raw)
            print("%s %s (%s): signature and contents are correct"
                  % (info["id"], info["version"], info["architecture"]))
    except (PackageError, OSError, ValueError, KeyError, zipfile.BadZipFile) as error:
        sys.exit("mkpkg: %s" % error)


if __name__ == "__main__":
    main()
