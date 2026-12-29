"""Prepare game resources for the MiniOS package reader, without executing input.

A plain ZIP passes through unchanged. For an explicitly selected folder or
an NSIS / 7z self-extractor, stream data into a bounded, ordinary ZIP. The
Windows stub and its setup script are never started.
"""
import hashlib
import io
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile
import threading
import time
import zipfile

LIMIT = 32 << 20
MAX_FILES = 512
MAX_ARCHIVE = LIMIT + (1 << 20)
MARKER = '.source-id'


def clean_name(name):
    name = name.replace('\\', '/').rstrip('/')
    parts = name.split('/')
    if (not name or len(name.encode('utf-8')) > 240 or len(parts) > 13 or
            any(not p or p.startswith('.') or p.endswith(('.', ' ')) for p in parts) or
            any(ord(ch) < 32 or ord(ch) == 127 or ch in ':*?"<>|' for ch in name)):
        raise ValueError('Unsupported file name in game package')
    return name


class Contents:
    def __init__(self, source=None):
        self.remaining = LIMIT
        self.names = set()
        self.buffer = io.BytesIO()
        self.zip = zipfile.ZipFile(self.buffer, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=3)
        if source is not None:
            self.zip.writestr(MARKER, hashlib.sha256(source).hexdigest())

    def add(self, name, data):
        name = clean_name(name)
        if name.casefold() in self.names:
            raise ValueError(f'Duplicate game file: {name}')
        self.remaining -= len(data)
        if len(self.names) >= MAX_FILES - 1 or self.remaining < 0:
            raise ValueError('Game package exceeds the 32 MiB or file count limit')
        self.names.add(name.casefold())
        self.zip.writestr(name, data)

    def finish(self):
        self.zip.close()
        if not any(name.endswith('.exe') for name in self.names):
            raise ValueError('The selected package contains no application EXE')
        return self.buffer.getvalue()


def is_link(path):
    info = path.lstat()
    return stat.S_ISLNK(info.st_mode) or bool(getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT)


def pack_directory(path):
    if is_link(path):
        raise ValueError('Select a game directory, not a link')
    data = Contents()

    def visit(folder, level):
        if level > 12:
            raise ValueError('Game directory is too deep')
        for item in sorted(folder.iterdir()):
            if item.name.startswith('.'):
                continue
            if is_link(item):
                raise ValueError('Game folders cannot contain links or junctions')
            if item.is_dir():
                visit(item, level + 1)
            elif item.is_file():
                with item.open('rb') as f:
                    data.add(item.relative_to(path).as_posix(), f.read(data.remaining + 1))
            else:
                raise ValueError('Only regular files can be imported')

    visit(path, 0)
    return data.finish()


def read_zip(path):
    with path.open('rb') as f:
        data = f.read(MAX_ARCHIVE + 1)
    if len(data) > MAX_ARCHIVE:
        raise ValueError('ZIP file is too large')
    try:
        with zipfile.ZipFile(io.BytesIO(data)) as package:
            items = package.infolist()
            if len(items) > MAX_FILES or sum(item.file_size for item in items) > LIMIT:
                raise ValueError('Game package exceeds the 32 MiB or file count limit')
            for item in items:
                clean_name(item.filename)
                if item.flag_bits & 1 or item.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                    raise ValueError('Use an unencrypted ZIP with stored or deflated files')
                if stat.S_ISLNK(item.external_attr >> 16):
                    raise ValueError('Game ZIP cannot contain symlinks')
            if not any(item.filename.lower().endswith('.exe') for item in items):
                raise ValueError('The selected archive does not include an EXE')
            if package.testzip() is not None:
                raise ValueError('ZIP verification failed')
    except (zipfile.BadZipFile, NotImplementedError, RuntimeError) as exc:
        raise ValueError('Damaged or unsupported ZIP file') from exc
    return data


def seven_zip():
    if os.name == 'nt':
        for variable in ('ProgramW6432', 'ProgramFiles', 'ProgramFiles(x86)'):
            root = os.environ.get(variable)
            if root:
                tool = Path(root) / '7-Zip' / '7z.exe'
                if tool.is_file():
                    return str(tool)
    else:
        return shutil.which('7zz') or shutil.which('7z')
    return None


def output(args, work, limit, deadline):
    # Stream to a pipe, not an extraction directory. In particular, NSIS
    # listings often omit sizes. Never rely on the header to bound output.
    remaining = deadline - time.monotonic()
    if remaining <= 0:
        raise ValueError('Package conversion timed out')
    with subprocess.Popen(args, cwd=work, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0)) as process:
        timer = threading.Timer(remaining, process.kill)
        timer.start()
        try:
            data = process.stdout.read(limit + 1)
            if len(data) > limit:
                raise ValueError('Package exceeds the size limit')
            if process.wait() != 0:
                raise ValueError('7-Zip could not read this package. Use an unencrypted standalone game.')
            return data
        finally:
            timer.cancel()
            if process.poll() is None:
                process.kill()


def listing(data):
    entries = data.decode('utf-8-sig').replace('\r\n', '\n').strip().split('\n\n')
    if len(entries) > MAX_FILES:
        raise ValueError('Too many files in installer')
    for item in entries:
        props = {}
        for line in item.splitlines():
            key, sep, value = line.partition(' = ')
            if not sep or key in props:
                raise ValueError('Invalid 7-Zip listing')
            props[key] = value
        if props.get('Folder') == '+' or props.get('Attributes', '').startswith('D'):
            continue
        if props.get('Encrypted') == '+' or props.get('Symbolic Link') or props.get('Hard Link'):
            raise ValueError('Encrypted or linked installer entries are not supported')
        original = props.get('Path', '')
        name = original.replace('\\', '/')
        if name.lower().startswith('$instdir/'):
            name = name.split('/', 1)[1]
        if name.startswith('$') or name.rsplit('/', 1)[-1].lower().startswith('unins'):
            continue
        name = clean_name(name)
        if any(part.startswith('@') for part in name.split('/')):
            raise ValueError('Unsupported installer entry')
        yield original, name, props.get('Size', '')


def convert_installer(data):
    # A real ZIP with a PE prefix is handled directly by the guest ZIP reader.
    if zipfile.is_zipfile(io.BytesIO(data)):
        return None
    if b'\xef\xbe\xad\xdeNullsoftInst' in data:
        kind = 'Nsis'
    elif b'7z\xbc\xaf\x27\x1c' in data:
        kind = '7z'
    else:
        return None
    tool = seven_zip()
    if not tool:
        raise ValueError('7-Zip is needed on Windows to import this installer')
    result = Contents(data)
    with tempfile.TemporaryDirectory(prefix='minios-game-') as tmp:
        # No sibling volumes, absolute paths or package-provided switches.
        (Path(tmp) / 'input.bin').write_bytes(data)
        flags = ['-t' + kind, '-y', '-p-', '-sccUTF-8', '-spd', '-ssc']
        deadline = time.monotonic() + 90
        table = output([tool, 'l', *flags, '-slt', '-ba', '--', 'input.bin'], tmp, 2 << 20, deadline)
        for original, name, size in listing(table):
            if size and int(size) > result.remaining:
                raise ValueError('Unpacked game files exceed 32 MiB')
            entry = output([tool, 'x', *flags, '-so', '--', 'input.bin', original], tmp, result.remaining, deadline)
            if size and len(entry) != int(size):
                raise ValueError('Unexpected installer entry size')
            result.add(name, entry)
    return result.finish()
