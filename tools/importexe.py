"""Copy applications and game packages into the offline MiniOS Downloads/Windows directory.

The file is input data only. All changes are made to a temporary image on
the same filesystem, checked and installed only after a successful readback.
"""
import argparse
import contextlib
import hashlib
import itertools
import os
from pathlib import Path
import shutil
import stat
import struct
import sys
import tempfile

if __name__ == '__main__':
    sys.path.insert(0, str(Path(__file__).resolve().parent))
import mnfs
import gamepacks

ROOT = Path(__file__).resolve().parents[1]
LIMIT = 32 << 20


def choose_files():
    if os.name != 'nt':
        raise ValueError('Supply the path of a Windows .exe, .zip, .msi or game folder')
    from tkinter import Tk, filedialog
    window = Tk()
    try:
        window.withdraw()
        return filedialog.askopenfilenames(parent=window, title='Import into MiniOS',
                                           filetypes=[('Windows applications and games', '*.exe *.zip *.msi')])
    finally:
        window.destroy()


def read_program(path):
    if path.suffix.lower() != '.exe' or not path.is_file():
        raise ValueError('Choose a regular .exe file')
    name = path.name
    if len(name.encode('utf-8')) > 230 or name.startswith('.') or any(ord(c) < 32 or c in '\\/:' for c in name):
        raise ValueError('Rename the application to a shorter, ordinary file name')
    with path.open('rb') as src:
        data = src.read(LIMIT + 1)
    if len(data) > LIMIT:
        raise ValueError('EXE exceeds the 32 MiB file limit')
    if len(data) < 64 or data[:2] != b'MZ':
        raise ValueError('Not a Windows executable')
    pe, = struct.unpack_from('<I', data, 60)
    if pe < 64 or pe + 24 > len(data) or data[pe:pe + 4] != b'PE\0\0':
        raise ValueError('Missing Windows PE header')
    arch, = struct.unpack_from('<H', data, pe + 4)
    flags, = struct.unpack_from('<H', data, pe + 22)
    if arch not in (0x14c, 0x8664) or flags & 0x2000 or not flags & 2:
        raise ValueError('Choose a native Windows x86 or x64 application')
    optional, = struct.unpack_from('<H', data, pe + 20)
    opt = pe + 24
    directory = 112 if arch == 0x8664 else 96
    if optional < directory or optional > len(data) - opt:
        raise ValueError('Truncated Windows application header')
    magic, = struct.unpack_from('<H', data, opt)
    subsystem, = struct.unpack_from('<H', data, opt + 68)
    if magic != (0x20b if arch == 0x8664 else 0x10b) or subsystem not in (2, 3):
        raise ValueError('Choose a Windows console or desktop application')
    count, = struct.unpack_from('<I', data, opt + directory - 4)
    if count > (optional - directory) // 8:
        raise ValueError('Invalid Windows application directories')
    if count > 14 and struct.unpack_from('<I', data, opt + directory + 14 * 8)[0]:
        raise ValueError('.NET applications require a runtime that MiniOS does not provide')
    return data


@contextlib.contextmanager
def exclusive(path):
    """Use an exclusive Windows file handle or the same byte locks as QEMU."""
    if path.is_symlink() or not path.is_file():
        raise ValueError('Expected a regular MiniOS disk image. Start MiniOS once to create one.')
    if os.name != 'nt':
        with mnfs.open_image(path, write=True) as image:
            yield image
        return
    import ctypes as ct
    import ctypes.wintypes as wt
    import msvcrt
    kernel = ct.WinDLL('kernel32', use_last_error=True)
    create = kernel.CreateFileW
    create.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID, wt.DWORD, wt.DWORD, wt.HANDLE]
    create.restype = wt.HANDLE
    handle = create(str(path), 0x80000000, 0, None, 3, 0, None)
    if handle == wt.HANDLE(-1).value:
        raise OSError('Shut down MiniOS and close the disk image before importing')
    try:
        fd = msvcrt.open_osfhandle(handle, os.O_RDONLY | os.O_BINARY)
    except BaseException:
        kernel.CloseHandle(wt.HANDLE(handle))
        raise
    with os.fdopen(fd, 'rb', buffering=0) as image:
        yield image


def destination(volume, user):
    """Use the guest's account identity for files and any missing directories."""
    if not user or user in ('.', '..') or any(ch in user for ch in '/\\:\n\r'):
        raise ValueError('Invalid MiniOS user name')
    passwd = volume.resolve('/System/Config/passwd')
    if not passwd.is_file or passwd.size > 1024 * 1024:
        raise ValueError('Invalid MiniOS user database')
    for line in volume.read_file(passwd).decode('utf-8').splitlines():
        fields = line.split(':')
        if len(fields) == 7 and fields[0] == user and fields[5] == '/Users/' + user:
            uid, gid = int(fields[2]), int(fields[3])
            break
    else:
        raise ValueError('This MiniOS user does not exist')
    parent = volume.resolve('/Users', follow=False)
    if not parent.is_dir:
        raise ValueError('Missing /Users directory')
    for part in (user, 'Downloads', 'Windows'):
        segment = part.encode('utf-8')
        entry = volume.dir(parent.ino).get(segment)
        if entry is None:
            parent = volume.make_dir(parent, segment, 0o700, uid, gid)
        else:
            parent = volume.inode(entry[0])
            if not parent.is_dir or parent.uid != uid:
                raise ValueError('Destination is not a directory owned by the selected MiniOS user')
    return parent, uid, gid


def prepare(source):
    if source.is_dir():
        name = source.name + '.zip'
        if not source.name or source.name.startswith('.') or len(name.encode('utf-8')) > 230:
            raise ValueError('Select a named game folder')
        return name, gamepacks.pack_directory(source), None
    if source.suffix.lower() == '.msi':
        import msipack
        name = source.stem + '.zip'
        if name.startswith('.') or len(name.encode('utf-8')) > 230:
            raise ValueError('Choose a shorter MSI file name')
        return name, msipack.convert(source), None
    if source.suffix.lower() == '.zip':
        if source.name.startswith('.') or len(source.name.encode('utf-8')) > 230:
            raise ValueError('Choose a shorter ZIP file name')
        return source.name, gamepacks.read_zip(source), None
    data = read_program(source)
    return source.name, data, gamepacks.convert_installer(data)


def copy_programs(image, files, user):
    place = mnfs.locate(image)
    volume = mnfs.Volume(image, *place, write=True)
    folder, uid, gid = destination(volume, user)
    taken = {os.fsdecode(item).casefold() for item in volume.dir(folder.ino)}
    expected = {}
    visible = []

    def put(name, data):
        taken.add(name.casefold())
        volume.make_node(folder, name.encode('utf-8'), stat.S_IFREG | 0o600, uid, gid, data)
        path = f'/Users/{user}/Downloads/Windows/{name}'
        expected[path] = (len(data), hashlib.sha256(data).digest())
        return path

    for desired, data, bundle in files:
        name = desired
        i = 1
        while name.casefold() in taken or (name + '.winzip').casefold() in taken:
            i += 1
            name = f'{desired[:-4]} ({i}){desired[-4:].lower()}'
        visible.append(put(name, data))
        if bundle is not None:
            put(name + '.winzip', bundle)
        del data, bundle
    volume.close()
    os.fsync(image.fileno())
    if mnfs.fsck(image, *place, repair=False):
        raise ValueError('The updated disk did not pass the filesystem check')
    check = mnfs.Volume(image, *place)
    for path, (length, digest) in expected.items():
        node = check.resolve(path, follow=False)
        if (not node.is_file or node.uid != uid or node.gid != gid or node.size != length or
                hashlib.sha256(check.read_file(node)).digest() != digest):
            raise ValueError(f'EXE readback failed for {path}')
    return visible


def import_exe(disk, source, user='user'):
    return import_exes(disk, [source], user)[0]


def import_exes(disk, sources, user='user'):
    """Make one copy and one atomic replacement, even for a multi-file drop."""
    sources = [Path(s) for s in sources]
    if not sources:
        return []
    files = (prepare(path) for path in sources)
    first = next(files)
    disk = Path(disk).absolute()
    with tempfile.TemporaryDirectory(prefix='.minios-import-', dir=disk.parent) as folder:
        clone = Path(folder) / 'disk.img'
        with exclusive(disk) as original:
            before = os.fstat(original.fileno())
            with clone.open('x+b') as image:
                shutil.copyfileobj(original, image, 1 << 20)
                result = copy_programs(image, itertools.chain([first], files), user)
            if os.name != 'nt':
                os.chmod(clone, stat.S_IMODE(before.st_mode))
            if not os.path.samestat(before, disk.stat()) or disk.stat().st_mtime_ns != before.st_mtime_ns:
                raise ValueError('Disk changed during the import')
            if os.name != 'nt':
                os.replace(clone, disk)
        if os.name == 'nt':
            # Windows disallows replacing an open file. The new image is
            # installed with one rename, so a sharing violation is harmless.
            os.replace(clone, disk)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('program', nargs='*')
    parser.add_argument('--from-drop', type=int, default=0, help=argparse.SUPPRESS)
    parser.add_argument('--image', type=Path, default=ROOT / 'images' / 'luma.img')
    parser.add_argument('--user', default='user')
    args = parser.parse_args()
    programs = list(args.program)
    if args.from_drop:
        for i in range(1, args.from_drop + 1):
            path = os.environ.get(f'MINIOS_DROP_{i}')
            if not path:
                raise ValueError('Missing file in EXE drop')
            programs.append(path)
    programs = programs or choose_files()
    if not programs:
        return
    for path in import_exes(args.image, programs, args.user):
        print('Copied into MiniOS:', path)
    print('Start MiniOS, press Win+R, type exe, and open My EXEs.')


if __name__ == '__main__':
    try:
        main()
    except ImportError:
        sys.exit('File picker unavailable. Drag an EXE onto Import EXE.cmd instead.')
    except (OSError, ValueError, mnfs.MnfsError, struct.error) as problem:
        sys.exit('Import failed: ' + str(problem))
