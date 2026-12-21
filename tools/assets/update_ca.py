#!/usr/bin/env python3
"""Rebuild assets/dist/Certificates/ca.pem from Mozilla's root certificates.

    update_ca.py                      download the pinned Ubuntu source package
    update_ca.py --source FILE        ca-certificates_*.tar.xz, or a certdata.txt
    update_ca.py --check [...]        compare with the shipped file, change nothing

The input is Mozilla's certdata.txt (MPL 2.0), never the certificate store of
the build machine: that one may contain local (proxy, company) certificates.
Only roots trusted for TLS *server* authentication are used, minus those on the
distribution's blocklist.  Where Mozilla only trusts certificates issued before
some date, a "# Distrust-After:" line precedes the certificate; lib/tls obeys it.

To move to a newer version: download the source package, run with --source, and
update PINNED below.
"""
import argparse
import base64
import hashlib
import io
import os
import re
import sys
import tarfile
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUTPUT = os.path.join(ROOT, "assets", "dist", "Certificates", "ca.pem")
PINNED = ("http://archive.ubuntu.com/ubuntu/pool/main/c/ca-certificates/"
          "ca-certificates_20261130ubuntu0.24.04.1.tar.xz",
          "42e724f31f73046f24b21a225744c4668668e1a1bb17130528ad2731d5f84d83")


def parse_certdata(text):
    """Returns the PKCS#11 objects as dictionaries (attribute -> str or bytes)."""
    objects, current = [], None
    lines = iter(text[text.index("BEGINDATA"):].splitlines()[1:])
    for line in lines:
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        name, kind, *value = line.split(None, 2)
        if name == "CKA_CLASS":
            current = {}
            objects.append(current)
        if kind == "MULTILINE_OCTAL":
            data = bytearray()
            for line in lines:
                if line.strip() == "END":
                    break
                data += bytes(int(octal, 8) for octal in re.findall(r"\\([0-3][0-7]{2})", line))
            current[name] = bytes(data)
        else:
            current[name] = value[0] if value else ""
    return objects


def label_text(label):
    """NSS writes non-ASCII label bytes as \\xNN."""
    raw = re.sub(rb"\\x([0-9a-fA-F]{2})", lambda m: bytes([int(m.group(1), 16)]),
                 label.strip().strip('"').encode())
    return raw.decode("utf-8", "replace")


def select(objects, blocked):
    """Roots Mozilla trusts to issue TLS server certificates: (label, DER, distrust)."""
    trusted = {(o["CKA_ISSUER"], o["CKA_SERIAL_NUMBER"]): o["CKA_CERT_SHA1_HASH"]
               for o in objects if o["CKA_CLASS"] == "CKO_NSS_TRUST"
               and o["CKA_TRUST_SERVER_AUTH"] == "CKT_NSS_TRUSTED_DELEGATOR"}
    roots = []
    for o in objects:
        if o["CKA_CLASS"] != "CKO_CERTIFICATE":
            continue
        sha1 = trusted.get((o["CKA_ISSUER"], o["CKA_SERIAL_NUMBER"]))
        der, label = o["CKA_VALUE"], o["CKA_LABEL"]
        if sha1 is None:
            continue
        if hashlib.sha1(der).digest() != sha1:
            sys.exit("damaged input: fingerprint of %s does not match" % label)
        if label in blocked:
            print("blocked by the distribution: " + label, file=sys.stderr)
            continue
        after = o.get("CKA_NSS_SERVER_DISTRUST_AFTER")
        after = "20" + after.decode("ascii") if isinstance(after, bytes) else None
        if after and not re.fullmatch(r"20\d{12}Z", after):
            sys.exit("unexpected date %r" % after)
        roots.append((label_text(label), der, after))
    return sorted(roots, key=lambda root: (root[0].lower(), root[1]))


def load(source, data):
    """Returns (certdata text, blocked labels, description lines)."""
    digest = hashlib.sha256(data).hexdigest()
    name = os.path.basename(source)
    if ".tar" not in name:
        return data.decode("utf-8"), set(), ["Source: %s" % name, "SHA-256: %s" % digest]
    files = {}
    with tarfile.open(fileobj=io.BytesIO(data)) as archive:
        for member in archive:          # read in memory only, nothing is unpacked
            path = member.name.split("/", 1)[-1]
            if member.isfile() and path in ("mozilla/certdata.txt", "mozilla/blacklist.txt",
                                            "mozilla/nssckbi.h", "debian/changelog"):
                files[path] = archive.extractfile(member).read().decode("utf-8")
    blocked = {line.split("#", 1)[0].strip()
               for line in files.get("mozilla/blacklist.txt", "").splitlines()} - {""}
    version = re.search(r'NSS_BUILTINS_LIBRARY_VERSION "([^"]+)"', files["mozilla/nssckbi.h"])
    date = re.search(r"^ -- .*>  (.*)$", files["debian/changelog"], re.M)
    return files["mozilla/certdata.txt"], blocked, [
        "Mozilla root list version: " + version.group(1),
        "Source: %s (%s)" % (name, date.group(1)), "SHA-256: " + digest]


def render(roots, description):
    out = ["# Certificate authorities trusted by MiniOS for TLS servers.",
           "# Converted by tools/assets/update_ca.py from Mozilla's certdata.txt.",
           *("# " + line for line in description),
           "# Certificates: %d" % len(roots),
           "#",
           "# This Source Code Form is subject to the terms of the Mozilla Public",
           "# License, v. 2.0. If a copy of the MPL was not distributed with this",
           "# file, You can obtain one at https://mozilla.org/MPL/2.0/."]
    for label, der, after in roots:
        text = base64.b64encode(der).decode()
        out += ["", "# " + label, "# SHA-256: " + hashlib.sha256(der).hexdigest()]
        if after:
            out.append("# Distrust-After: " + after)
        out += ["-----BEGIN CERTIFICATE-----",
                *(text[i:i + 64] for i in range(0, len(text), 64)), "-----END CERTIFICATE-----"]
    return "\n".join(out) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--source", help="local source package or certdata.txt")
    parser.add_argument("--output", default=OUTPUT)
    parser.add_argument("--check", action="store_true", help="only compare")
    args = parser.parse_args()
    if args.source:
        with open(args.source, "rb") as file:
            source, data = args.source, file.read()
    else:
        source, digest = PINNED
        with urllib.request.urlopen(source, timeout=60) as reply:
            data = reply.read()
        if hashlib.sha256(data).hexdigest() != digest:
            sys.exit("the download does not have the pinned checksum")
    certdata, blocked, description = load(source, data)
    roots = select(parse_certdata(certdata), blocked)
    if len(roots) < 50:
        sys.exit("only %d roots found: refusing" % len(roots))
    text = render(roots, description)
    if args.check:
        with open(args.output, encoding="utf-8") as file:
            same = file.read() == text
        print("%s: %s" % (args.output, "up to date" if same else "DIFFERENT"))
        sys.exit(0 if same else 1)
    with open(args.output, "w", encoding="utf-8", newline="\n") as file:
        file.write(text)
    print("%d certificates written to %s" % (len(roots), args.output))


if __name__ == "__main__":
    main()
