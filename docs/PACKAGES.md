# Packages

MiniPkg 2 installs applications, commands and data from signed packages.
`lib/pkg` does the work, `/System/Commands/minipkg` and the App Center use it, and
`tools/mkpkg.py` and `tools/mkrepo.py` build packages and repositories on the
development machine. `lib/archive` reads and writes the ZIP files (and TAR and gzip).

## Using packages

```
minipkg search game               minipkg upgrade
minipkg info lighthouse           minipkg rollback lighthouse
minipkg install lighthouse        minipkg remove lighthouse
minipkg install lib@^1.2          minipkg verify
minipkg install ./tool.mpk        minipkg repo add home https://example.org/minios
```

`minipkg help` lists everything. Looking is allowed for everyone; changes need
root. Before it changes something the command shows what will happen and, on a
terminal, asks (`-y` does not ask, `-n` only shows).

| Type | Installed in | |
| --- | --- | --- |
| `app` | `/Applications/<id>.miniapp` | an application bundle with `app.json` |
| `tool` | `/Library/Packages/<id>` | command line programs |
| `data` | `/Library/Packages/<id>` | pictures, dictionaries, libraries of data |

Commands of any package become links in `/Library/Commands`, which belongs in
`PATH` behind `/System/Commands`. A package can not replace a command of the
system, of another package, or an application that was not installed as a package.

A `data` package with `Wallpapers/wallpapers.json` (the format of
`/System/Library/Wallpapers/wallpapers.json`) offers wallpapers to programs that look
for this file in `/Library/Packages/*`.

## Package files

`<id>-<version>-<architecture>.mpk` is a ZIP file:

```
META/manifest.json      description and list of files
META/signature.json     signature of exactly these bytes of manifest.json
Payload/...             what is installed
```

Nothing else may be in it. There are no installation scripts: installing a
package never runs code from it.

### Manifest

```json
{
 "format": 2,
 "id": "lighthouse",
 "name": "Harrow Point Light",
 "names": {"uk": "..."},
 "version": "1.0.0",
 "type": "app",
 "architecture": "i686",
 "minimumSystem": "0.2.0",
 "summary": "One line", "summaries": {"uk": "..."},
 "description": "Several\n\nparagraphs", "descriptions": {"uk": "..."},
 "developer": "MiniOS", "licence": "MIT", "homepage": "https://...",
 "category": "games", "keywords": ["story"],
 "icon": "icon.svg",
 "dependencies": {"other": "^1.2"},
 "commands": {"lighthouse": "lighthouse"},
 "installedSize": 91021,
 "files": [{"path": "lighthouse", "size": 90000, "mode": "0755", "sha256": "..."}]
}
```

* `id`: up to 64 of `a-z 0-9 . _ -`, starting and ending with a letter or digit.
  Always the same for all versions; `db` is reserved.
* `version`: [Semantic Versioning](https://semver.org); `1.2` means `1.2.0`.
* `architecture`: `i686`, `x86_64` or `any`. Others are refused, and hidden in lists.
* `icon`: an SVG file of the package, or the name of a system icon.
* `commands`: name in `/Library/Commands` -> file.
* `files`: every file with size, SHA-256 and mode, which is 0644 or 0755. Links,
  devices, set-user-id and paths leaving the package do not exist in this format.

Ranges in `dependencies` (and after `@` on the command line):

| Range | Accepts |
| --- | --- |
| `*` | every release |
| `=1.2.0` | this version |
| `1.2`, `1.x` | 1.2.anything, 1.anything |
| `>=1.2 <2` | both conditions |
| `^1.4.2` | >=1.4.2 <2.0.0 (`^0.3.1`: <0.4.0) |
| `~1.4.2` | >=1.4.2 <1.5.0 |
| `1.x \|\| >=3` | one of them |

Pre-releases (`2.0.0-beta.1`) are only chosen when a range names one of the same
version, or when there is no release at all.

### Signatures and keys

Signatures are ECDSA over P-256 with SHA-256:

```json
{"keyId": "minios-development", "algorithm": "ecdsa-p256-sha256", "signature": "128 hex digits: r, s"}
```

Trusted are the keys in `/System/Config/keys/*.json`, which only root can change:

```json
{"id": "minios-development", "name": "MiniOS development key", "publicKey": "04 x y as 130 hex digits"}
```

The signature covers the manifest, the manifest covers every file. A package with an
unknown key, a wrong signature or changed contents is refused. The only
exception is a **local file** without a trusted signature when root asks for it with
`--allow-unsigned`; damaged contents are refused even then. Such packages stay
marked: `minipkg list`, `info` and the JSON output say `unsigned`.

To trust another publisher, copy the public key into `/System/Config/keys`; to
stop trusting it, delete the file.

## Repositories

A repository is a directory, local or on any web server:

```
index.json          {"format": "minipkg-index-1", "name", "generated", "packages": [...]}
index.json.sig      signature of index.json, in the format of signature.json
*.mpk
```

`packages` has the manifest of each version without `files`, and `file`, `size`,
`sha256`; `icon` holds the SVG text itself, so that a store can show it before a
download. The index is signed like a package. `generated` (seconds since 1970) only
grows: an older index than the one seen before is refused, so that nobody can hide
an update.

`/Library/Packages/repositories.json` lists the repositories; the first one wins
when two offer the same version:

```json
{"repositories": [{"name": "MiniOS", "url": "/System/Library/Repository", "enabled": true}]}
```

Without this file the repository on the system disk, `/System/Library/Repository`, is
used. Indexes from the network are kept and asked for again after six hours or with
`minipkg update`. Without a connection the stored index and packages that were
downloaded before still work.

## What happens on the disk

```
/Library/Packages/db/<id>.json      manifest, source, trust, time, requested
/Library/Packages/.previous/<id>/   the version before the last upgrade
/Library/Packages/.staging/<id>/    being installed
/Library/Packages/.journal.json     exists while changes are applied
/Library/Packages/.cache/           indexes and downloads
/Library/Packages/.lock             one change at a time
```

1. *Resolve*: one set of versions that satisfies all wishes, all dependencies and all
   packages that stay. The newest versions are tried first. When there is none, the
   message names the packages that contradict each other; cycles are errors.
2. *Fetch and unpack* into `.staging`, comparing every byte with the hashes. Until here
   nothing that is installed was touched.
3. *Commit*: writing `.journal.json` decides. After that only renames are left:
   old directories out, new ones in, links, records.
4. *Clean up*.

When something fails, everything goes back. When the power fails, `minipkg recover` at
the next start completes the transaction if the journal exists and drops the staging
area otherwise; both can be repeated at any time. Every other change does the same
before it starts. The tests kill the process before every single step of
installing, upgrading, removing and rolling back.

Packages that came along as dependencies are marked `"requested": false`. A
package can not be removed while another one needs it.

## For programs: `--json`

Every line of the output is one JSON object. Any number of these:

```json
{"event": "progress", "stage": "download", "package": "json", "done": 4096, "total": 90210}
{"event": "warning", "text": "..."}
```

and at the end exactly one result; the exit status is 0 if `ok` is true.

```json
{"event": "result", "ok": false, "error": "lib: is needed by tool 2.0.0"}
{"event": "result", "ok": true, "changes": [{"action": "install", "id": "json", "name": "JSON tool",
 "from": "", "to": "1.0.0", "download": 90210, "installedSize": 200000, "automatic": false, "trust": "signed"}]}
```

`stage` is `download`, `verify`, `unpack`, `install` or `remove`; `total` 0 means unknown.
With `--dry-run` the result has the changes, but nothing happens; a store can show
them before it asks for a password.

| Command | Members of the result |
| --- | --- |
| `install upgrade remove rollback` | `changes` |
| `list`, `search` | `packages` |
| `list --updates` | `updates` (like `changes`) |
| `info` | `package` |
| `files` | `files` |
| `verify` | `intact`, `packages`: `id`, `problems` |
| `repo` | `repositories` |
| `update` | `packages` (number) |
| `clean` | `freed` (bytes) |
| `recover` | `text` |

Programs in C++ use `pkg::Manager` from `<pkg/pkg.h>` for everything that only reads,
and let `minipkg --json` run as root for changes.

## Making packages

```
packages/<id>/package.json      the manifest without format, files, installedSize
packages/<id>/app.json          only applications: installed as it is
packages/<id>/payload/**        all other files as they are installed
packages/<id>/src/*.c *.cpp     one program (its path: PKG_PROGRAM_<id> in packages.mk)
packages/<id>/build.py          writes generated files into the directory it is given
```

`architecture` may be left out: it is that of the build. `executables` lists further
files with mode 0755; commands and the program of an application have it anyway.

```sh
python3 tools/mkpkg.py genkey --private me.key --public me.json --id me --name "My key"
python3 tools/mkpkg.py build packages/json --key me.key --arch i686 --add build/json --output json.mpk
python3 tools/mkpkg.py verify json.mpk --public me.json
python3 tools/mkrepo.py --output public_html/minios --key me.key --name "My packages" *.mpk
```

The same input gives the same file (signatures are deterministic, RFC 6979; times come
from `SOURCE_DATE_EPOCH`). `--add` may be repeated.

**Private keys never belong into the source tree.** The build creates
`build/keys/development.key` when it is missing and installs only its public half.
Whoever builds a system can therefore sign packages for it and nobody else can; a
release needs a key that is kept elsewhere: put it at `build/keys/development.key`
before building, or keep `build/keys` between builds, else installed systems do not
trust the packages of the next build.

### In the system build

`packages/packages.mk`, included at the end of the root `Makefile`, builds every
`packages/<id>` for `$(ARCH)` and puts

* the repository into `$(STAGE)/System/Library/Repository`,
* the public key into `$(STAGE)/System/Config/keys/minios-development.json`,

before `rootfs.manifest` is written. `make packages` does only that.

| Package | |
| --- | --- |
| `lighthouse` | Harrow Point Light, a text adventure (C, application in a terminal) |
| `json` | formats, checks, queries and changes JSON (C++, command) |
| `wallpapers-ridge` | two wallpapers for day and night, drawn by `build.py` |

## Tests

`make -C tests/host SUITE=archive` compares with Python's `zipfile`, `tarfile` and `zlib`,
feeds hostile and random files, and runs `zip`, `unzip`, `gzip`, `gunzip`.
`make -C tests/host SUITE=pkg` covers versions, signatures, dependencies, repositories
(directories and a web server), crashes, the command and the sample packages.
`ARGS=http` (or `versions files trust repositories crashes command samples`) runs one part.
