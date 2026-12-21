#!/usr/bin/env python3
"""Pack a root filesystem manifest (tools/rootfs.py) into a ustar archive."""
import argparse
import tarfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--manifest", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--exclude", action="append", default=[],
                        help="path prefix to leave out")
    args = parser.parse_args()

    with open(args.manifest, encoding="utf-8") as lines, \
            tarfile.open(args.output, "w", format=tarfile.USTAR_FORMAT) as tar:
        for line in lines:
            fields = line.rstrip("\n").split("\t")
            kind, path, mode, uid, gid = fields[:5]
            if any(path == p or path.startswith(p + "/") for p in args.exclude):
                continue
            info = tarfile.TarInfo(path.lstrip("/"))
            info.mode, info.uid, info.gid = int(mode, 8), int(uid), int(gid)
            info.mtime = 0
            if kind == "dir":
                info.type = tarfile.DIRTYPE
                tar.addfile(info)
            elif kind == "link":
                info.type = tarfile.SYMTYPE
                info.linkname = fields[5]
                tar.addfile(info)
            else:
                with open(fields[5], "rb") as data:
                    data.seek(0, 2)
                    info.size = data.tell()
                    data.seek(0)
                    tar.addfile(info, data)


if __name__ == "__main__":
    main()
