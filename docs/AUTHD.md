# The authorisation service

`/System/Services/authd` runs as root and is the only way for programs of ordinary
users to change the system. Settings, the login window, Files, Disks and the App
Center use it through `base::AdminConnection` (`base/system.h`).

## Connection

`/Temporary/run/auth.sock` is a `SOCK_SEQPACKET` socket: one JSON object per
packet, at most 32 KiB, UTF-8. The kernel (`SO_PEERCRED`) tells authd who is
calling; nothing in a message can change that. Requests of one connection are
handled one after the other. A person can have 8 connections, all people
together 24; root always gets one more.

A request has the member `op` and the fields below, nothing else: unknown or
repeated fields, wrong types and control characters are refused. An answer is

    {"ok": true, ...}
    {"ok": false, "code": C, "error": T, "detail": D}

`error` is an English sentence that `AdminConnection` translates with the system
catalogue; the optional `detail` is technical. Packets without `ok` before the
answer report progress. The codes:

| code | meaning |
|---|---|
| `auth_required` | send `authorize`, then the request again |
| `denied` | wrong password, or never allowed |
| `throttled` | too many wrong passwords; `retry_after` seconds |
| `failed` | everything else |

## Rights

* **Administrators** are the members of the group `wheel`.
* `authorize` with the password of an administrator unlocks **this connection** for
  5 minutes. Without `user` it is the caller's own password; a person who is not
  an administrator can let one type name and password. The membership is
  checked again with every request. Closing the connection ends it.
* Root is always authorised.
* Wrong passwords: attempts are counted per caller and account, and per caller
  for all accounts. The first three are free, then the delay doubles from 1 to 60
  seconds; 15 minutes without an attempt or the right password reset it. The
  counters belong to the caller, so nobody can lock out somebody else. An
  attempt counts before the password is checked, which makes parallel attempts
  useless. Unknown names cost the same time as known ones.

## Requests

"Admin" needs an authorised connection. Fields in brackets are optional.

| op | fields | who |
|---|---|---|
| `verify` | `user`, `password` | root for everybody (login window), others for themselves (screen lock) |
| `authorize` | `password`, [`user`] | everybody; answers `seconds` |
| `deauthorize` | | everybody |
| `status` | | everybody; answers `user`, `admin`, `authorized`, `seconds` |
| `power` | `action`: `restart`, `off` | everybody |
| `user_password` | `name`, `new`, [`old`] | own password with `old`, others: Admin |
| `user_full_name` | `name`, `full_name` | own, others: Admin |
| `user_add` | `name`, `full_name`, `password`, [`admin`] | Admin; answers `uid` |
| `user_remove` | `name`, [`delete_home`] | Admin |
| `user_admin` | `name`, `admin` | Admin |
| `time_set` | `unix` (2020 to 2100) | Admin |
| `timezone_set` | `zone`, a name of `minios_timezone_name()` | Admin |
| `hostname_set` | `name` | Admin |
| `network_set` | `interface`, `mode`: `dhcp`, `static`, `off`; for `static` `address`, `netmask`, [`gateway`]; [`dns`], [`mtu`] | Admin; answers `applied` |
| `prefs_set` | `domain`, `key`, [`value`] (missing: remove) | Admin |
| `service` | `name`, `action`: `start`, `stop`, `restart` | Admin |
| `package_install` | `id` (`name` or `name@version`) or `path` (a `.mpk` file), [`allow_unsigned`], [`allow_downgrade`] | Admin; progress, answers `changes` |
| `package_remove` | `id` | Admin; progress |
| `update_apply` | [`path`]; without it everything is updated | Admin; progress |
| `mount` | `device`, [`name`], [`type`: `mnfs`, `fat`], [`readonly`] | removable disks everybody, others Admin; answers `path`, `type` |
| `unmount` | `device` | the same |
| `format` | `device`, `type`: `mnfs`, `fat32`, [`label`], `confirm`, `size` | Admin; progress |
| `check` | `device`, [`repair`] | Admin; progress, answers `clean`, `repaired`, `output` |

`mount`, `format`, packages and `check` can take long: use a worker thread and a
long timeout. authd finishes a request even when the caller goes away.

## What the operations do

**Users.** authd edits `passwd`, `group` and `shadow` in `/System/Config`. A lock
(`.pwd.lock`) covers the three, every file is replaced atomically and lines it does
not understand are kept. Names match `[a-z][a-z0-9_-]{0,31}`; passwords have 4
characters or more. A new account gets the next uid above all accounts *and* all
owners of folders in `/Users`, the group `users` (100), and a home directory from
`/System/Config/skel` with the standard folders. The line in `passwd` is written
last, so a crash never leaves half an account that works. The last administrator can
neither be removed nor lose the right, and an account with running processes stays.

**Time zone and name** are stored in `/Library/Preferences/timezone` and
`/System/Config/hostname`.

**Network.** The keys `<interface>.mode`, `.address` (with `/bits`), `.gateway`, `.dns`
and `.mtu` in `/Library/Preferences/network.conf` change together. `networkd` watches
the file and configures the interface; `applied` is false when it is not running.

**Preferences** go to `/Library/Preferences/<domain>.conf`, the defaults of all
users. Domains: `appearance`, `desktop`, `input`, `display`, `sound`, `locale`,
`notifications`, `security`, `documents`.

**Power and services** are requests to the control socket of init
(`services/init/control.c`).

**Packages** are installed by `/System/Commands/minipkg --json`, one operation at a
time. Its events (`{"event": "progress", "stage", "package", "done", "total"}`,
`{"event": "warning", "text"}`) are passed on as progress. `error` may be a text of
minipkg.

**Volumes** are mounted at `/Volumes/<name>` with `nosuid` and `nodev`; files on FAT
belong to the caller. Formatting runs `/System/Commands/mkfs -t TYPE [-L LABEL]
/dev/DEVICE`, checking `/System/Commands/fsck -n|-y /dev/DEVICE` (0 no errors, 1
corrected, 4 errors left). Formatting is refused for

* the disk with the running system and all its partitions,
* anything that is mounted, or contains or belongs to something mounted,
* read-only disks,
* requests in which `confirm` is not the device's name or `size` not its size in
  bytes. Both have to come from what the user saw and confirmed.

## Log

Every request except `status` is logged with its fields, caller and result. Fields
that hold passwords are never logged, and messages are wiped from memory after use.

## Tests

`make -C tests/host SUITE=authd` replaces the kernel (`authd::Platform`) and runs
everything else for real, including the socket, accounts in a temporary root, a fuzz
test and crashes during changes of the user database. Creating accounts and the test
with a second user need root and are skipped otherwise.
