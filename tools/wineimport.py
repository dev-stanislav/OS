"""Prepare an offline read-only installation drive for the MiniOS Wine guest."""
import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import stat
import struct
import sys
import tempfile
import zipfile
import zlib

if __package__:
    from . import fat
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import fat

OUT = Path(__file__).resolve().parents[1] / 'images/winevm'
MAX_DATA = 2 << 30
MAX_ENTRIES = 16384


def metadata(path):
    st = path.lstat()
    if (stat.S_ISLNK(st.st_mode) or getattr(st, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
            or not (stat.S_ISDIR(st.st_mode) or stat.S_ISREG(st.st_mode))):
        raise ValueError('Select regular files and folders without links')
    return st


def inventory(source, destination):
    items = []
    total = 0
    names = set()

    def visit(path, depth):
        nonlocal total
        if depth > 32 or len(items) >= MAX_ENTRIES:
            raise ValueError('Too many files or subfolders')
        info = metadata(path)
        name = path.relative_to(source.parent).as_posix()
        if name.casefold() in names or len(name.encode('utf-16-le')) > 500:
            raise ValueError('Names must be unique ignoring case and at most 250 UTF-16 units')
        names.add(name.casefold())
        if stat.S_ISDIR(info.st_mode):
            items.append((name, path, info))
            for child in path.iterdir():
                visit(child, depth + 1)
        else:
            total += info.st_size
            if total > MAX_DATA:
                raise ValueError('Choose a file or folder up to 2 GiB')
            items.append((name, path, info))

    if not source.name or source == destination or source in destination.parents:
        raise ValueError('Select only the desired game or setup folder')
    visit(source, 0)
    return items, total


@contextmanager
def writable_media(destination, count, total):
    # Reserve space for both allocation tables, long names and cluster padding.
    size = max(48 << 20, (total + total // 16 + count * 8192 + (4 << 20) + 511) & ~511)
    with destination.open('xb+') as image:
        image.truncate(size)
        fat.format_volume(image, 0, size, 'MEDIA')
        disk = fat.Fat(image)
        yield disk
        disk.commit()
        image.flush()
        os.fsync(image.fileno())


def volume(source, destination):
    items, total = inventory(source, destination)
    with writable_media(destination, len(items), total) as disk:
        for name, path, original in items:
            if stat.S_ISDIR(original.st_mode):
                disk.make_dirs(name)
                continue
            current = metadata(path)
            with path.open('rb') as src:
                actual = os.fstat(src.fileno())
                if (not os.path.samestat(actual, original) or not os.path.samestat(current, original)
                        or actual.st_size != original.st_size or actual.st_mtime_ns != original.st_mtime_ns):
                    raise ValueError('Input changed during import')
                disk.write_stream(name, src, actual.st_size, min(actual.st_mtime, 4354819198))
                if src.read(1) or os.fstat(src.fileno()).st_mtime_ns != actual.st_mtime_ns:
                    raise ValueError('Input changed during import')


def archive(source, destination):
    # Archive paths only become entries on D:. Never extract them to Windows.
    if metadata(source).st_size > MAX_DATA + (32 << 20):
        raise ValueError('Choose a smaller ZIP archive')
    try:
        with zipfile.ZipFile(source) as package:
            entries = {}
            total = 0
            if not 0 < len(package.infolist()) <= MAX_ENTRIES:
                raise ValueError('Empty ZIP or too many files')
            for item in package.infolist():
                if (item.flag_bits & 1 or item.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED)
                        or stat.S_IFMT(item.external_attr >> 16) not in (0, stat.S_IFREG, stat.S_IFDIR)):
                    raise ValueError('Use a ZIP with regular unencrypted files')
                name = item.filename.replace('\\', '/').rstrip('/')
                parts = name.split('/')
                if (len(parts) > 32 or len(name.encode('utf-16-le')) > 500 or '\0' in item.orig_filename
                        or any(not part or part.endswith(('.', ' ')) for part in parts)
                        or any(ord(c) < 32 or c in ':*?"<>|' for c in name)):
                    raise ValueError('Invalid file name in ZIP')
                total += item.file_size
                if total > MAX_DATA:
                    raise ValueError('Unpacked ZIP exceeds 2 GiB')
                for index in range(1, len(parts) + 1):
                    path = '/'.join(parts[:index])
                    key = path.casefold()
                    entry = item if index == len(parts) and not item.is_dir() else None
                    if key in entries and (entry or entries[key] != (path, None)):
                        raise ValueError('Duplicate or conflicting name in ZIP')
                    entries[key] = (path, entry)
                if len(entries) > MAX_ENTRIES:
                    raise ValueError('Too many files or folders')
            with writable_media(destination, len(entries), total) as disk:
                for name, entry in entries.values():
                    if entry is None:
                        disk.make_dirs(name)
                        continue
                    with package.open(entry) as data:
                        disk.write_stream(name, data, entry.file_size)
                        if data.read(1):
                            raise ValueError('ZIP size mismatch')
    except (zipfile.BadZipFile, NotImplementedError, EOFError, zlib.error) as exc:
        raise ValueError('Damaged or unsupported ZIP') from exc


def iso(source, destination):
    info = metadata(source)
    if not stat.S_ISREG(info.st_mode) or info.st_size > 8 << 30 or info.st_size % 2048:
        raise ValueError('Select an ISO 9660 image up to 8 GiB')
    with source.open('rb') as src:
        # Bootable discs may start with a boot record instead of the PVD.
        src.seek(16 * 2048)
        found = False
        for index in range(64):
            descriptor = src.read(2048)
            if len(descriptor) != 2048 or descriptor[1:7] != b'CD001\1':
                raise ValueError('Missing ISO 9660 volume descriptor')
            if descriptor[0] == 1:
                sectors, = struct.unpack_from('<I', descriptor, 80)
                block, = struct.unpack_from('<H', descriptor, 128)
                if block != 2048 or not index + 18 <= sectors <= info.st_size // block:
                    raise ValueError('Invalid or truncated ISO 9660 volume')
                found = True
            if descriptor[0] == 255 and found:
                break
        else:
            raise ValueError('Missing ISO 9660 volume terminator')
        src.seek(0)
        with destination.open('xb') as dest:
            shutil.copyfileobj(src, dest, length=1 << 20)
            actual = os.fstat(src.fileno())
            if (not os.path.samestat(info, actual) or dest.tell() != info.st_size
                    or actual.st_mtime_ns != info.st_mtime_ns):
                raise ValueError('Input changed during import')
            dest.flush()
            os.fsync(dest.fileno())


def prepare(source, kit=OUT):
    source = source.absolute()
    kit = kit.absolute()
    if kit.exists():
        metadata(kit)
    kit = kit.resolve()
    metadata(source)
    source = source.resolve(strict=True)
    if source == kit or kit in source.parents or source in kit.parents:
        raise ValueError('The installation source and Wine disks must be separate')
    kit.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=kit) as folder:
        media = Path(folder) / 'media.img'
        if source.is_file() and source.suffix.lower() == '.iso':
            iso(source, media)
        elif source.is_file() and source.suffix.lower() == '.zip':
            archive(source, media)
        else:
            volume(source, media)
        # Only replace the removable media. The installed applications on
        # library.qcow2 and the originals on Windows stay unchanged.
        os.replace(media, kit / media.name)


def choose_source():
    try:
        from tkinter import Tk, filedialog, ttk
    except ImportError as exc:
        raise ValueError('Install Python with Tk or drop a file or folder on Import Wine.cmd') from exc
    window = Tk()
    window.title('MiniOS — Wine')
    window.resizable(False, False)
    selection = None

    def choose(folder):
        nonlocal selection
        if folder:
            path = filedialog.askdirectory(parent=window, title='Game folder', mustexist=True)
        else:
            path = filedialog.askopenfilename(parent=window, title='Windows installer or game disc',
                                              filetypes=[('Programs and discs', '*.exe *.msi *.iso *.zip'),
                                                         ('All files', '*')])
        if path:
            selection = Path(path)
            window.destroy()

    content = ttk.Frame(window, padding=18)
    content.pack()
    ttk.Label(content, text='Choose media for Wine drive D:', font=('Segoe UI', 12, 'bold')).grid(
        row=0, columnspan=2, sticky='w')
    ttk.Label(content, text='This replaces the disc in D: and keeps installed programs on C:.').grid(
        row=1, columnspan=2, sticky='w', pady=(4, 16))
    ttk.Button(content, text='EXE, MSI, ISO or ZIP…', command=lambda: choose(False)).grid(
        row=2, column=0, sticky='ew', padx=(0, 5))
    ttk.Button(content, text='Game folder…', command=lambda: choose(True)).grid(
        row=2, column=1, sticky='ew', padx=(5, 0))
    window.bind('<Escape>', lambda event: window.destroy())
    window.mainloop()
    return selection


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', nargs='?', type=Path, help='Game directory, setup file, ZIP or ISO 9660 image')
    args = parser.parse_args()
    try:
        source = args.source or choose_source()
        if not source:
            return
        print('Preparing Wine drive D: ...', flush=True)
        prepare(source)
    except (OSError, ValueError, fat.FatError) as exc:
        raise SystemExit('Wine import: ' + str(exc)) from exc
    print('Drive D: is ready. Open Win+R in MiniOS, type wine and double-click the program.')


if __name__ == '__main__':
    main()
