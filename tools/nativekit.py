"""Build an optional, self-contained x86-64 MiniOS initrd with the official Codex CLI."""
import argparse
import os
from pathlib import Path
import shutil
import sys
import tarfile
import tempfile

if __package__:
    from . import codexkit, linuxkit
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import codexkit
    import linuxkit

ROOT = linuxkit.ROOT
SOURCE = "https://raw.githubusercontent.com/openai/codex/rust-v0.162.1/"
FILES = {
    "codex.tgz": codexkit.FILES["codex.tgz"],
    "codex.LICENSE": (SOURCE + "LICENSE", 10926,
                      "d17f227e4df5da1600391338865ce0f3055211760a36688f816941d58232d8dc"),
    "codex.NOTICE": (SOURCE + "NOTICE", 242,
                     "9d71575ecfd9a843fc1677b0efb08053c6ba9fd686a0de1a6f5382fd3c220915"),
    "rg.LICENSE": ("https://raw.githubusercontent.com/BurntSushi/ripgrep/15.2.0/LICENSE-MIT",
                   1081, "0f96a83840e146e43c0ec96a22ec1f392e0680e6c1226e6f3ba87e0740af850f"),
}
PREFIX = "package/vendor/x86_64-unknown-linux-musl/"
PAYLOAD = {"bin/codex", "codex-path/rg", "codex-package.json"}


def populate(image, cache):
    names = set(image.getnames())
    if "System/Commands/codex" not in names or "System/Library/Certificates/ca.pem" not in names:
        raise ValueError("Build the standard MiniOS rootfs first")

    def entry(name, mode, kind=tarfile.REGTYPE):
        if name in names:
            raise ValueError("Already in rootfs: " + name)
        names.add(name)
        result = tarfile.TarInfo(name)
        result.mode = mode
        result.type = kind
        return result

    for directory in ("System/Linux", "System/Linux/bin", "System/Linux/codex-path",
                      "System/Linux/licenses", "System/Config/ssl", "System/Config/ssl/certs", "usr"):
        image.addfile(entry(directory, 0o755, tarfile.DIRTYPE))
    for name, target in (
            ("usr/bin", "/System/Commands"),
            ("System/Commands/rg", "/System/Linux/codex-path/rg"),
            ("System/Config/resolv.conf", "/System/Linux/resolv.conf"),
            ("System/Config/ssl/certs/ca-certificates.crt", "/System/Library/Certificates/ca.pem"),
            ("System/Config/ssl/cert.pem", "/System/Library/Certificates/ca.pem")):
        link = entry(name, 0o777, tarfile.SYMTYPE)
        link.linkname = target
        image.addfile(link)
    image.addfile(entry("System/Linux/resolv.conf", 0o644))
    for name in sorted(FILES.keys() - {"codex.tgz"}):
        license_file = entry("System/Linux/licenses/" + name, 0o644)
        license_file.size = FILES[name][1]
        with (cache / name).open("rb") as src:
            image.addfile(license_file, src)

    # Stream the three pinned members directly into ustar. No npm hooks,
    # host executables, project folders, user accounts or credentials.
    remaining = PAYLOAD.copy()
    with tarfile.open(cache / "codex.tgz", "r|gz") as package:
        for member in package:
            if not member.name.startswith(PREFIX):
                continue
            name = member.name[len(PREFIX):]
            if name not in PAYLOAD:
                continue
            if not member.isfile() or name not in remaining or not 0 < member.size <= 512 << 20:
                raise ValueError("Invalid package member: " + name)
            remaining.remove(name)
            dest = entry("System/Linux/" + name, 0o644 if name.endswith(".json") else 0o755)
            dest.size = member.size
            with package.extractfile(member) as stream:
                image.addfile(dest, stream)
    if remaining:
        raise ValueError("Incomplete Codex package: " + ", ".join(sorted(remaining)))


def build(cache, initrd, output, offline):
    if initrd.resolve() == output.resolve():
        raise ValueError("Choose an output distinct from the base initrd")
    linuxkit.acquire(cache, FILES, offline)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        stage = Path(temp) / "native.tar"
        shutil.copyfile(initrd, stage)
        with tarfile.open(stage, "a:", format=tarfile.USTAR_FORMAT) as image:
            populate(image, cache)
        os.replace(stage, output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache", type=Path, default=ROOT / "build/codex-cache")
    parser.add_argument("--initrd", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    try:
        build(args.cache, args.initrd, args.output, args.offline)
    except (OSError, ValueError, tarfile.TarError) as error:
        parser.error(str(error))
    print("%s: %.1f MiB" % (args.output, args.output.stat().st_size / (1 << 20)))


if __name__ == "__main__":
    main()
