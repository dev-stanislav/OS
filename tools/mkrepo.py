#!/usr/bin/env python3
"""Creates a package repository: a directory with the packages and a signed index.

    mkrepo.py --output DIRECTORY --key FILE [--name TEXT] PACKAGE.mpk ...

Any web server can publish the directory.  Files in it that are not part of the
new index are removed, so give all packages at once.
"""
import argparse
import hashlib
import json
import os
import shutil
import sys
import time
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkpkg  # noqa: E402

MAX_ICON = 64 << 10


def entry(path):
    raw, signature, files = mkpkg.read_package(path)
    if not signature:
        raise mkpkg.PackageError("%s is not signed" % path)
    manifest = json.loads(raw)
    with open(path, "rb") as f:
        data = f.read()
    item = {k: v for k, v in manifest.items() if k not in ("files", "format")}
    # An SVG file of the package is copied into the index, so that a store can show
    # it before anything is downloaded.  Other names mean icons of the system.
    icon = manifest.get("icon", "")
    if icon in files and icon.endswith(".svg"):
        if len(files[icon]) > MAX_ICON:
            raise mkpkg.PackageError("%s: the icon is too large" % path)
        item["icon"] = files[icon].decode("utf-8")
    item["file"] = "%s-%s-%s.mpk" % (manifest["id"], manifest["version"], manifest["architecture"])
    item["size"] = len(data)
    item["sha256"] = hashlib.sha256(data).hexdigest()
    return item


def create(output, key, name, packages, generated=None):
    found = [(entry(p), p) for p in packages]
    sources = {e["file"]: p for e, p in found}
    entries = sorted((e for e, p in found), key=lambda e: e["file"])
    for a, b in zip(entries, entries[1:]):
        if a["file"] == b["file"]:
            raise mkpkg.PackageError("%s was given twice" % a["file"])
    os.makedirs(output, exist_ok=True)
    keep = {"index.json", "index.json.sig"} | {e["file"] for e in entries}
    for item in entries:
        target = os.path.join(output, item["file"])
        if os.path.abspath(sources[item["file"]]) != os.path.abspath(target):
            shutil.copyfile(sources[item["file"]], target)
    for old in os.listdir(output):
        if old not in keep and old.endswith((".mpk", ".tmp")):
            os.remove(os.path.join(output, old))
    if generated is None:
        generated = int(os.environ.get("SOURCE_DATE_EPOCH", time.time()))
    index = mkpkg.to_json({"format": "minipkg-index-1", "name": name, "generated": generated,
                           "packages": entries})
    mkpkg.write_file(os.path.join(output, "index.json"), index)
    mkpkg.write_file(os.path.join(output, "index.json.sig"), mkpkg.signature_json(key, index))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--output", required=True)
    parser.add_argument("--key", required=True)
    parser.add_argument("--name", default="MiniOS")
    parser.add_argument("packages", nargs="*")
    args = parser.parse_args()
    try:
        create(args.output, mkpkg.load_key(args.key), args.name, args.packages)
    except (mkpkg.PackageError, OSError, ValueError, KeyError, zipfile.BadZipFile) as error:
        sys.exit("mkrepo: %s" % error)


if __name__ == "__main__":
    main()
