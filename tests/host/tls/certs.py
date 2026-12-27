"""Certificates for the TLS and HTTP tests, made with the openssl program."""
import os
import subprocess
import time

CONFIG = """
[ca]
default_ca = d
[d]
database = %(dir)s/index.txt
new_certs_dir = %(dir)s
default_md = sha256
policy = p
rand_serial = yes
unique_subject = no
[p]
countryName = optional
organizationName = optional
commonName = optional
[req]
distinguished_name = dn
[dn]
"""
# name: (subject, key, issuer, days from, days to, digest, extensions)
SERVER = "extendedKeyUsage=serverAuth\nbasicConstraints=critical,CA:false\n"
AUTHORITY = "basicConstraints=critical,CA:true\nkeyUsage=critical,keyCertSign,cRLSign\n"
GOOD = SERVER + "subjectAltName=DNS:good.test,DNS:*.wild.test,DNS:localhost,DNS:xn--bcher-kva.test,IP:127.0.0.1,IP:10.0.2.2\n"
CERTIFICATES = {
    "root": ("/C=XX/O=MiniOS Test/CN=Test Root", "ec1", None, -1000, 3000, "sha256", AUTHORITY),
    "inter": ("/O=MiniOS Test/CN=Test Intermediate", "rsa1", "root", -900, 2000, "sha256", AUTHORITY),
    "old-inter": ("/O=MiniOS Test/CN=Old Intermediate", "rsa1", "root", -900, -1, "sha256", AUTHORITY),
    "good": ("/C=XX/O=Good, Inc./CN=good.test", "rsa2", "inter", -30, 300, "sha256", GOOD),
    "good-ec": ("/CN=good.test", "ec2", "root", -30, 300, "sha384", GOOD),
    "expired": ("/CN=good.test", "ec2", "root", -30, -2, "sha256", GOOD),
    "future": ("/CN=good.test", "ec2", "root", 5, 300, "sha256", GOOD),
    "stale-chain": ("/CN=good.test", "ec2", "old-inter", -30, 300, "sha256", GOOD),
    "other": ("/CN=other.test", "ec2", "root", -30, 300, "sha256", SERVER + "subjectAltName=DNS:other.test\n"),
    "client-only": ("/CN=good.test", "ec2", "root", -30, 300, "sha256",
                    GOOD.replace("serverAuth", "clientAuth")),
    "sha1": ("/CN=good.test", "ec2", "root", -30, 300, "sha1", GOOD),
    "weak": ("/CN=good.test", "rsa1024", "root", -30, 300, "sha256", GOOD),
    "self": ("/CN=good.test", "ec2", None, -30, 300, "sha256", GOOD),
    "not-ca": ("/CN=good.test", "ec1", "good-ec", -30, 300, "sha256", GOOD),
    "rogue-root": ("/CN=Rogue Root", "ec2", None, -30, 300, "sha256", AUTHORITY),
    "rogue": ("/CN=good.test", "ec2", "rogue-root", -30, 300, "sha256", GOOD),
    # Same name as the real root, but another key.
    "fake-root": ("/C=XX/O=MiniOS Test/CN=Test Root", "ec2", None, -30, 300, "sha256", AUTHORITY),
    "forged": ("/CN=good.test", "ec2", "fake-root", -30, 300, "sha256", GOOD),
    # This root is only trusted for certificates issued until 100 days ago.
    "retired-root": ("/CN=Retired Root", "ec1", None, -900, 900, "sha256", AUTHORITY),
    "retired-old": ("/CN=good.test", "ec2", "retired-root", -200, 300, "sha256", GOOD),
    "retired-new": ("/CN=good.test", "ec2", "retired-root", -30, 300, "sha256", GOOD),
}
KEYS = {"ec1": None, "ec2": None, "rsa1": 2048, "rsa2": 2048, "rsa1024": 1024}


def openssl(*args):
    done = subprocess.run(["openssl", *args], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT)
    if done.returncode:
        raise SystemExit("openssl %s:\n%s" % (" ".join(args), done.stdout.decode()))


def stamp(days):
    return time.strftime("%Y%m%d%H%M%SZ", time.gmtime(time.time() + days * 86400))


def create(directory, names=None):
    """Writes NAME.pem (key and chain), NAME.der and the trust store
    System/Library/Certificates/ca.pem below directory."""
    path = lambda name: os.path.join(directory, name)
    with open(path("ca.cnf"), "w") as file:
        # OpenSSL interprets backslashes in configuration values as escapes.
        file.write(CONFIG % {"dir": os.fspath(directory).replace(os.sep, "/")})
    open(path("index.txt"), "w").close()
    for name, bits in KEYS.items():
        if bits:
            openssl("genrsa", "-out", path(name + ".key"), str(bits))
        else:
            openssl("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", path(name + ".key"))
    wanted = set(names or CERTIFICATES)
    for name in list(CERTIFICATES)[::-1]:       # with the issuers
        if name in wanted and CERTIFICATES[name][2]:
            wanted.add(CERTIFICATES[name][2])
    text = {}
    for name, (subject, key, issuer, start, end, digest, extensions) in CERTIFICATES.items():
        if name not in wanted | {"root", "retired-root"}:
            continue
        with open(path("ext"), "w") as file:
            file.write(extensions)
        openssl("req", "-new", "-config", path("ca.cnf"), "-key", path(key + ".key"),
                "-subj", subject, "-out", path("csr"))
        signer = (["-selfsign", "-keyfile", path(key + ".key")] if not issuer else
                  ["-cert", path(issuer + ".crt"), "-keyfile", path(CERTIFICATES[issuer][1] + ".key")])
        openssl("ca", "-batch", "-notext", "-config", path("ca.cnf"), *signer, "-in", path("csr"),
                "-extfile", path("ext"), "-md", digest, "-startdate", stamp(start),
                "-enddate", stamp(end), "-out", path(name + ".crt"))
        with open(path(name + ".crt")) as file:
            text[name] = file.read()
        chain, above = text[name], issuer
        while above and CERTIFICATES[above][2]:
            chain, above = chain + text[above], CERTIFICATES[above][2]
        if name.startswith("rogue") or name == "forged":
            chain += text.get(issuer, "")
        with open(path(key + ".key")) as file, open(path(name + ".pem"), "w") as out:
            out.write(file.read() + chain)
        openssl("x509", "-in", path(name + ".crt"), "-outform", "DER", "-out", path(name + ".der"))
    store = os.path.join(directory, "System", "Library", "Certificates")
    os.makedirs(store, exist_ok=True)
    with open(os.path.join(store, "ca.pem"), "w") as file:
        file.write("# trust store of the tests\n" + text["root"] +
                   "# Distrust-After: %s\n" % stamp(-100) + text["retired-root"])
