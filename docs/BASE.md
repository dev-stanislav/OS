# lib/base

The C++ foundation of all desktop programs and of several commands. The headers in
`lib/base/include/base` describe every function; this file covers what they share.

| header | contents |
|---|---|
| `strings.h` | UTF-8, splitting, numbers, natural order, sizes |
| `json.h` | JSON values, parser, writer |
| `files.h` | paths, atomic files, directories, `FileOperation`, the trash |
| `prefs.h` | settings |
| `apps.h` | installed applications, file types, launching |
| `system.h` | running commands, authd, users, translations, dates, notifications, log |

Functions report errors through their result and `errno` (or an `error` text); there
are no exceptions. Free functions can be used from any thread. An object belongs to
one thread at a time, except that `Prefs` callbacks come from a thread of the
library and have to pass the news on to their event loop.

`rootPath()` puts `$MINIOS_ROOT` in front of system paths. The variable is for native
tests and tools; it is not set on MiniOS.

## Settings

A domain is a file `<domain>.conf` in `~/Library/Preferences`; missing keys come from the
file with the same name in `/Library/Preferences`, which only authd changes.

    # a comment has its own line
    language = uk
    recent = /Users/ann/a.txt, /Users/ann/b\,c.txt

* `key = value`, blanks around both do not count. Keys consist of letters,
  digits and `. _ - / +`.
* Escapes in values: `\n`, `\r`, `\t`, `\s` (blank at the beginning or end), `\\`.
  Lists are separated by commas; `\,` is a comma in an element.
* Lines that a program does not change stay as they are, comments included.

Writing takes a lock (`.lock` in the directory), reads the file again, applies the
change and replaces the file atomically. Several programs can therefore change
different keys at the same time, and a crash leaves the old or the new file.
Use `update()` for a new value that depends on the old one and `apply()` for several
keys that belong together.

## Translations

The English text in the program is the key:

```cpp
label->setText(tr("Open with"));
title = base::trn("%d item|%d items", n);
```

A catalogue is a text file in UTF-8 with one translation per line:

    # Comment
    Open with = Відкрити за допомогою
    %d item|%d items = %d елемент|%d елементи|%d елементів
    Name \= value = Назва \= значення

* Escapes on both sides: `\n`, `\t`, `\\`, `\=`, `\#`, and `\ ` for a blank at the end.
* Conversions such as `%s` have to be the same and in the same order.
* Plural forms are separated by `|`. English has two, Ukrainian three: 1 елемент,
  2 елементи, 5 елементів.
* Later catalogues win, so an application can translate a text differently.

Texts of the system are in `assets/dist/Locales/uk/system.lang`, installed to
`/System/Library/Locales/uk/`; every `.lang` file there is loaded. An application puts
`uk.lang` into its bundle (`apps/<name>/uk.lang`) and loads it once at the start:

```cpp
base::loadTranslations(bundle + "/uk.lang");
```

The language is the key `language` in the domain `locale`. Missing texts appear in
English. `tests/host/base/tr_test.cpp` shows how to test that a catalogue is complete.

## File types and applications

`fileType()` looks at the extension first and at the first bytes of the contents when
the extension says nothing. `appsForFile()` lists the applications whose `app.json`
names the type or extension; the user's choice is stored in the domain `documents`.
A type `x-scheme-handler/https` stands for links.

`openPath()` and `launchApp()` hand files to a running instance through the window
server or ask the shell (`/Temporary/run/shell-<uid>.sock`) to start the program, so that
it can show progress and notice crashes. Without a shell they start it directly.

## File operations

`FileOperation` copies, moves and removes trees. It runs in the thread that calls it;
`onProgress` returns false to cancel and `onConflict` decides about existing names.
A replaced item is moved aside until the new one is complete, so cancelling or an
error does not lose it. Symbolic links are copied as links and never followed. Moving
within a volume is a rename, otherwise copy and delete.

The trash is the folder `~/.Trash`; `.index.json` in it remembers where the items
came from and when. An item that is not in the index can still be deleted, but not
put back.

## Tests

`make -C tests/host SUITE=base`
