# The command line

This document describes the shell, the commands in `/System/Commands`, process
1 (`init`) with its services, and the accounts. Every program explains itself
with `--help`; `help` in the shell lists everything that is installed.

Sources: `userspace/bin/`, `services/init/`, the shared code in `lib/cmd/`, and
the settings in `rootfs/files/System/Config/`. Tests: `tests/host/shell/`
(`make -C tests/host SUITE=shell`) and `tests/test_shell.py` on the real system.

## Shell

`sh` follows POSIX: pipelines, lists, `if for while until case`, functions with
`local`, redirections including here documents, all kinds of quoting, parameter
expansion (`${x:-y}`, `${x#y}`, ...), arithmetic `$((...))`, command
substitution, globbing, `trap`, `getopts`, aliases, job control. Options: `-c`,
`-s`, `-i`, `-l` and those of `set` (`-e -u -x -n -f -m -v -C -a -b`,
`-o NAME`). There are no arrays, no `[[ ]]` and no process substitution.

| Key | Effect |
| --- | --- |
| Tab | complete commands, files and variables; twice lists the possibilities |
| Up, Down, Ctrl-R | earlier commands, search in them |
| Ctrl-A, Ctrl-E, Ctrl-Left, Ctrl-Right | beginning, end, by words |
| Ctrl-W, Ctrl-U, Ctrl-K, Ctrl-Y | delete a word, to the beginning, to the end; insert it again |
| Ctrl-C, Ctrl-Z, Ctrl-D | stop the program, pause it (`fg`, `bg`), end of input |

A login shell reads `/System/Config/profile` and `~/.profile`, an interactive
one also `~/.shrc`. The history is in `~/.sh_history` (mode 0600). With
`TERM=dumb`, as on the serial line, the line editor is off.

The search path is `/System/Commands:/Library/Commands`; packages install their
commands into the second directory.

## Commands

| Group | Commands |
| --- | --- |
| Files | ls cat cp mv rm mkdir rmdir touch ln readlink realpath stat chmod chown chgrp find tar du basename dirname cmp diff md5sum sha256sum hexdump base64 |
| Text | edit less grep sed sort uniq cut tr wc head tail tee xargs seq yes |
| Processes | ps top kill killall pidof nice sleep env printenv service |
| System | about minifetch uname uptime date cal free df mount umount sync dmesg lspci lsblk hostname reboot poweroff shutdown |
| Accounts | whoami id groups su passwd login useradd usermod userdel groupadd |
| Network | ip ping netstat nslookup nc |
| Terminal | clear reset stty tty |

`gzip`, `gunzip`, `zip`, `unzip`, `minipkg` and `curl` are described in
[PACKAGES.md](PACKAGES.md) and [NETWORKING-CLIENT.md](NETWORKING-CLIENT.md).

Exit status: 0 for success, 1 for problems; `cmp`, `diff`, `grep`, `sort`,
`tar` and `ping` use 2 for errors as usual, `env`, `nice` and `xargs` 126 and 127 when
a program cannot be started.

Differences from other systems worth knowing:

* `rm` never removes `/`, `.` or `..`.
* `tar` writes ustar with pax records, reads GNU long names too, and never
  writes outside of the directory: names with `..` are refused, a leading `/`
  is removed, links are not followed. Set-uid bits survive only with `-p`.
  Compression with `-z` runs `gzip`.
* `edit` saves into a new file that replaces the old one, warns if another
  program changed the file, and keeps the text in `NAME.rescue` if the terminal
  disappears. F1 shows the keys.
* `ip` only shows the network. The settings are in
  `/Library/Preferences/network.conf` (see [NETWORK.md](NETWORK.md)).
* `ps` without options lists the processes of the session; `ps -e`, `ps -ef`
  and `ps aux` list all. The kernel reports only the program name, not the
  arguments.
* `uptime` shows how busy the processor was; MiniOS does not compute load
  averages.
* `cal` uses the Gregorian calendar for every year; weeks start on Monday.

## init and services

The kernel starts `/System/Services/init` as process 1. It mounts `/Temporary`
and the entries of `/System/Config/fstab`, sets host name and time zone (files
`hostname` and `timezone`), creates `/Temporary/run` and missing home
directories from `/System/Config/skel`, and starts the services.

One line of `/System/Config/services` is one service:

    name  restart  user  conditions  [option=value...]  command [argument...]

| Field | Meaning |
| --- | --- |
| restart | `always`, `on-failure`, or `never` (runs once) |
| user | account of the program, `-` for root |
| conditions | `-`, or a comma list of `graphical`, `text`, `live` and start options such as `safe` or `console=ttyS0`; `!` negates |
| `tty=DEVICE` | the program owns this terminal; the output of others goes to the log |
| `term=NAME` | its `TERM` |
| `wait=PATH` | wait until the path exists, at most ten seconds |
| `nice=N` | priority |

A service that ends too early is started again after 0.1 s, then 0.2 s and so
on; after six failures init gives up (not for terminals). If the window server
gives up, init switches to the text console. Messages of init and the output of
the services are in `/Library/Logs/system.log`; at 256 KiB it becomes
`system.1.log`, and three old files are kept.

`service` lists the services; `service start|stop|restart NAME`, `service
status NAME` and `service reload` (after a change of the file) control them.

### Start options

Words on the kernel command line:

| Option | Effect |
| --- | --- |
| `text` | login on the text console instead of the desktop |
| `safe` | the desktop without network and sound; add `text` for the console |
| `recovery` | root shell on the console without password, few services |
| `single` | a root shell before any service starts |
| `test` | no desktop |
| `console=ttyS0` | also a root shell on the first serial port |

`single`, `recovery` and `console=ttyS0` give root rights without a password:
whoever can change the start options controls the machine anyway.

### Stopping

`poweroff`, `reboot` and `shutdown [-r|-H] [now|+MINUTES|HH:MM]` ask init, which
stops the services in reverse order, sends all processes SIGTERM and later
SIGKILL, unmounts the filesystems and calls the kernel. Members of `wheel` may
do this. Signals to process 1 do the same: SIGTERM powers off, SIGINT restarts,
SIGUSR2 halts.

### Control socket

`/Temporary/run/init.sock` is a `SOCK_SEQPACKET` socket. A packet is one
request; init knows the user from `SO_PEERCRED`.

| Request | Allowed for | Answer |
| --- | --- | --- |
| `list`, `status NAME` | everyone | packets `service NAME STATE PID SECONDS RESTARTS TEXT`, then `ok` |
| `start NAME`, `stop NAME`, `restart NAME`, `reload` | root | `ok` |
| `poweroff`, `reboot`, `halt` | wheel | `ok` |

A failure is answered with `error TEXT`. States: `stopped`, `waiting`,
`running`, `stopping`, `failed`, `missing`.

## Accounts

| Name | Numbers | Password | Groups |
| --- | --- | --- | --- |
| root | uid 0, gid 0 | `root` | wheel |
| user | uid 1000, gid 100 | `user` | users, wheel |

**These passwords are defaults for development.** Change them with `passwd`
before the machine is reachable by others.

`/System/Config/passwd` and `group` have the traditional format; `shadow` (mode
0600) holds `$pbkdf2-sha256$ROUNDS$SALT$KEY`, with salt and key in Base64
without padding and with `.` instead of `+` (the format of Python's passlib). A
`!` in front locks an account. Changes go into a new file that replaces the old
one under a lock, so an interrupted change leaves the old state.

`su` and `passwd` are set-uid root. Only members of `wheel` can become root
with `su`.
