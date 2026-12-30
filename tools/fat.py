#!/usr/bin/env python3
"""Make FAT32 volumes and copy files into them on the build machine.

    fat.py mkfs IMAGE [--size-mb N] [--label L]
    fat.py ls   IMAGE [PATH]
    fat.py cat  IMAGE PATH
    fat.py put  IMAGE FILE PATH         replaces PATH, creates its directories
    fat.py rm   IMAGE PATH

Works on a plain volume image or on a partition of a disk image (--partition N
or --offset BYTES; a FAT partition is found automatically).  Long names are
stored the way Windows does it.  Regular files only, never a real disk.
"""
import argparse
import os
import struct
import sys
import time
import uuid

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mnfs import MnfsError, open_image, read_partitions  # noqa: E402

SECTOR = 512
END = 0x0FFFFFFF
CLEAN = 0x08000000
MIN_CLUSTERS = 65525                    # fewer means FAT16 for some systems
ENTRY = struct.Struct("<11sBBBHHHHHHHI")
RO, HIDDEN, SYSTEM, VOLUME, DIRECTORY, ARCHIVE, LONG = 1, 2, 4, 8, 16, 32, 15
SHORT_CHARS = set(b"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&'()-@^_`{}~")
FORBIDDEN = set('"*/:<>?\\|')
PARTITION_TYPES = (0x0B, 0x0C, 0xEF)


class FatError(MnfsError):
    pass


def fat_time(seconds):
    t = time.gmtime(max(seconds, 315532800))            # not before 1980
    return (t.tm_year - 1980) << 9 | t.tm_mon << 5 | t.tm_mday, \
        t.tm_hour << 11 | t.tm_min << 5 | min(t.tm_sec, 59) // 2


def checksum(short):
    total = 0
    for byte in short:
        total = ((total & 1) << 7 | total >> 1) + byte & 0xFF
    return total


class Entry:
    """A file or directory; `at` is the place of its 8.3 entry and `slots` the
    places of all entries that belong to it."""

    def __init__(self, name, raw, slots):
        self.name, self.slots = name, slots
        (self.short, self.attr, _, _, _, _, _, high, self.mtime, self.mdate, low,
         self.size) = ENTRY.unpack(raw)
        self.cluster = high << 16 | low

    @property
    def is_dir(self):
        return bool(self.attr & DIRECTORY)


def format_volume(image, offset, size, label="NO NAME", hidden=0):
    """Write an empty FAT32 filesystem.  Clusters are as large as the volume
    allows, at most 4 KiB."""
    sectors, reserved = size // SECTOR, 32
    name = label.upper().encode("ascii", "replace")[:11].ljust(11)
    if any(c < 0x20 or chr(c) in '"*/:<>?\\|.+,;=[]' for c in name):
        raise FatError("the label %r is not allowed" % label)
    for per_cluster in (8, 4, 2, 1):
        fat = 1
        while (sectors - reserved - 2 * fat) // per_cluster + 2 > fat * 128:
            fat = -(-((sectors - reserved - 2 * fat) // per_cluster + 2) // 128)
        clusters = (sectors - reserved - 2 * fat) // per_cluster
        if clusters >= MIN_CLUSTERS:
            break
    else:
        raise FatError("a FAT32 volume needs at least 33 MiB")
    if sectors >= 1 << 32 or clusters >= 0x0FFFFFF0:
        raise FatError("the volume is too large")
    serial = uuid.uuid4().int & 0xFFFFFFFF
    boot = bytearray(SECTOR)
    boot[:36] = struct.pack("<3s8sHBHBHHBHHHII", b"\xeb\x58\x90", b"MINIOS  ", SECTOR, per_cluster,
                            reserved, 2, 0, 0, 0xF8, 0, 63, 255, hidden, sectors)
    boot[36:90] = struct.pack("<IHHIHH12xBBBI11s8s", fat, 0, 0, 2, 1, 6, 0x80, 0, 0x29, serial, name,
                              b"FAT32   ")
    boot[90:94] = b"\xcd\x18\xeb\xfe"                   # not bootable: try the next disk
    boot[510:] = b"\x55\xaa"
    info = bytearray(SECTOR)
    info[0:4], info[484:488], info[510:] = b"RRaA", b"rrAa", b"\x55\xaa"
    info[488:496] = struct.pack("<II", clusters - 1, 3)
    backup_end = bytearray(SECTOR)
    backup_end[510:] = b"\x55\xaa"
    image.seek(offset)
    head = bytes(boot + info + backup_end).ljust(6 * SECTOR, b"\0")
    image.write((head + bytes(boot + info + backup_end)).ljust(reserved * SECTOR, b"\0"))
    start = struct.pack("<III", 0x0FFFFFF8, END, END)
    piece = 1 << 20
    for copy in range(2):
        at = offset + (reserved + copy * fat) * SECTOR
        for position in range(0, fat * SECTOR, piece):
            image.seek(at + position)
            data = bytes(min(piece, fat * SECTOR - position))
            image.write(start + data[12:] if position == 0 else data)
    root = bytearray(per_cluster * SECTOR)
    if label != "NO NAME":
        date, clock = fat_time(time.time())
        root[:32] = ENTRY.pack(name, VOLUME, 0, 0, 0, 0, 0, 0, clock, date, 0, 0)
    image.seek(offset + (reserved + 2 * fat) * SECTOR)
    image.write(root)


class Fat:
    """An existing FAT32 volume.  The FAT is changed in memory; commit() writes
    it after the data, so that an interruption loses at most clusters."""

    def __init__(self, image, offset=0):
        self.image, self.offset = image, offset
        boot = self._read(0, SECTOR)
        (bytes_, per_cluster, reserved, copies, roots, small, _, small_fat) = \
            struct.unpack_from("<HBHBHHBH", boot, 11)
        total, fat = struct.unpack_from("<II", boot, 32)
        flags, version, root = struct.unpack_from("<HHI", boot, 40)
        if boot[510:] != b"\x55\xaa" or bytes_ != SECTOR or per_cluster not in \
                (1, 2, 4, 8, 16, 32, 64, 128) or not reserved or copies not in (1, 2) or roots or small \
                or small_fat or not fat or version or flags & 0x80:
            raise FatError("this is not a FAT32 volume of a kind that this tool supports")
        self.cluster_size = per_cluster * SECTOR
        self.fat_start, self.fat_bytes, self.copies = reserved * SECTOR, fat * SECTOR, copies
        self.data = self.fat_start + copies * self.fat_bytes
        self.end = min((total * SECTOR - self.data) // self.cluster_size + 2, fat * 128)
        if self.end < 3 or not 2 <= root < self.end:
            raise FatError("the boot sector of the FAT volume is damaged")
        self.root = root
        self.info = struct.unpack_from("<H", boot, 48)[0] * SECTOR
        raw = self._read(self.fat_start, self.fat_bytes)
        self.table = list(struct.unpack("<%dI" % (len(raw) // 4), raw))
        self.changed = set()            # sectors of the FAT
        self.next = 2

    def _read(self, at, size):
        self.image.seek(self.offset + at)
        data = self.image.read(size)
        if len(data) != size:
            raise FatError("the image ends inside the FAT volume")
        return data

    def _write(self, at, data):
        self.image.seek(self.offset + at)
        self.image.write(data)

    def _place(self, cluster):
        return self.data + (cluster - 2) * self.cluster_size

    # The FAT
    def _set(self, cluster, value):
        self.table[cluster] = self.table[cluster] & 0xF0000000 | value
        self.changed.add(cluster // 128)

    def chain(self, first):
        clusters, cluster = [], first
        while cluster:
            if not 2 <= cluster < self.end or len(clusters) > self.end:
                raise FatError("a cluster chain of the FAT volume is damaged")
            clusters.append(cluster)
            following = self.table[cluster] & END
            cluster = 0 if following >= 0x0FFFFFF8 else following
            if following < 2:
                raise FatError("a cluster chain of the FAT volume is damaged")
        return clusters

    def _allocate(self, count):
        found, cluster = [], self.next
        for _ in range(self.end - 2):
            if len(found) == count:
                break
            if not self.table[cluster] & END:
                found.append(cluster)
            cluster = cluster + 1 if cluster + 1 < self.end else 2
        if len(found) < count:
            raise FatError("the FAT volume is full")
        self.next = cluster
        for this, following in zip(found, found[1:] + [END]):
            self._set(this, following)
        return found

    def _free(self, first):
        for cluster in self.chain(first):
            self._set(cluster, 0)

    def commit(self):
        self.image.flush()
        for number in sorted(self.changed):
            data = struct.pack("<128I", *self.table[number * 128:number * 128 + 128])
            for copy in range(self.copies):
                self._write(self.fat_start + copy * self.fat_bytes + number * SECTOR, data)
        self.changed.clear()
        if self.info and self._read(self.info, 4) == b"RRaA":
            free = sum(1 for value in self.table[2:self.end] if not value & END)
            self._write(self.info + 488, struct.pack("<II", free, self.next))
        self.image.flush()

    # Contents
    def _contents(self, first):
        data, run = [], []
        for cluster in self.chain(first) + [None]:
            if run and cluster != run[-1] + 1:
                data.append(self._read(self._place(run[0]), len(run) * self.cluster_size))
                run = []
            run.append(cluster)
        return b"".join(data)

    def _store(self, length, read):
        """Copy a file in bounded runs, including on fragmented media."""
        if not length:
            return 0
        clusters = self._allocate(-(-length // self.cluster_size))
        try:
            start = 0
            for i in range(1, len(clusters) + 1):
                size = (i - start) * self.cluster_size
                if i < len(clusters) and clusters[i] == clusters[i - 1] + 1 and size < 1 << 20:
                    continue
                offset = start * self.cluster_size
                wanted = min(size, length - offset)
                piece = read(offset, wanted)
                if len(piece) != wanted:
                    raise FatError("short source file")
                self._write(self._place(clusters[start]), piece.ljust(size, b"\0"))
                start = i
        except Exception:
            self._free(clusters[0])
            raise
        return clusters[0]

    # Directories
    def _slots(self, first):
        """[(position, 32 bytes)] of a directory."""
        result = []
        for cluster in self.chain(first):
            at, data = self._place(cluster), self._read(self._place(cluster), self.cluster_size)
            result += [(at + i, data[i:i + 32]) for i in range(0, len(data), 32)]
        return result

    def entries(self, first):
        found, parts, places, total = [], [], [], 0
        for at, raw in self._slots(first):
            if not raw[0]:
                break
            if raw[0] == 0xE5:
                parts, places = [], []
            elif raw[11] & 0x3F == LONG:
                if raw[0] & 0x40:
                    parts, places, total = [], [], raw[13]
                parts.insert(0, raw[1:11] + raw[14:26] + raw[28:32])
                places.append(at)
            elif raw[11] & VOLUME:
                parts, places = [], []
            else:
                name = b"".join(parts).decode("utf-16-le", "replace").split("\0")[0]
                if not name or total != checksum(raw[:11]):
                    base, extension = (raw[i:j].decode("cp437").rstrip() for i, j in ((0, 8), (8, 11)))
                    name = base + ("." + extension if extension else "")
                    places = []
                if name not in (".", ".."):
                    found.append(Entry(name, raw, places + [at]))
                parts, places = [], []
        return found

    def find(self, path):
        """The entry of a path, None for the root; FatError if there is none."""
        entry, first = None, self.root
        for name in filter(None, path.split("/")):
            if entry is not None and not entry.is_dir:
                raise FatError("%s is not a directory" % entry.name)
            matches = [e for e in self.entries(first) if e.name.casefold() == name.casefold()]
            if not matches:
                raise FatError("%s not found on the FAT volume" % path)
            entry = matches[0]
            first = entry.cluster
        return entry

    def _short_name(self, name, taken):
        base, dot, extension = name.rpartition(".")
        if not dot or not base:
            base, extension = name, ""
        raw = name.encode("utf-8")
        if len(base) <= 8 and len(extension) <= 3 and all(c in SHORT_CHARS or c == 46 for c in raw) and \
                "." not in base and not (dot and not extension):
            short = base.encode().ljust(8) + extension.encode().ljust(3)
            if short in taken:
                raise FatError("%s exists" % name)
            return short, True

        def squeeze(text, length):
            text = [c for c in text.upper() if c not in " ."]
            return "".join(c if ord(c) < 128 and ord(c) in SHORT_CHARS else "_" for c in text)[:length]
        base, extension = squeeze(base, 6) or "_", squeeze(extension, 3)
        for number in range(1, 1000000):
            tail = "~%d" % number
            short = (base[:8 - len(tail)] + tail).encode().ljust(8) + extension.encode().ljust(3)
            if short not in taken:
                return short, False
        raise FatError("too many similar names")

    def _add(self, first, name, attr, cluster, size, mtime):
        if not name or len(name.encode("utf-16-le")) > 510 or name[-1] in ". " or \
                any(ord(c) < 0x20 or c in FORBIDDEN for c in name):
            raise FatError("%r is not a possible name" % name)
        short, plain = self._short_name(name, {e.short for e in self.entries(first)})
        date, clock = fat_time(mtime)
        records = []
        if not plain:
            units = name.encode("utf-16-le")
            count = -(-len(units) // 26)
            if len(units) % 26:
                units = (units + b"\0\0").ljust(count * 26, b"\xff")
            total = checksum(short)
            for number in range(count, 0, -1):
                part = units[(number - 1) * 26:number * 26]
                records.append(bytes([number | (0x40 if number == count else 0)]) + part[:10] +
                               bytes([LONG, 0, total]) + part[10:22] + b"\0\0" + part[22:])
        records.append(ENTRY.pack(short, attr, 0, 0, clock, date, date, cluster >> 16, clock, date,
                                  cluster & 0xFFFF, size))
        # Free entries in a row; behind the end mark everything is free.
        run, end = [], False
        slots = self._slots(first)
        for at, raw in slots:
            end = end or not raw[0]
            run = run + [at] if end or raw[0] == 0xE5 else []
            if len(run) == len(records):
                break
        while len(run) < len(records):
            new = self._allocate(1)[0]
            self._write(self._place(new), bytes(self.cluster_size))
            self._set(self.chain(first)[-1], new)
            run += [self._place(new) + i for i in range(0, self.cluster_size, 32)]
        after = [at for at, raw in slots if at == run[len(records) - 1] + 32]
        if end and after:
            self._write(after[0], b"\0")
        for at, record in zip(run, records):
            self._write(at, record)

    def make_dirs(self, path):
        """Create a directory and its parents; returns its first cluster."""
        first = self.root
        for name in filter(None, path.split("/")):
            matches = [e for e in self.entries(first) if e.name.casefold() == name.casefold()]
            if matches:
                if not matches[0].is_dir:
                    raise FatError("%s is not a directory" % name)
                first = matches[0].cluster
                continue
            new, now = self._allocate(1)[0], time.time()
            date, clock = fat_time(now)
            dots = [ENTRY.pack(n.ljust(11), DIRECTORY, 0, 0, clock, date, date, c >> 16, clock, date,
                               c & 0xFFFF, 0)
                    for n, c in ((b".", new), (b"..", 0 if first == self.root else first))]
            self._write(self._place(new), b"".join(dots).ljust(self.cluster_size, b"\0"))
            self._add(first, name, DIRECTORY, new, 0, now)
            first = new
        return first

    def read(self, path):
        entry = self.find(path)
        if entry is None or entry.is_dir:
            raise FatError("%s is a directory" % path)
        data = self._contents(entry.cluster) if entry.size else b""
        if len(data) < entry.size:
            raise FatError("%s is damaged" % path)
        return data[:entry.size]

    def exists(self, path):
        try:
            return bool(self.find(path))
        except FatError:
            return False

    def write(self, path, data, mtime=None):
        """Create or replace a file.  The old contents stay valid until the entry
        points to the new ones."""
        self._write_file(path, len(data), lambda offset, size: data[offset:offset + size], mtime)

    def write_stream(self, path, source, length, mtime=None):
        """Read exactly length bytes from a regular file or an archive entry."""
        self._write_file(path, length, lambda offset, size: source.read(size), mtime)

    def _write_file(self, path, length, read, mtime):
        if not 0 <= length <= 0xFFFFFFFF:
            raise FatError("%s is too large for FAT" % path)
        parent, _, name = path.strip("/").rpartition("/")
        first = self.make_dirs(parent)
        mtime = time.time() if mtime is None else mtime
        old = [e for e in self.entries(first) if e.name.casefold() == name.casefold()]
        if old and old[0].is_dir:
            raise FatError("%s is a directory" % path)
        cluster = self._store(length, read)
        if not old:
            self._add(first, name, ARCHIVE, cluster, length, mtime)
            return
        date, clock = fat_time(mtime)
        self.commit()                   # the new chain before the reference to it
        at = old[0].slots[-1]
        raw = bytearray(self._read(at, 32))
        raw[18:32] = struct.pack("<HHHHHI", date, cluster >> 16, clock, date, cluster & 0xFFFF, length)
        self._write(at, bytes(raw))
        self._free(old[0].cluster)

    def remove(self, path):
        entry = self.find(path)
        if entry is None or (entry.is_dir and self.entries(entry.cluster)):
            raise FatError("%s is a directory that is not empty" % path)
        for at in reversed(entry.slots):
            self._write(at, b"\xe5")
        self._free(entry.cluster)


def locate(image, partition, offset):
    """(offset, size) of the FAT volume in an image."""
    total = image.seek(0, os.SEEK_END)
    if offset is not None:
        return offset, total - offset
    partitions = read_partitions(image)
    if partition is None:
        image.seek(0)
        if image.read(90)[82:87] == b"FAT32" or not partitions:
            return 0, total
        partition = next((p.number for p in partitions if p.type in PARTITION_TYPES), None)
    for p in partitions:
        if p.number == partition:
            return p.start, p.size
    raise FatError("the image has no such FAT partition")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--offset", type=int)
    parser.add_argument("--partition", type=int)
    commands = parser.add_subparsers(dest="command", required=True)
    for command, names in (("mkfs", ()), ("ls", ()), ("cat", ("path",)), ("put", ("file", "path")),
                           ("rm", ("path",))):
        p = commands.add_parser(command)
        p.add_argument("image")
        for name in names:
            p.add_argument(name)
        if command == "ls":
            p.add_argument("path", nargs="?", default="/")
        if command == "mkfs":
            p.add_argument("--size-mb", type=int)
            p.add_argument("--label", default="NO NAME")
    args = parser.parse_args(argv)
    try:
        create = args.size_mb << 20 if args.command == "mkfs" and args.size_mb else None
        with open_image(args.image, write=args.command not in ("ls", "cat"), create_size=create) as image:
            offset, size = locate(image, args.partition, args.offset)
            if args.command == "mkfs":
                format_volume(image, offset, size, args.label, offset // SECTOR)
                return 0
            volume = Fat(image, offset)
            if args.command == "ls":
                entry = volume.find(args.path)
                for e in volume.entries(entry.cluster if entry else volume.root):
                    print("%s %10d %s" % ("d" if e.is_dir else "-", e.size, e.name))
            elif args.command == "cat":
                sys.stdout.buffer.write(volume.read(args.path))
            elif args.command == "put":
                with open(args.file, "rb") as source:
                    volume.write(args.path, source.read(), os.path.getmtime(args.file))
                volume.commit()
            else:
                volume.remove(args.path)
                volume.commit()
    except (MnfsError, OSError) as error:
        print("fat.py: %s" % error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
