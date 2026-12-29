"""Read an MSI's File table and embedded cabinet streams without installing it.

Only database queries are used. Windows Installer never evaluates the UI,
conditions, registry, custom actions or installation sequence. The result is
a ZIP for the same MiniOS package review used by folder and game imports.
"""
import ctypes as ct
from contextlib import contextmanager
import os
from pathlib import Path
import tempfile
import time

import gamepacks as packs


def check(code):
    if code:
        raise ValueError(f'Cannot read MSI database (Windows Installer error {code})')


class Database:
    def __init__(self, filename):
        if os.name != 'nt':
            raise ValueError('Import MSI packages from Windows')
        self.msi = ct.WinDLL('msi')
        handle = ct.c_uint
        text = ct.c_wchar_p
        ptr = ct.POINTER(handle)
        for name, args in (
                ('MsiOpenDatabaseW', [text, text, ptr]),
                ('MsiDatabaseOpenViewW', [handle, text, ptr]),
                ('MsiViewExecute', [handle, handle]),
                ('MsiViewFetch', [handle, ptr]),
                ('MsiRecordGetStringW', [handle, handle, text, ptr]),
                ('MsiRecordReadStream', [handle, handle, ct.c_void_p, ptr]),
                ('MsiCloseHandle', [handle])):
            fn = getattr(self.msi, name)
            fn.argtypes, fn.restype = args, ct.c_uint
        self.db = handle()
        # NULL persistence mode is MSIDBOPEN_READONLY.
        check(self.msi.MsiOpenDatabaseW(str(filename), None, ct.byref(self.db)))

    def close(self):
        self.msi.MsiCloseHandle(self.db)

    @contextmanager
    def view(self, sql):
        view = ct.c_uint()
        check(self.msi.MsiDatabaseOpenViewW(self.db, sql, ct.byref(view)))
        try:
            check(self.msi.MsiViewExecute(view, 0))
            yield view
        finally:
            self.msi.MsiCloseHandle(view)

    def field(self, record, index):
        buf = ct.create_unicode_buffer(1025)
        count = ct.c_uint(len(buf))
        check(self.msi.MsiRecordGetStringW(record, index, buf, ct.byref(count)))
        return buf.value

    def read(self, table, columns):
        # Only the fixed table and column identifiers below enter SQL.
        fields = ', '.join('`' + name + '`' for name in columns)
        with self.view('SELECT ' + fields + ' FROM `' + table + '`') as view:
            rows = []
            while True:
                record = ct.c_uint()
                code = self.msi.MsiViewFetch(view, ct.byref(record))
                if code == 259:  # ERROR_NO_MORE_ITEMS
                    return rows
                check(code)
                try:
                    if len(rows) >= packs.MAX_FILES * 2:
                        raise ValueError('MSI table exceeds the file count limit')
                    rows.append(tuple(self.field(record, i + 1) for i in range(len(columns))))
                finally:
                    self.msi.MsiCloseHandle(record)

    def tables(self):
        return (self.read('Directory', ['Directory', 'Directory_Parent', 'DefaultDir']),
                self.read('Component', ['Component', 'Directory_']),
                self.read('File', ['File', 'Component_', 'FileName', 'FileSize', 'Sequence']),
                self.read('Media', ['LastSequence', 'Cabinet']))

    def cabinets(self, wanted):
        remaining = packs.MAX_ARCHIVE
        streams = {}
        block = ct.create_string_buffer(65536)
        with self.view('SELECT `Name`, `Data` FROM `_Streams`') as view:
            for _ in range(packs.MAX_FILES * 2):
                record = ct.c_uint()
                code = self.msi.MsiViewFetch(view, ct.byref(record))
                if code == 259:
                    break
                check(code)
                try:
                    name = self.field(record, 1)
                    if name not in wanted:
                        continue
                    if name in streams:
                        raise ValueError('Duplicate cabinet stream')
                    data = bytearray()
                    while True:
                        count = ct.c_uint(len(block))
                        check(self.msi.MsiRecordReadStream(record, 2, block, ct.byref(count)))
                        if not count.value:
                            break
                        remaining -= count.value
                        if remaining < 0:
                            raise ValueError('MSI cabinets exceed the size limit')
                        data.extend(block.raw[:count.value])
                    streams[name] = data
                finally:
                    self.msi.MsiCloseHandle(record)
        if set(streams) != set(wanted):
            raise ValueError('Could not find every embedded cabinet')
        return streams


def target_name(value):
    # Target:Source and short|long are MSI metadata, never host file paths.
    name = value.split(':', 1)[0].split('|', 1)[-1]
    if '/' in name or '\\' in name:
        raise ValueError('MSI name contains a path separator')
    return packs.clean_name(name)


def plan(directories, components, files, media):
    dirs = {key: (parent, value) for key, parent, value in directories}
    parents = dict(components)
    if len(dirs) != len(directories) or len(parents) != len(components):
        raise ValueError('Duplicate directory or component key in MSI')
    if not 0 < len(files) < packs.MAX_FILES or not 0 < len(media) <= 16:
        raise ValueError('MSI is empty or contains too many entries')
    cabinets = {}
    previous = 0
    total = 0
    order = sorted((int(seq), key, component, filename, int(size))
                   for key, component, filename, size, seq in files)
    if len({item[1] for item in order}) != len(order):
        raise ValueError('Duplicate MSI file key')
    cursor = 0
    for last, cabinet in sorted((int(last), cabinet) for last, cabinet in media):
        if last <= previous or not cabinet.startswith('#') or len(cabinet) < 2 or cabinet[1:] in cabinets:
            raise ValueError('Only standalone MSI packages with embedded cabinets are supported')
        members = []
        while cursor < len(order) and order[cursor][0] <= last:
            seq, key, component, filename, size = order[cursor]
            if seq <= previous or not key or not 0 <= size <= packs.LIMIT:
                raise ValueError('Invalid MSI file sequence or size')
            previous = seq
            total += size
            if total > packs.LIMIT:
                raise ValueError('Unpacked game files exceed 32 MiB')
            names = [target_name(filename)]
            directory = parents.get(component)
            seen = set()
            while directory != 'TARGETDIR':
                if directory not in dirs or directory in seen or len(seen) >= 16:
                    raise ValueError('Invalid MSI directory tree')
                if directory in ('WindowsFolder', 'SystemFolder', 'System64Folder', 'FontsFolder',
                                 'StartupFolder', 'ProgramMenuFolder', 'DesktopFolder', 'StartMenuFolder'):
                    raise ValueError('The MSI includes system files or shortcuts outside its app folder')
                seen.add(directory)
                parent, value = dirs[directory]
                if directory not in ('ProgramFilesFolder', 'ProgramFiles64Folder') and value.split(':', 1)[0] != '.':
                    names.append(target_name(value))
                directory = parent
            members.append((key, packs.clean_name('/'.join(reversed(names))), size))
            cursor += 1
        if not members:
            raise ValueError('Empty MSI cabinet')
        cabinets[cabinet[1:]] = members
        previous = last
    if cursor != len(files):
        raise ValueError('Incomplete MSI media table')
    return cabinets


def read_cabinet(tool, tmp, data, members, result, deadline):
    # 7-Zip streams files in cabinet order. Require the same order, keys and
    # sizes as the database before splitting the bounded output in memory.
    (Path(tmp) / 'files.cab').write_bytes(data)
    flags = ['-tCab', '-y', '-p-', '-sccUTF-8', '-spd', '-ssc']
    table = packs.output([tool, 'l', *flags, '-slt', '-ba', '--', 'files.cab'], tmp, 2 << 20, deadline)
    records = [(key, int(size)) for key, _, size in packs.listing(table)]
    if records != [(key, size) for key, _, size in members]:
        raise ValueError('MSI file keys or sizes do not match the embedded cabinet')
    expected = sum(size for _, _, size in members)
    raw = packs.output([tool, 'x', *flags, '-so', '--', 'files.cab'], tmp, expected, deadline)
    if len(raw) != expected:
        raise ValueError('Incomplete MSI cabinet data')
    offset = 0
    for _, name, size in members:
        result.add(name, raw[offset:offset + size])
        offset += size


def convert(path):
    if not path.is_file() or packs.is_link(path) or path.stat().st_size > packs.MAX_ARCHIVE:
        raise ValueError('Select a standalone MSI of at most 33 MiB')
    tool = packs.seven_zip()
    if not tool:
        raise ValueError('7-Zip is needed on Windows to import an MSI')
    with path.open('rb') as source:
        data = source.read(packs.MAX_ARCHIVE + 1)
    if len(data) > packs.MAX_ARCHIVE or not data.startswith(bytes.fromhex('d0cf11e0a1b11ae1')):
        raise ValueError('Invalid MSI file')
    with tempfile.TemporaryDirectory(prefix='minios-msi-') as tmp:
        local = Path(tmp) / 'setup.msi'
        local.write_bytes(data)
        db = Database(local)
        try:
            contents = plan(*db.tables())
            cabinets = db.cabinets(contents)
        finally:
            db.close()
        deadline = time.monotonic() + 90
        result = packs.Contents()
        try:
            for name, members in contents.items():
                read_cabinet(tool, tmp, cabinets[name], members, result, deadline)
            return result.finish()
        finally:
            result.zip.close()
