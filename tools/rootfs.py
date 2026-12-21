#!/usr/bin/env python3
"""Describe the root filesystem of an image as a manifest.

Inputs, later ones override earlier ones:
    rootfs/base.manifest   directories, symlinks, ownership and modes
    rootfs/files/**        static files, installed at the same path
    assets/dist/**         fonts, icons, wallpapers -> /System/Library/**
    apps/<n>/app.json, apps/<n>/*.lang, apps/<n>/resources/**
                           -> /Applications/<n>.miniapp/**
    <stage>/**             compiled programs (mode 0755) and other built files

Manifest lines (tab separated; paths may contain spaces):
    dir   PATH  MODE  UID  GID
    file  PATH  MODE  UID  GID  SOURCE
    link  PATH  MODE  UID  GID  TARGET
"""
import argparse
import os
import sys


def walk(root):
    for directory, names, files in os.walk(root):
        names.sort()
        for name in sorted(files):
            source = os.path.join(directory, name)
            yield os.path.relpath(source, root).replace(os.sep, "/"), source


def is_program(path):
    """The build machine's file system may not know execute permission."""
    with open(path, "rb") as file:
        start = file.read(18)
    return start[:2] == b"#!" or (start[:4] == b"\x7fELF" and start[16:17] in (b"\2", b"\3"))


class Manifest:
    def __init__(self):
        self.entries = {}
        self.rules = []

    def add(self, kind, path, mode, uid, gid, extra=""):
        self.entries[path] = (kind, mode, uid, gid, extra)

    def add_file(self, path, source, mode=None):
        """Default mode 0644 root, adjusted by `perm` rules of base.manifest."""
        uid = gid = 0
        for prefix, rule_mode, rule_uid, rule_gid in self.rules:
            if path == prefix or path.startswith(prefix.rstrip("/") + "/"):
                mode, uid, gid = rule_mode, rule_uid, rule_gid
        self.add("file", path, mode if mode is not None else 0o644, uid, gid, source)

    def load_base(self, path):
        with open(path, encoding="utf-8") as lines:
            for number, line in enumerate(lines, 1):
                line = line.split("#", 1)[0].strip()
                if not line:
                    continue
                fields = line.split()
                try:
                    kind, target, mode, uid, gid = fields[:5]
                    mode, uid, gid = int(mode, 8), int(uid), int(gid)
                    if kind == "perm":
                        self.rules.append((target, mode, uid, gid))
                    elif kind in ("dir", "link"):
                        self.add(kind, target, mode, uid, gid, " ".join(fields[5:]))
                    else:
                        raise ValueError(kind)
                except ValueError as error:
                    sys.exit("%s:%d: bad entry (%s): %s" % (path, number, error, line))

    def finish(self):
        """Create missing parent directories."""
        for path in list(self.entries):
            parent = path.rsplit("/", 1)[0]
            while parent and parent not in self.entries:
                self.add("dir", parent, 0o755, 0, 0)
                parent = parent.rsplit("/", 1)[0]

    def write(self, path):
        text = []
        for name in sorted(self.entries):
            kind, mode, uid, gid, extra = self.entries[name]
            fields = [kind, name, "%04o" % mode, str(uid), str(gid)]
            text.append("\t".join(fields + ([extra] if extra else [])))
        with open(path, "w", encoding="utf-8", newline="\n") as out:
            out.write("\n".join(text) + "\n")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--stage", required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--revision", required=True)
    parser.add_argument("--arch", required=True)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()

    manifest = Manifest()
    if os.path.exists("rootfs/base.manifest"):
        manifest.load_base("rootfs/base.manifest")
    if os.path.isdir("rootfs/files"):
        for path, source in walk("rootfs/files"):
            manifest.add_file("/" + path, source)
    if os.path.isdir("assets/dist"):
        for path, source in walk("assets/dist"):
            manifest.add_file("/System/Library/" + path, source)
    for app in sorted(os.listdir("apps")) if os.path.isdir("apps") else []:
        info = "apps/%s/app.json" % app
        if os.path.exists(info):
            bundle = "/Applications/%s.miniapp/" % app
            manifest.add_file(bundle + "app.json", info)
            for name in sorted(os.listdir("apps/%s" % app)):
                if name.endswith(".lang"):
                    manifest.add_file(bundle + name, "apps/%s/%s" % (app, name))
            for path, source in walk("apps/%s/resources" % app):
                manifest.add_file(bundle + path, source)
    if os.path.isdir(args.stage):
        for path, source in walk(args.stage):
            manifest.add_file("/" + path, source, 0o755 if is_program(source) else 0o644)

    release = os.path.join(os.path.dirname(args.output), "system-release")
    with open(release, "w", newline="\n") as out:
        out.write('NAME="MiniOS"\nVERSION="%s"\nREVISION="%s"\nARCH="%s"\n'
                  % (args.version, args.revision, args.arch))
    manifest.add_file("/System/Config/system-release", release)
    manifest.finish()
    manifest.write(args.output)


if __name__ == "__main__":
    main()
