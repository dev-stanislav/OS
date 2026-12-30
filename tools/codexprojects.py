"""Transfer projects to the Codex workspace while its VM is stopped."""
import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import stat
import sys
import tempfile
import zipfile

if __package__:
    from . import fat
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import fat

KIT = Path(__file__).resolve().parents[1] / 'images/codexvm'
SIZE = 128 << 20
MAX_ENTRIES = 8192
EXCLUDE = {'.git', '.svn', '.hg', 'node_modules', '__pycache__', '.venv', '.ssh', '.aws', '.codex'}
DEVICES = {'CON', 'PRN', 'AUX', 'NUL', 'CONIN$', 'CONOUT$'} | {
    name + digit for name in ('COM', 'LPT') for digit in '0123456789¹²³'}


def metadata(path):
    info = path.lstat()
    if (stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
            or not (stat.S_ISREG(info.st_mode) or stat.S_ISDIR(info.st_mode))):
        raise ValueError('Use regular files and folders without links or junctions')
    return info


def segment(name):
    if (not name or name.endswith((' ', '.')) or any(ord(c) < 32 or c in '"*/:<>?\\|' for c in name)
            or name.partition('.')[0].rstrip().upper() in DEVICES):
        raise ValueError('Unsupported project file name')
    return name


def check_path(path):
    if len(path.encode('utf-16-le')) > 500 or path.count('/') >= 32:
        raise ValueError('Project path exceeds 32 components or 250 UTF-16 units')
    return path


@contextmanager
def workspace_lock(kit):
    """Share the same exclusive lock with the console for the lifetime of QEMU."""
    kit.mkdir(parents=True, exist_ok=True)
    metadata(kit)
    path = kit / 'workspace.lock'
    if path.exists() or path.is_symlink():
        metadata(path)
    with path.open('a+b') as lock:
        lock.seek(0)
        try:
            if os.name == 'nt':
                import msvcrt
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as exc:
            raise ValueError('Close the Codex session or project transfer first') from exc
        yield


def workspace(kit):
    path = kit / 'workspace.img'
    if path.exists() or path.is_symlink():
        info = metadata(path)
        if not stat.S_ISREG(info.st_mode) or info.st_size != SIZE:
            raise ValueError('Invalid Codex workspace')
    return path


def publish_new(source, destination):
    if os.name == 'nt':
        os.rename(source, destination)
    else:
        os.link(source, destination)


def create(path):
    with path.open('x+b') as image:
        image.truncate(SIZE)
        fat.format_volume(image, 0, SIZE, 'WORKSPACE')
        image.flush()
        os.fsync(image.fileno())


def prepare_workspace(kit):
    path = workspace(kit)
    if not path.exists():
        with tempfile.TemporaryDirectory(dir=kit) as tmp:
            disk = Path(tmp) / path.name
            create(disk)
            publish_new(disk, path)


def inventory(source):
    files = []
    names = set()
    total = skipped = 0

    def add(path, name):
        nonlocal total, skipped
        info = metadata(path)
        key = check_path(name).casefold()
        if key in names:
            raise ValueError('File names must be unique ignoring case')
        if len(names) >= MAX_ENTRIES:
            raise ValueError('Too many project files or folders')
        names.add(key)
        files.append((path, name, info))
        if stat.S_ISDIR(info.st_mode):
            for child in sorted(path.iterdir()):
                label = child.name.casefold()
                if label in EXCLUDE or label == '.env' or label.startswith('.env.'):
                    skipped += 1
                    continue
                add(child, name + '/' + segment(child.name))
        else:
            total += info.st_size
            if total > SIZE:
                raise ValueError('Project exceeds the 128 MiB workspace')

    if source.name.startswith('.') or source.name.casefold() in EXCLUDE:
        raise ValueError('Select a visible project folder, not a dependency or profile folder')
    if not stat.S_ISDIR(metadata(source).st_mode):
        raise ValueError('Select a project folder')
    add(source, segment(source.name))
    return files, skipped


def import_folder(source, kit=KIT):
    source = Path(source).absolute()
    metadata(source)
    source = source.resolve(strict=True)
    parent = kit.resolve()
    if source == parent or parent in source.parents or source in parent.parents:
        raise ValueError('The project and the Codex disk must be separate')
    items, skipped = inventory(source)
    with workspace_lock(kit), tempfile.TemporaryDirectory(dir=kit) as folder:
        path = workspace(kit)
        staged = Path(folder) / path.name
        previous = None
        if path.exists():
            previous = path.stat()
            with path.open('rb') as current:
                if fat.Fat(current).exists(source.name):
                    raise ValueError('Project already exists. Rename the source folder to import another copy.')
            shutil.copyfile(path, staged)
        else:
            create(staged)
        with staged.open('r+b') as image:
            disk = fat.Fat(image)
            for file, relative, original in items:
                if stat.S_ISDIR(original.st_mode):
                    disk.make_dirs(relative)
                    continue
                now = metadata(file)
                with file.open('rb') as data:
                    actual = os.fstat(data.fileno())
                    if (not os.path.samestat(now, original) or not os.path.samestat(actual, original)
                            or original.st_mtime_ns != actual.st_mtime_ns or original.st_size != actual.st_size):
                        raise ValueError('The source project changed during import')
                    disk.write_stream(relative, data, actual.st_size, min(actual.st_mtime, 4354819198))
                    if data.read(1) or os.fstat(data.fileno()).st_mtime_ns != actual.st_mtime_ns:
                        raise ValueError('The source project changed during import')
            disk.commit()
            image.flush()
            os.fsync(image.fileno())
        if previous:
            current = metadata(path)
            if (not os.path.samestat(current, previous) or current.st_mtime_ns != previous.st_mtime_ns
                    or current.st_size != previous.st_size):
                raise ValueError('The workspace changed during import')
            os.replace(staged, path)
        else:
            publish_new(staged, path)
    return len(items), skipped


def projects(kit=KIT):
    with workspace_lock(kit):
        path = workspace(kit)
        if not path.exists():
            return []
        with path.open('rb') as image:
            disk = fat.Fat(image)
            return sorted(segment(entry.name) for entry in disk.entries(disk.root) if entry.is_dir)


def export_zip(target, project=None, kit=KIT):
    target = Path(target).absolute()
    if target.is_symlink() or target.exists() or target.suffix.lower() != '.zip':
        raise ValueError('Choose a new ZIP file. Existing files are kept.')
    if kit.resolve() in target.resolve().parents:
        raise ValueError('Save the ZIP outside the Codex kit')
    if project is not None:
        segment(project)
    count = total = 0
    seen = set()

    def write(entry, prefix):
        nonlocal count, total
        name = check_path(prefix + segment(entry.name))
        key = name.casefold()
        count += 1
        total += entry.size
        if count > MAX_ENTRIES or total > SIZE or key in seen:
            raise ValueError('Too many files, duplicate names or invalid workspace')
        seen.add(key)
        if entry.is_dir:
            if entry.cluster < 2:
                raise ValueError('Invalid workspace folder')
            archive.writestr(name + '/', b'')
            for child in disk.entries(entry.cluster):
                write(child, name + '/')
        else:
            archive.writestr(name, disk.read(name))

    with workspace_lock(kit), tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        path = workspace(kit)
        if not path.exists():
            raise ValueError('No workspace has been created yet')
        staged = Path(tmp) / 'export.zip'
        with path.open('rb') as image, zipfile.ZipFile(staged, 'x', compression=zipfile.ZIP_DEFLATED) as archive:
            disk = fat.Fat(image)
            if project is None:
                for entry in disk.entries(disk.root):
                    write(entry, '')
            else:
                entry = disk.find(project)
                if not entry or not entry.is_dir:
                    raise ValueError('Select an existing project')
                write(entry, '')
        if not count:
            raise ValueError('The workspace is empty')
        with zipfile.ZipFile(staged) as archive:
            if archive.testzip() is not None:
                raise ValueError('Could not verify the exported ZIP')
        publish_new(staged, target)
    return count


def gui():
    from tkinter import StringVar, Tk, filedialog, ttk
    root = Tk()
    root.title('MiniOS — Codex projects')
    root.resizable(False, False)
    root.bind('<Escape>', lambda event: root.destroy())
    panel = ttk.Frame(root, padding=18)
    panel.pack()
    ttk.Label(panel, text='Codex  /workspace', font=('Segoe UI', 13, 'bold')).pack(anchor='w')
    ttk.Label(panel, text='Close Codex before importing or exporting. Keep the original folder.').pack(
        anchor='w', pady=(4, 12))
    choices = ttk.Combobox(panel, width=56, state='readonly')
    choices.pack(fill='x')
    row = ttk.Frame(panel)
    row.pack(fill='x', pady=12)
    status = StringVar(value='Imports omit .git, dependency folders, local profiles and .env files.')
    ttk.Label(panel, textvariable=status, wraplength=442, justify='left').pack(anchor='w')
    names = []

    def refresh():
        names[:] = projects()
        choices['values'] = ['Entire workspace'] + names
        choices.current(1 if names else 0)

    def transfer(importing):
        try:
            if importing:
                folder = filedialog.askdirectory(parent=root, title='Import a project folder', mustexist=True)
                if not folder:
                    return
                status.set('Copying project to a separate disk…')
                root.update_idletasks()
                imported, skipped = import_folder(Path(folder))
                refresh()
                choices.current(names.index(Path(folder).resolve().name) + 1)
                status.set(f'Imported {imported} entries. Skipped {skipped} files or folders.')
            else:
                index = choices.current()
                if index < 0:
                    refresh()
                    return
                project = names[index - 1] if index else None
                output = filedialog.asksaveasfilename(parent=root, defaultextension='.zip', title='Export a new ZIP',
                                                      initialfile=(project or 'Workspace') + '.zip',
                                                      filetypes=[('ZIP archive', '*.zip')])
                if not output:
                    return
                status.set('Writing a new ZIP…')
                root.update_idletasks()
                count = export_zip(output, project)
                status.set(f'Exported and verified {count} entries.')
        except (ValueError, OSError, fat.FatError, zipfile.BadZipFile) as exc:
            status.set(str(exc))

    def reload():
        try:
            refresh()
        except (ValueError, OSError, fat.FatError) as exc:
            status.set(str(exc))

    ttk.Button(row, text='Import folder…', command=lambda: transfer(True)).pack(side='left')
    ttk.Button(row, text='Export ZIP…', command=lambda: transfer(False)).pack(side='left', padx=8)
    ttk.Button(row, text='Refresh', command=reload).pack(side='right')
    reload()
    root.mainloop()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--list', action='store_true')
    action.add_argument('--import', dest='folder', type=Path)
    action.add_argument('--export', dest='output', type=Path)
    parser.add_argument('--project', help='Single project folder to export instead of the whole disk')
    args = parser.parse_args()
    if args.project is not None and not args.output:
        parser.error('--project requires --export')
    try:
        if args.folder:
            imported, skipped = import_folder(args.folder)
            print(f'Imported {imported} entries. Skipped {skipped} files or folders.')
        elif args.output:
            count = export_zip(args.output, args.project)
            print(f'Exported and verified {count} entries.')
        elif args.list:
            for project in projects():
                print(project)
        else:
            gui()
    except (ImportError, ValueError, OSError, fat.FatError, zipfile.BadZipFile) as exc:
        raise SystemExit('Codex projects: ' + str(exc)) from exc


if __name__ == '__main__':
    main()
