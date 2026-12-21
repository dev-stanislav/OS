#!/usr/bin/env python3
"""Create, check, update and read MNFS 2 volumes on the build machine.

The format is specified in docs/MNFS.md; this is an implementation independent
of the kernel driver.  Works on a plain volume image or on a partition of a disk
image (--partition N or --offset BYTES; found automatically when there is one).

    mnfs.py mkfs  IMAGE [--size-mb N] [--label L]
    mnfs.py fsck  [-y] [-q] IMAGE...
    mnfs.py sync  IMAGE --manifest FILE
    mnfs.py ls    [-l] IMAGE PATH          mnfs.py dump IMAGE [PATH]
    mnfs.py cat   IMAGE PATH               mnfs.py get  IMAGE PATH FILE
    mnfs.py put   IMAGE FILE PATH          mnfs.py info IMAGE
    mnfs.py import-v1 IMAGE OLD_IMAGE
"""
import argparse
import os
import re
import stat
import struct
import sys
import time
import uuid as uuid_module
import zlib
from collections import namedtuple

BLOCK = 4096
GROUP = 32768
MAGIC = b"MiniFS2\n"
ROOT = 1
PAYLOAD = 160
INLINE = 1
CLEAN, ERRORS = 1, 2
DT = {stat.S_IFIFO: 1, stat.S_IFCHR: 2, stat.S_IFDIR: 4, stat.S_IFBLK: 6,
      stat.S_IFREG: 8, stat.S_IFLNK: 10, stat.S_IFSOCK: 12}
INSTALLED = "/System/Config/installed.manifest"
MBR_TYPE = 0x7F

SUPER = struct.Struct("<8sIIIIIIQIIIIQQIIQ16sII32sIIqqq")
GROUP_DESC = struct.Struct("<IIIIIIQQQ16x")
INODE = struct.Struct("<IIIIIIIHHQQQqqqqII160s")
EXTENT = struct.Struct("<IIQ")
NODE = struct.Struct("<IIQIHHQ")        # magic crc block ino count level zero
DIR = struct.Struct("<IIQIHHH6x")       # magic crc block ino level count used
RECORD = struct.Struct("<IIBB")
HEADER = struct.Struct("<IIQ")
JHEADER = struct.Struct("<IIQI44x")
JDESC = struct.Struct("<IIQIIQ")
JCOMMIT = struct.Struct("<IIQIIq32x")
NODE_MAGIC, DIR_MAGIC, ORPHAN_MAGIC = 0x54584E4D, 0x52444E4D, 0x524F4E4D
JHEADER_MAGIC, JDESC_MAGIC, JCOMMIT_MAGIC = 0x484A4E4D, 0x444A4E4D, 0x434A4E4D
JTAGS = 508
ORPHANS = 1020
MAX_FILE = 0xFFFFFFFF * BLOCK


class MnfsError(Exception):
    pass


# --- CRC32C: 32 bits per step with two 64K tables ------------------------------------------
_tables = []


def _make_tables():
    byte = []
    for value in range(256):
        for _ in range(8):
            value = (value >> 1) ^ (0x82F63B78 if value & 1 else 0)
        byte.append(value)
    high = []
    for value in range(65536):
        value = byte[value & 255] ^ (value >> 8)
        high.append(byte[value & 255] ^ (value >> 8))
    low = [high[value & 0xFFFF] ^ (value >> 16) for value in high]
    _tables.extend((low, high))


def crc32c(seed, data):
    if not _tables:
        _make_tables()
    low, high = _tables
    crc = seed ^ 0xFFFFFFFF
    whole = len(data) & ~3
    words = memoryview(data)[:whole].cast("I")
    if sys.byteorder == "big":
        words = [int.from_bytes(data[i:i + 4], "little") for i in range(0, whole, 4)]
    for word in words:
        crc ^= word
        crc = low[crc & 0xFFFF] ^ high[crc >> 16]
    for value in data[whole:]:
        crc ^= value
        for _ in range(8):
            crc = (crc >> 1) ^ (0x82F63B78 if crc & 1 else 0)
    return crc ^ 0xFFFFFFFF


def name_hash(key, name):
    """HalfSipHash-1-3 with 32 bits of output."""
    mask = 0xFFFFFFFF
    v0, v1, v2, v3 = key[0], key[1], 0x6C796765 ^ key[0], 0x74656462 ^ key[1]
    tail = len(name) & 3
    words = list(struct.unpack("<%dI" % (len(name) // 4), name[:len(name) - tail]))
    words.append(int.from_bytes(name[len(name) - tail:], "little") | (len(name) & 255) << 24)
    final = len(words)
    for step in range(final + 3):
        word = words[step] if step < final else 0
        if step == final:
            v2 ^= 0xFF
        v3 ^= word
        v0 = (v0 + v1) & mask
        v1 = ((v1 << 5 | v1 >> 27) & mask) ^ v0
        v0 = (v0 << 16 | v0 >> 16) & mask
        v2 = (v2 + v3) & mask
        v3 = ((v3 << 8 | v3 >> 24) & mask) ^ v2
        v0 = (v0 + v3) & mask
        v3 = ((v3 << 7 | v3 >> 25) & mask) ^ v0
        v2 = (v2 + v1) & mask
        v1 = ((v1 << 13 | v1 >> 19) & mask) ^ v2
        v2 = (v2 << 16 | v2 >> 16) & mask
        v0 ^= word
    return v1 ^ v3


# --- Image files ------------------------------------------------------------------------------
def open_image(path, write=False, create_size=None):
    """Regular files only: this tool must never write to a real disk."""
    if create_size is not None and not os.path.lexists(path):
        with open(path, "xb") as out:
            out.truncate(create_size)
    info = os.stat(path)
    if not stat.S_ISREG(info.st_mode):
        raise MnfsError("%s is not a regular file (devices are refused)" % path)
    image = open(path, "r+b" if write else "rb", buffering=0)
    if write:
        try:
            import fcntl
            # QEMU holds locks on bytes 100...300 of an image it is using.
            fcntl.lockf(image, fcntl.LOCK_EX | fcntl.LOCK_NB, 200, 100)
        except ImportError:
            pass
        except OSError:
            image.close()
            raise MnfsError("%s is in use by a virtual machine" % path) from None
    return image


Partition = namedtuple("Partition", "number type start size active")


def read_partitions(image):
    """The partitions of a disk image: MBR (with logical ones) or GPT."""
    def sector(lba):
        image.seek(lba * 512)
        return image.read(512)

    def entries(table):
        for i in range(4):
            entry = table[446 + 16 * i:462 + 16 * i]
            yield i + 1, entry[0], entry[4], *struct.unpack("<II", entry[8:16])

    size = os.fstat(image.fileno()).st_size
    table = sector(0)
    result = []
    if len(table) < 512 or table[510:] != b"\x55\xaa":
        return result
    if any(entry[1] & 0x7F for entry in entries(table)):
        return result
    for number, status, kind, start, count in entries(table):
        if kind == 0xEE:
            return read_gpt(image)
        if not kind or not start or (start + count) * 512 > size:
            continue
        if kind in (5, 0x0F):
            offset, logical = 0, 5
            for _ in range(64):
                ebr = sector(start + offset)
                if len(ebr) < 512 or ebr[510:] != b"\x55\xaa":
                    break
                first, link = list(entries(ebr))[:2]
                if first[2]:
                    result.append(Partition(logical, first[2], (start + offset + first[3]) * 512,
                                            first[4] * 512, False))
                    logical += 1
                if link[2] not in (5, 0x0F) or link[3] <= offset:
                    break
                offset = link[3]
        else:
            result.append(Partition(number, kind, start * 512, count * 512, status == 0x80))
    return sorted(result)


def read_gpt(image):
    result = []
    image.seek(512)
    header = image.read(512)
    if header[:8] != b"EFI PART":
        raise MnfsError("damaged GPT")
    table, count, size = struct.unpack("<QII", header[72:88])
    if size < 128 or count * size > 1 << 20:
        raise MnfsError("damaged GPT")
    image.seek(table * 512)
    data = image.read(count * size)
    for i in range(count):
        entry = data[i * size:i * size + 128]
        if len(entry) == 128 and any(entry[:16]):
            first, last = struct.unpack("<QQ", entry[32:48])
            result.append(Partition(i + 1, 0, first * 512, (last - first + 1) * 512, False))
    return result


def locate(image, partition=None, offset=None):
    """(offset, size) of the volume inside an image."""
    size = os.fstat(image.fileno()).st_size
    if offset is not None:
        if not 0 <= offset < size:
            raise MnfsError("offset outside the image")
        for part in read_partitions(image):
            if part.start == offset:
                return offset, part.size
        return offset, size - offset
    if partition is not None:
        for part in read_partitions(image):
            if part.number == partition:
                return part.start, part.size
        raise MnfsError("the image has no partition %d" % partition)
    image.seek(BLOCK)
    if image.read(8) == MAGIC:
        return 0, size
    for part in read_partitions(image):
        image.seek(part.start + BLOCK)
        if image.read(8) == MAGIC:
            return part.start, part.size
    return 0, size


# --- Superblock and geometry -------------------------------------------------------------------
class Super:
    FIELDS = ("magic crc version compat incompat ro_compat block_size total_blocks "
              "blocks_per_group group_count inodes_per_group inode_size group_table "
              "journal_start journal_blocks orphan_blocks orphan_start uuid key0 key1 label "
              "state mount_count created last_mount last_check").split()

    @classmethod
    def parse(cls, data):
        self = cls()
        for name, value in zip(cls.FIELDS, SUPER.unpack_from(data)):
            setattr(self, name, value)
        return self

    def pack(self):
        self.crc = 0
        data = SUPER.pack(*(getattr(self, name) for name in self.FIELDS)).ljust(512, b"\0")
        self.crc = crc32c(0, data)
        return data[:8] + struct.pack("<I", self.crc) + data[12:]

    def problem(self, device_blocks):
        """Why this is not a superblock we can use, or None."""
        if self.magic != MAGIC:
            return "no MNFS 2 superblock"
        stored = self.crc
        self.pack()
        good, self.crc = self.crc == stored, stored
        if not good:
            return "superblock checksum"
        if self.version != 2 or self.block_size != BLOCK or self.blocks_per_group != GROUP or \
                self.inode_size != 256:
            return "unsupported geometry"
        if self.incompat & ~3:
            return "unsupported features %#x" % self.incompat
        if not 512 <= self.total_blocks <= min(device_blocks, 0xFFFFFFFF):
            return "volume size"
        if self.group_count != -(-self.total_blocks // GROUP):
            return "group count"
        if not 16 <= self.inodes_per_group <= 32768 or self.inodes_per_group % 16:
            return "inodes per group"
        if not 1 <= self.orphan_blocks <= 16 or not 128 <= self.journal_blocks <= 8192:
            return "journal or orphan table size"
        if self.group_table != 2 or self.orphan_start != 2 + -(-self.group_count // 64) or \
                self.journal_start != self.orphan_start + self.orphan_blocks:
            return "layout"
        if self.data_start(0) >= min(self.total_blocks, GROUP) or \
                self.data_start(self.group_count - 1) >= self.total_blocks:
            return "layout"
        return None

    def bitmap(self, group):
        return group * GROUP if group else self.journal_start + self.journal_blocks

    def data_start(self, group):
        return self.bitmap(group) + 2 + self.inodes_per_group // 16

    def group_end(self, group):
        return min((group + 1) * GROUP, self.total_blocks)

    @property
    def text_label(self):
        return self.label.rstrip(b"\0").decode("utf-8", "replace")


class Inode:
    __slots__ = ("ino generation mode nlink uid gid flags size blocks rdev atime mtime ctime "
                 "btime entries payload extents nodes problems").split()

    def __init__(self, ino, mode, uid=0, gid=0, mtime=None):
        now = time.time_ns()
        self.ino, self.mode, self.uid, self.gid = ino, mode, uid, gid
        self.generation = int.from_bytes(os.urandom(4), "little")
        self.nlink, self.flags, self.size, self.blocks, self.rdev = 1, 0, 0, 0, 0
        self.atime = self.ctime = self.btime = now
        self.mtime = now if mtime is None else mtime
        self.entries, self.payload = 0, b""
        self.extents, self.nodes = [], []       # (logical, count, start), node blocks
        self.problems = []

    is_dir = property(lambda self: stat.S_ISDIR(self.mode))
    is_file = property(lambda self: stat.S_ISREG(self.mode))
    is_link = property(lambda self: stat.S_ISLNK(self.mode))


# --- Volume ---------------------------------------------------------------------------------------
class Volume:
    """Changes are collected in memory and reach the image in commit(), which
    uses the journal like the driver does, so that interrupting this program
    never damages a volume."""

    def __init__(self, image, offset=0, size=None, write=False, tolerant=False):
        self.image, self.offset, self.write_access = image, offset, write
        if size is None:
            size = os.fstat(image.fileno()).st_size - offset
        self.device_blocks = size // BLOCK
        self.meta = {}                  # block -> bytearray (contents of all metadata read)
        self.dirty = set()
        self.freed = []                 # (start, count, is metadata)
        self.careful = True
        self.replayed = 0
        self.backup_used = False
        self.load_super()
        self.seed = crc32c(0, self.sb.uuid)
        self.key = (self.sb.key0, self.sb.key1)
        self.tolerant = tolerant        # fsck looks at everything itself
        self.notes = []
        self.replay()
        self.load_groups()
        self.inodes = {}
        self.dirs = {}                  # ino -> {name: (ino, type)}
        self.dirty_dirs = set()
        self.next_block = 0
        self.free_runs = {}

    # Raw access
    def read_raw(self, block, count=1):
        if block < 0 or block + count > self.device_blocks:
            raise MnfsError("block %d is outside the volume" % block)
        self.image.seek(self.offset + block * BLOCK)
        data = self.image.read(count * BLOCK)
        while len(data) < count * BLOCK:
            more = self.image.read(count * BLOCK - len(data))
            if not more:
                raise MnfsError("the image is truncated")
            data += more
        return data

    def write_raw(self, block, data):
        assert self.write_access and len(data) % BLOCK == 0
        assert 0 <= block and block + len(data) // BLOCK <= self.device_blocks
        self.image.seek(self.offset + block * BLOCK)
        view = memoryview(data)
        while view:
            view = view[self.image.write(view):]

    def barrier(self):
        if self.careful:
            os.fsync(self.image.fileno())

    def block(self, number):
        data = self.meta.get(number)
        if data is None:
            data = self.meta[number] = bytearray(self.read_raw(number))
        return data

    def modify(self, number):
        self.dirty.add(number)
        return self.block(number)

    # Superblock, journal
    def load_super(self):
        problem = None
        for place in (1, self.device_blocks - 1):
            if place < 1:
                continue
            sb = Super.parse(self.read_raw(place))
            problem_here = sb.problem(self.device_blocks)
            if not problem_here:
                self.sb = sb
                self.backup_used = place != 1
                return
            problem = problem or problem_here
        raise MnfsError(problem or "the volume is too small")

    def write_super(self):
        data = self.sb.pack().ljust(BLOCK, b"\0")
        for place in (1, self.sb.total_blocks - 1):
            self.write_raw(place, data)
            self.barrier()

    def replay(self):
        sb = self.sb
        data = self.read_raw(sb.journal_start)[:64]
        magic, crc, seq, blocks = JHEADER.unpack(data)
        clear = data[:4] + bytes(4) + data[8:]
        self.seq = seq
        if magic != JHEADER_MAGIC or crc32c(self.seed, clear) != crc or blocks != sb.journal_blocks:
            if not self.tolerant:
                raise MnfsError("the journal is damaged; run fsck -y")
            self.notes.append("journal header is damaged")
            return
        found, revoked, position = [], {}, 1
        while True:
            result = self.scan_transaction(position, seq)
            if result is None:
                break
            position, copies, revokes = result
            found.append((seq, copies))
            for block in revokes:
                revoked[block] = seq
            seq += 1
        for number, copies in found:
            for target, place in copies:
                if not 2 <= target < sb.total_blocks or \
                        sb.journal_start <= target < sb.journal_start + sb.journal_blocks:
                    raise MnfsError("the journal refers to block %d" % target)
                if revoked.get(target, -1) < number:
                    self.meta[target] = bytearray(self.read_raw(place))
                    self.dirty.add(target)
        self.replayed = len(found)
        self.seq = seq + 1 if found else seq
        if found and self.write_access:
            self.write_home()

    def scan_transaction(self, position, seq):
        start, end = self.sb.journal_start, self.sb.journal_blocks
        crc, copies, revokes, total = self.seed, [], [], 0
        while position < end:
            data = self.read_raw(start + position)
            magic, stored, number = HEADER.unpack_from(data)
            if number != seq:
                return None
            if magic == JCOMMIT_MAGIC:
                _, _, _, blocks, data_crc, _ = JCOMMIT.unpack_from(data)
                if crc32c(self.seed, data[:4] + bytes(4) + data[8:64]) != stored or \
                        blocks != total or data_crc != crc or not total:
                    return None
                return position + 1, copies, revokes
            if magic != JDESC_MAGIC or crc32c(self.seed, data[:4] + bytes(4) + data[8:]) != stored:
                return None
            _, _, _, count, revoke_count, _ = JDESC.unpack_from(data)
            if count + revoke_count > JTAGS or position + count >= end:
                return None
            tags = struct.unpack_from("<%dQ" % (count + revoke_count), data, 32)
            crc = crc32c(crc, data)
            for i in range(count):
                copies.append((tags[i], start + position + 1 + i))
                crc = crc32c(crc, self.read_raw(start + position + 1 + i))
            revokes.extend(tags[count:])
            total += count + 1
            position += count + 1
        return None

    def write_header(self):
        data = JHEADER.pack(JHEADER_MAGIC, 0, self.seq, self.sb.journal_blocks)
        data = data[:4] + struct.pack("<I", crc32c(self.seed, data)) + data[8:]
        self.write_raw(self.sb.journal_start, data.ljust(BLOCK, b"\0"))

    def write_home(self):
        """Put modified metadata in its place and empty the journal."""
        run, first = [], None
        for block in sorted(self.dirty) + [None]:
            if run and block != first + len(run):
                self.write_raw(first, b"".join(run))
                run = []
            if block is not None:
                if not run:
                    first = block
                run.append(bytes(self.meta[block]))
        self.dirty.clear()
        self.barrier()
        self.write_header()
        self.barrier()

    def write_log(self, blocks, revokes):
        out, crc, tags, pending = [], self.seed, list(blocks), list(revokes)
        while tags or pending:
            now, tags = tags[:JTAGS], tags[JTAGS:]
            room = JTAGS - len(now)
            gone, pending = pending[:room], pending[room:]
            data = JDESC.pack(JDESC_MAGIC, 0, self.seq, len(now), len(gone), 0)
            data = (data + struct.pack("<%dQ" % (len(now) + len(gone)), *now, *gone)).ljust(BLOCK, b"\0")
            out.append(data[:4] + struct.pack("<I", crc32c(self.seed, data)) + data[8:])
            out.extend(bytes(self.meta[block]) for block in now)
        for data in out:
            crc = crc32c(crc, data)
        data = JCOMMIT.pack(JCOMMIT_MAGIC, 0, self.seq, len(out), crc, time.time_ns())
        data = data[:4] + struct.pack("<I", crc32c(self.seed, data)) + data[8:]
        out.append(data.ljust(BLOCK, b"\0"))
        self.write_raw(self.sb.journal_start + 1, b"".join(out))
        self.barrier()

    def log_size(self):
        return len(self.dirty) + (len(self.dirty) + len(self.freed)) // JTAGS + 3

    def commit(self):
        """Make everything so far permanent.  Data blocks are already written."""
        self.flush_dirs()
        revokes = [start + i for start, count, meta in self.freed if meta for i in range(count)]
        for block in revokes:
            self.dirty.discard(block)
            self.meta.pop(block, None)
        for start, count, _ in self.freed:
            self.mark(start, count, False)
        self.freed = []
        self.seal_groups()
        if not self.dirty:
            return
        self.barrier()
        if self.careful and self.log_size() + len(revokes) // JTAGS < self.sb.journal_blocks:
            self.write_log(sorted(self.dirty), revokes)
            self.seq += 1
        self.write_home()

    def close(self):
        if self.write_access:
            self.commit()
            self.sb.state |= CLEAN
            self.write_super()

    # Groups and bitmaps
    def load_groups(self):
        self.groups = []                # [free blocks, free inodes, directories, crcs...]
        self.bad_groups, self.dirty_groups = set(), set()
        sb = self.sb
        for g in range(sb.group_count):
            block = self.block(sb.group_table + g // 64)
            raw = bytes(block[g % 64 * 64:g % 64 * 64 + 64])
            crc, free_blocks, free_inodes, bcrc, icrc, dirs, bmap, imap, table = GROUP_DESC.unpack(raw)
            clear = bytes(4) + raw[4:]
            if crc32c(crc32c(self.seed, struct.pack("<I", g)), clear) != crc or \
                    bmap != sb.bitmap(g) or imap != bmap + 1 or table != bmap + 2:
                self.bad_groups.add(g)
            self.groups.append([free_blocks, free_inodes, dirs, bcrc, icrc])
        if self.bad_groups and not self.tolerant:
            raise MnfsError("the group table is damaged; run fsck -y")

    def bitmap(self, group, inodes=False):
        number = self.sb.bitmap(group) + inodes
        known = number in self.meta
        data = self.block(number)
        if not known and not self.tolerant and \
                crc32c(self.seed, data) != self.groups[group][3 + inodes]:
            raise MnfsError("a bitmap of group %d is damaged; run fsck -y" % group)
        return data

    def mark(self, start, count, used):
        """Set or clear bits of the block bitmap, inside one group."""
        group, bit = divmod(start, GROUP)
        data = self.bitmap(group)
        self.dirty.add(self.sb.bitmap(group))
        self.dirty_groups.add(group)
        self.groups[group][0] += -count if used else count
        self.free_runs.pop(group, None)
        set_bits(data, bit, count, used)

    def seal_groups(self):
        for g in sorted(self.dirty_groups):
            number, info = self.sb.bitmap(g), self.groups[g]
            info[3], info[4] = crc32c(self.seed, self.block(number)), \
                crc32c(self.seed, self.block(number + 1))
            raw = GROUP_DESC.pack(0, info[0], info[1], info[3], info[4], info[2],
                                  number, number + 1, number + 2)
            crc = crc32c(crc32c(self.seed, struct.pack("<I", g)), raw)
            table = self.modify(self.sb.group_table + g // 64)
            table[g % 64 * 64:g % 64 * 64 + 64] = struct.pack("<I", crc) + raw[4:]
        self.dirty_groups.clear()

    def alloc(self, count, group=0, meta=False):
        """[(start, count)...] of new blocks, near the previous allocation."""
        result = []
        for attempt in range(2):
            for i in range(self.sb.group_count):
                g = (group + i) % self.sb.group_count
                while count and self.groups[g][0]:
                    runs = self.free_runs.get(g)
                    if runs is None:
                        runs = self.free_runs[g] = clear_runs(self.bitmap(g), GROUP)
                    if not runs:
                        raise MnfsError("group %d has no free blocks but should; run fsck -y" % g)
                    # The first run that holds everything, otherwise the longest.
                    index = next((k for k, run in enumerate(runs) if run[1] >= count), None)
                    if index is None:
                        index = max(range(len(runs)), key=lambda k: runs[k][1])
                    start, length = runs[index]
                    take = min(length, count)
                    self.mark(g * GROUP + start, take, True)
                    if take == length:
                        del runs[index]
                    else:
                        runs[index] = (start + take, length - take)
                    self.free_runs[g] = runs
                    result.append((g * GROUP + start, take))
                    count -= take
            if not count:
                return result
        for start, taken in result:
            self.mark(start, taken, False)
        raise MnfsError("the volume is full")

    def free(self, start, count, meta):
        self.freed.append((start, count, meta))

    # Inodes
    def inode_place(self, ino):
        group, index = divmod(ino - 1, self.sb.inodes_per_group)
        return self.sb.bitmap(group) + 2 + index // 16, index % 16 * 256

    def inode_used(self, ino):
        group, index = divmod(ino - 1, self.sb.inodes_per_group)
        return group < self.sb.group_count and ino > 0 and \
            bool(self.bitmap(group, True)[index // 8] >> index % 8 & 1)

    def parse_inode(self, ino):
        """Read and fully check an inode; problems are listed in it."""
        block, at = self.inode_place(ino)
        raw = bytes(self.block(block)[at:at + 256])
        fields = INODE.unpack(raw)
        node = Inode(ino, fields[2])
        (crc, node.generation, node.mode, node.nlink, node.uid, node.gid, node.flags, count, depth,
         node.size, node.blocks, node.rdev, node.atime, node.mtime, node.ctime, node.btime,
         node.entries, zero, node.payload) = fields
        if crc32c(crc32c(self.seed, struct.pack("<I", ino)), bytes(4) + raw[4:]) != crc:
            node.problems.append("checksum")
            return node
        kind = stat.S_IFMT(node.mode)
        if kind not in DT or node.mode & ~(0o7777 | 0o170000) or node.flags & ~INLINE or zero:
            node.problems.append("type or flags")
            return node
        if node.flags & INLINE:
            if not (node.is_file or node.is_link) or node.size > PAYLOAD or count or depth or \
                    node.blocks:
                node.problems.append("inline contents")
            elif any(node.payload[node.size:]):
                node.problems.append("bytes after the inline contents")
            return node
        if node.size > MAX_FILE or depth > 4 or count > 10 or (depth and not count):
            node.problems.append("size or extent tree")
            return node
        seen = set()
        self.walk_extents(node, node.payload, count, depth, 0, 0xFFFFFFFF, seen)
        if node.blocks != len(node.nodes) + sum(e[1] for e in node.extents):
            node.problems.append("block count %d, found %d" % (
                node.blocks, len(node.nodes) + sum(e[1] for e in node.extents)))
        if node.is_dir and (not node.size or node.size % BLOCK or node.size >> 32):
            node.problems.append("directory size")
        if node.is_link and not 0 < node.size < BLOCK:
            node.problems.append("link size")
        if not (node.is_file or node.is_dir or node.is_link) and (node.size or count):
            node.problems.append("contents of a special file")
        return node

    def valid_range(self, start, count):
        group = start // GROUP
        return count > 0 and group < self.sb.group_count and \
            start >= self.sb.data_start(group) and \
            start + count <= min(self.sb.group_end(group), self.sb.total_blocks - 1)

    def walk_extents(self, node, raw, count, level, low, high, seen):
        entries = [EXTENT.unpack_from(raw, i * 16) for i in range(count)]
        position = low
        for i, (logical, length, start) in enumerate(entries):
            limit = entries[i + 1][0] if i + 1 < count else high
            if logical < position or logical >= high:
                node.problems.append("extent order")
                return
            if level == 0:
                if logical + length > high or not self.valid_range(start, length):
                    node.problems.append("extent %d+%d at %d" % (logical, length, start))
                    return
                node.extents.append((logical, length, start))
                position = logical + length
                continue
            position = logical + 1
            if length or not self.valid_range(start, 1) or start in seen:
                node.problems.append("extent index")
                return
            seen.add(start)
            data = bytes(self.read_meta(start))
            magic, crc, own, ino, children, below, zero = NODE.unpack_from(data)
            if magic != NODE_MAGIC or own != start or ino != node.ino or below != level - 1 or \
                    not 1 <= children <= 254 or \
                    crc32c(self.seed, data[:4] + bytes(4) + data[8:]) != crc:
                node.problems.append("extent node %d" % start)
                continue
            node.nodes.append(start)
            self.walk_extents(node, data[32:], children, level - 1, logical, limit, seen)

    def read_meta(self, block):
        """Current contents without keeping large trees in memory for good."""
        return self.meta[block] if block in self.meta else self.read_raw(block)

    def inode(self, ino):
        node = self.inodes.get(ino)
        if node is None:
            if not self.inode_used(ino):
                raise MnfsError("inode %d is not in use; run fsck" % ino)
            node = self.parse_inode(ino)
            if node.problems:
                raise MnfsError("inode %d: %s; run fsck" % (ino, node.problems[0]))
            self.inodes[ino] = node
        return node

    def store(self, node):
        """Write the inode; rebuilds its extent tree from node.extents."""
        payload, count, depth = node.payload, 0, 0
        if not node.flags & INLINE:
            for block in node.nodes:
                self.free(block, 1, True)
            node.nodes = []
            entries = list(node.extents)
            while len(entries) > 10:
                above = []
                for i in range(0, len(entries), 254):
                    part = entries[i:i + 254]
                    block = self.alloc(1, (node.ino - 1) // self.sb.inodes_per_group)[0][0]
                    data = NODE.pack(NODE_MAGIC, 0, block, node.ino, len(part), depth, 0) + \
                        b"".join(EXTENT.pack(*entry) for entry in part)
                    self.put_node(block, data)
                    node.nodes.append(block)
                    above.append((part[0][0], 0, block))
                entries, depth = above, depth + 1
            payload, count = b"".join(EXTENT.pack(*entry) for entry in entries), len(entries)
            node.blocks = len(node.nodes) + sum(extent[1] for extent in node.extents)
        raw = INODE.pack(0, node.generation, node.mode, node.nlink, node.uid, node.gid, node.flags,
                         count, depth, node.size, node.blocks, node.rdev, node.atime, node.mtime,
                         node.ctime, node.btime, node.entries, 0, payload)
        crc = crc32c(crc32c(self.seed, struct.pack("<I", node.ino)), raw)
        block, at = self.inode_place(node.ino)
        self.modify(block)[at:at + 256] = struct.pack("<I", crc) + raw[4:]
        self.inodes[node.ino] = node

    def put_node(self, block, data):
        data = data.ljust(BLOCK, b"\0")
        self.meta[block] = bytearray(data[:4] + struct.pack("<I", crc32c(self.seed, data)) + data[8:])
        self.dirty.add(block)

    def new_inode(self, mode, uid, gid, mtime=None, group=0):
        for i in range(self.sb.group_count):
            g = (group + i) % self.sb.group_count
            if not self.groups[g][1]:
                continue
            data = self.bitmap(g, True)
            index = next(k for k in range(4096) if data[k] != 0xFF) * 8
            while data[index // 8] >> index % 8 & 1:
                index += 1
            set_bits(data, index, 1, True)
            self.dirty.add(self.sb.bitmap(g) + 1)
            self.dirty_groups.add(g)
            self.groups[g][1] -= 1
            self.groups[g][2] += stat.S_ISDIR(mode)
            return Inode(g * self.sb.inodes_per_group + index + 1, mode, uid, gid, mtime)
        raise MnfsError("the volume has no free inodes")

    def delete_inode(self, node):
        for block in node.nodes:
            self.free(block, 1, True)
        for _, count, start in node.extents:
            self.free(start, count, node.is_dir)
        block, at = self.inode_place(node.ino)
        self.modify(block)[at:at + 256] = bytes(256)
        g, index = divmod(node.ino - 1, self.sb.inodes_per_group)
        set_bits(self.bitmap(g, True), index, 1, False)
        self.dirty.add(self.sb.bitmap(g) + 1)
        self.dirty_groups.add(g)
        self.groups[g][1] += 1
        self.groups[g][2] -= node.is_dir
        self.inodes.pop(node.ino, None)
        self.dirs.pop(node.ino, None)
        self.dirty_dirs.discard(node.ino)

    # Contents
    def chunks(self, node):
        """The contents of a file, piece by piece."""
        if node.flags & INLINE:
            yield node.payload[:node.size]
            return
        position = 0
        for logical, count, start in node.extents + [(-(-node.size // BLOCK), 0, 0)]:
            while position < min(logical * BLOCK, node.size):
                step = min(1 << 20, logical * BLOCK - position, node.size - position)
                yield bytes(step)
                position += step
            for i in range(0, count, 256):
                if position >= node.size:
                    return
                step = min(256, count - i)
                yield self.read_raw(start + i, step)[:node.size - position]
                position += step * BLOCK

    def read_file(self, node):
        return b"".join(self.chunks(node))

    def set_contents(self, node, data):
        for _, count, start in node.extents:
            self.free(start, count, False)
        node.extents, node.payload = [], b""
        node.size = len(data)
        if len(data) <= PAYLOAD:
            for block in node.nodes:
                self.free(block, 1, True)
            node.nodes, node.blocks = [], 0
            node.flags |= INLINE
            node.payload = bytes(data)
            return
        node.flags &= ~INLINE
        logical = 0
        for start, count in self.alloc(-(-len(data) // BLOCK),
                                       (node.ino - 1) // self.sb.inodes_per_group):
            piece = data[logical * BLOCK:(logical + count) * BLOCK]
            if len(piece) % BLOCK:
                piece = bytes(piece) + bytes(-len(piece) % BLOCK)
            self.write_raw(start, piece)
            node.extents.append((logical, count, start))
            logical += count

    # Directories
    def parse_dir(self, node, problems=None):
        """{name: (ino, type)}; checks the whole tree.  With `problems` damage is
        collected and as much as possible is returned."""
        entries = {}

        def fail(text):
            text = "directory %d: %s" % (node.ino, text)
            if problems is None:
                raise MnfsError(text + "; run fsck")
            problems.append(text)

        blocks = {}
        for logical, count, start in node.extents:
            for i in range(count):
                blocks[logical + i] = start + i
        total = node.size // BLOCK
        if sorted(blocks) != list(range(total)):
            fail("holes")
        visited = set()

        def leaf(data, count, used, low, high):
            at, previous = 32, low
            for _ in range(count):
                if at + 12 > used:
                    return fail("record outside the leaf")
                value, ino, length, kind = RECORD.unpack_from(data, at)
                name = bytes(data[at + 10:at + 10 + length])
                step = (length + 13) & ~3
                if at + step > used or not length or b"/" in name or b"\0" in name or not ino:
                    return fail("bad record")
                if not previous <= value < high or value != name_hash(self.key, name):
                    fail("hash of %r" % name)
                elif name in entries:
                    fail("%r exists twice" % name)
                previous = value
                entries.setdefault(name, (ino, kind))
                at += step
            if at != used:
                fail("unused bytes in a leaf")

        def walk(logical, level, low, high):
            if logical not in blocks or logical in visited:
                return fail("reference to block %d" % logical)
            visited.add(logical)
            place = blocks[logical]
            data = bytes(self.read_meta(place))
            magic, crc, own, ino, own_level, count, used = DIR.unpack_from(data)
            if magic != DIR_MAGIC or own != place or ino != node.ino or \
                    crc32c(self.seed, data[:4] + bytes(4) + data[8:]) != crc:
                return fail("block %d" % logical)
            if own_level > 3 or (level is not None and own_level != level) or used > BLOCK:
                return fail("level of block %d" % logical)
            if own_level == 0:
                return leaf(data, count, used, low, high)
            if not 1 <= count <= 508 or used != 32 + 8 * count:
                return fail("index block %d" % logical)
            index = [struct.unpack_from("<II", data, 32 + 8 * i) for i in range(count)]
            if index[0][0] != low or index != sorted(set(index)):
                return fail("index order")
            for i, (first, child) in enumerate(index):
                after = index[i + 1][0] if i + 1 < count else high
                if not first < after:
                    return fail("index order")
                walk(child, own_level - 1, first, after)

        walk(0, None, 0, 1 << 32)
        if problems is not None and len(visited) != total:
            fail("%d blocks are not part of the tree" % (total - len(visited)))
        if node.entries != len(entries):
            fail("%d names counted, %d found" % (node.entries, len(entries)))
        return entries

    def dir(self, ino):
        entries = self.dirs.get(ino)
        if entries is None:
            node = self.inode(ino)
            if not node.is_dir:
                raise MnfsError("not a directory")
            entries = self.dirs[ino] = self.parse_dir(node)
        return entries

    def flush_dirs(self):
        for ino in sorted(self.dirty_dirs):
            self.write_dir(self.inode(ino), self.dirs[ino])
        self.dirty_dirs.clear()

    def write_dir(self, node, entries):
        """Build a new tree for the directory."""
        records = []
        for name, (ino, kind) in entries.items():
            raw = RECORD.pack(name_hash(self.key, name), ino, len(name), kind) + name
            records.append((raw[:4][::-1], raw.ljust((len(raw) + 3) & ~3, b"\0")))
        records.sort()
        # Leaves are filled to three quarters: room for new names.  Equal hashes
        # must stay together.
        leaves, current, used = [], [], 32
        for i, (order, raw) in enumerate(records):
            if used + len(raw) > (BLOCK * 3 // 4 if records[i - 1][0] != order else BLOCK) and current:
                if records[i - 1][0] == order:
                    raise MnfsError("too many names with the same hash")
                leaves.append((current, used))
                current, used = [], 32
            current.append(raw)
            used += len(raw)
        leaves.append((current, used))
        level = [(0 if i == 0 else struct.unpack("<I", part[0][:4])[0], 0, len(part), size,
                  b"".join(part)) for i, (part, size) in enumerate(leaves)]
        built = []                      # (level, count, used, body); index = logical - 1
        height = 0
        while len(level) > 1:
            above = []
            height += 1
            for i in range(0, len(level), 400):
                part = level[i:i + 400]
                body = []
                for first, kind, count, size, data in part:
                    built.append((kind, count, size, data))
                    body.append(struct.pack("<II", first, len(built)))
                above.append((part[0][0], height, len(part), 32 + 8 * len(part), b"".join(body)))
            level = above
        built.insert(0, level[0][1:])
        for _, count, start in node.extents:
            self.free(start, count, True)
        node.extents = []
        logical = 0
        for start, count in self.alloc(len(built), (node.ino - 1) // self.sb.inodes_per_group):
            for i in range(count):
                kind, records_here, size, body = built[logical + i]
                self.put_node(start + i, DIR.pack(DIR_MAGIC, 0, start + i, node.ino, kind,
                                                  records_here, size) + body)
            node.extents.append((logical, count, start))
            logical += count
        node.size, node.entries = len(built) * BLOCK, len(entries)
        self.store(node)

    # Paths
    def resolve(self, path, follow=True, depth=0):
        """Inode of an absolute path; raises FileNotFoundError."""
        if depth > 10:
            raise MnfsError("too many symbolic links: %s" % path)
        ino, walked = ROOT, []
        parts = [part for part in path.split("/") if part and part != "."]
        for i, part in enumerate(parts):
            if part == "..":
                return self.resolve("/" + "/".join(walked[:-1] + parts[i + 1:]), follow, depth)
            if not self.inode(ino).is_dir or os.fsencode(part) not in self.dir(ino):
                raise FileNotFoundError(path)
            ino = self.dir(ino)[os.fsencode(part)][0]
            node = self.inode(ino)
            if node.is_link and (follow or i + 1 < len(parts)):
                target = os.fsdecode(self.read_file(node))
                base = "" if target.startswith("/") else "/" + "/".join(walked)
                return self.resolve("/".join([base, target] + parts[i + 1:]), follow, depth + 1)
            walked.append(part)
        return self.inode(ino)

    def add(self, parent, name, node):
        self.dir(parent.ino)[name] = (node.ino, DT[stat.S_IFMT(node.mode)])
        self.dirty_dirs.add(parent.ino)
        parent.mtime = parent.ctime = time.time_ns()
        if node.is_dir:
            parent.nlink += 1

    def remove(self, parent, name):
        """Remove a name; the object goes with its last link."""
        ino = self.dir(parent.ino)[name][0]
        node = self.inode(ino)
        if node.is_dir:
            if self.dir(ino):
                raise MnfsError("directory not empty")
            node.nlink = 0
            parent.nlink -= 1
        else:
            node.nlink -= 1
        del self.dir(parent.ino)[name]
        self.dirty_dirs.add(parent.ino)
        parent.mtime = parent.ctime = time.time_ns()
        if node.nlink:
            self.store(node)
        else:
            self.delete_inode(node)

    def make_dir(self, parent, name, mode=0o755, uid=0, gid=0):
        node = self.new_inode(stat.S_IFDIR | mode, uid, gid,
                              group=(parent.ino - 1) // self.sb.inodes_per_group)
        node.nlink = 2
        self.inodes[node.ino], self.dirs[node.ino] = node, {}
        self.dirty_dirs.add(node.ino)
        self.add(parent, name, node)
        return node

    def make_node(self, parent, name, mode, uid, gid, data, mtime=None):
        node = self.new_inode(mode, uid, gid, mtime,
                              group=(parent.ino - 1) // self.sb.inodes_per_group)
        try:
            self.set_contents(node, data)
        except MnfsError:
            self.delete_inode(node)
            raise
        self.store(node)
        self.add(parent, name, node)
        return node

    def make_parents(self, path):
        node = self.inode(ROOT)
        for part in path.strip("/").split("/")[:-1]:
            entries = self.dir(node.ino)
            if os.fsencode(part) in entries:
                node = self.inode(entries[os.fsencode(part)][0])
                if node.is_link:
                    raise MnfsError("%s: a parent is a symbolic link" % path)
                if not node.is_dir:
                    raise MnfsError("%s: a parent is not a directory" % path)
            else:
                node = self.make_dir(node, os.fsencode(part))
        return node, os.fsencode(path.rstrip("/").rsplit("/", 1)[1])

    def relieve(self):
        """At a consistent point: commit before the journal overflows."""
        if self.log_size() > self.sb.journal_blocks // 3:
            self.commit()


def set_bits(data, first, count, used):
    end = first + count
    while first < end and (first % 8 or end - first < 8):
        if used:
            data[first // 8] |= 1 << first % 8
        else:
            data[first // 8] &= ~(1 << first % 8) & 255
        first += 1
    whole = (end - first) // 8
    if whole > 0:
        data[first // 8:first // 8 + whole] = (b"\xff" if used else b"\0") * whole
        set_bits(data, first + whole * 8, end - first - whole * 8, used)


def clear_runs(data, limit):
    """[(first, count)...] of the clear bits."""
    runs = []
    for match in re.finditer(rb"\x00+|[^\x00\xff]", data):
        if data[match.start()] == 0:
            pieces = [(match.start() * 8, (match.end() - match.start()) * 8)]
        else:
            value, base = data[match.start()], match.start() * 8
            pieces = [(base + bit, 1) for bit in range(8) if not value >> bit & 1]
        for first, count in pieces:
            count = min(count, limit - first)
            if count <= 0:
                break
            if runs and runs[-1][0] + runs[-1][1] == first:
                runs[-1] = (runs[-1][0], runs[-1][1] + count)
            else:
                runs.append((first, count))
    return runs


# --- mkfs -----------------------------------------------------------------------------------------------
def mkfs(image, offset=0, size=None, label="", inodes_per_group=None, journal_blocks=None,
         volume_uuid=None):
    """Create an empty filesystem and return the open Volume."""
    if size is None:
        size = os.fstat(image.fileno()).st_size - offset
    total = min(size // BLOCK, 0xFFFFFFFF)
    raw_label = label.encode("utf-8")
    if len(raw_label) > 31 or b"\0" in raw_label:
        raise MnfsError("a label has at most 31 bytes")
    if total < 512:
        raise MnfsError("a volume needs at least 2 MiB")
    if inodes_per_group is None:
        inodes_per_group = min(max(min(total, GROUP) // 4, 64), 8192)
    if not 16 <= inodes_per_group <= 32768:
        raise MnfsError("16 to 32768 inodes per group")
    inodes_per_group = inodes_per_group + 15 & ~15
    if journal_blocks is None:
        journal_blocks = min(max(total // 64, 128), 4096)
    if not 128 <= journal_blocks <= 8192:
        raise MnfsError("a journal has 128 to 8192 blocks")
    # A last group too small for its own metadata is left out.
    if total % GROUP and total > GROUP and total % GROUP < 2 + inodes_per_group // 16 + 64:
        total -= total % GROUP
    sb = Super()
    groups = -(-total // GROUP)
    orphan_blocks = 4 if total >= 8192 else 1
    now = time.time_ns()
    values = dict(magic=MAGIC, crc=0, version=2, compat=0, incompat=3, ro_compat=0, block_size=BLOCK,
                  total_blocks=total, blocks_per_group=GROUP, group_count=groups,
                  inodes_per_group=inodes_per_group, inode_size=256, group_table=2,
                  orphan_start=2 + -(-groups // 64), orphan_blocks=orphan_blocks,
                  journal_blocks=journal_blocks, uuid=(volume_uuid or uuid_module.uuid4()).bytes,
                  key0=int.from_bytes(os.urandom(4), "little"),
                  key1=int.from_bytes(os.urandom(4), "little"), label=raw_label.ljust(32, b"\0"),
                  state=CLEAN, mount_count=0, created=now, last_mount=0, last_check=now)
    for name, value in values.items():
        setattr(sb, name, value)
    sb.journal_start = sb.orphan_start + orphan_blocks
    data = sb.pack()
    if sb.problem(total):
        raise MnfsError("this geometry does not work: " + sb.problem(total))

    volume = Volume.__new__(Volume)
    volume.image, volume.offset, volume.write_access = image, offset, True
    volume.device_blocks = size // BLOCK
    # Invalidate what was here before anything else.
    volume.careful = False
    volume.write_raw(1, bytes(BLOCK))
    volume.write_raw(volume.device_blocks - 1, bytes(BLOCK))
    seed = crc32c(0, sb.uuid)

    def write_node(block, magic, body=b""):
        raw = HEADER.pack(magic, 0, block) + body.ljust(BLOCK - 16, b"\0")
        volume.write_raw(block, raw[:4] + struct.pack("<I", crc32c(seed, raw)) + raw[8:])
    for i in range(orphan_blocks):
        write_node(sb.orphan_start + i, ORPHAN_MAGIC)
    header = JHEADER.pack(JHEADER_MAGIC, 0, 1, journal_blocks)
    volume.write_raw(sb.journal_start, (header[:4] + struct.pack("<I", crc32c(seed, header)) +
                                        header[8:]).ljust(BLOCK, b"\0"))
    descriptors = []
    inode_bitmap = bytearray(BLOCK)
    set_bits(inode_bitmap, inodes_per_group, GROUP - inodes_per_group, True)
    inode_crc = crc32c(seed, inode_bitmap)
    crcs = {}
    for g in range(groups):
        bitmap = bytearray(BLOCK)
        first, end = sb.data_start(g) - g * GROUP, sb.group_end(g) - g * GROUP
        set_bits(bitmap, 0, first, True)
        set_bits(bitmap, end, GROUP - end, True)
        last = g == groups - 1
        if last:
            set_bits(bitmap, end - 1, 1, True)          # the backup superblock
        key = bytes(bitmap)
        if key not in crcs:
            crcs[key] = crc32c(seed, bitmap)
        place = sb.bitmap(g)
        volume.write_raw(place, bytes(bitmap) + bytes(inode_bitmap))
        raw = GROUP_DESC.pack(0, end - first - last, inodes_per_group, crcs[key], inode_crc, 0,
                              place, place + 1, place + 2)
        crc = crc32c(crc32c(seed, struct.pack("<I", g)), raw)
        descriptors.append(struct.pack("<I", crc) + raw[4:])
    table = b"".join(descriptors)
    volume.write_raw(2, table.ljust(-(-len(table) // BLOCK) * BLOCK, b"\0"))
    volume.write_raw(1, data.ljust(BLOCK, b"\0"))
    volume.write_raw(total - 1, data.ljust(BLOCK, b"\0"))

    volume = Volume(image, offset, size, write=True)
    volume.careful = False              # nothing to lose yet: one flush at the end
    root = volume.new_inode(stat.S_IFDIR | 0o755, 0, 0)
    assert root.ino == ROOT
    root.nlink = 2
    volume.inodes[ROOT], volume.dirs[ROOT] = root, {}
    volume.dirty_dirs.add(ROOT)
    volume.commit()
    return volume


# --- fsck ------------------------------------------------------------------------------------------------
class Checker:
    """Reads everything into a model, notes every deviation, and can write a
    volume that matches the (repaired) model."""

    def __init__(self, volume):
        self.v = volume
        self.problems = list(volume.notes)
        self.nodes, self.entries = {}, {}
        self.orphans, self.fix_links = {}, {}
        self.bad_dirs, self.shared, self.erase = set(), [], []

    def bad(self, text, *args):
        self.problems.append(text % args if args else text)

    def run(self):
        v, sb = self.v, self.v.sb
        if v.backup_used:
            self.bad("the primary superblock is damaged")
        else:
            copy = Super.parse(v.read_raw(sb.total_blocks - 1))
            if copy.problem(v.device_blocks):
                self.bad("the backup superblock is damaged")
        if sb.state & ERRORS:
            self.bad("the driver has recorded errors")
        for g in sorted(v.bad_groups):
            self.bad("descriptor of group %d", g)
        self.owner = {}                 # block -> inode, for blocks used more than once
        self.used = [bytearray(BLOCK) for _ in range(sb.group_count)]
        for g in range(sb.group_count):
            first, end = sb.data_start(g) - g * GROUP, sb.group_end(g) - g * GROUP
            set_bits(self.used[g], 0, first, True)
            set_bits(self.used[g], end, GROUP - end, True)
        last = sb.total_blocks - 1
        set_bits(self.used[last // GROUP], last % GROUP, 1, True)
        self.read_orphans()
        self.read_inodes()
        self.read_tree()
        self.check_counts()
        self.check_bitmaps()
        return not self.problems

    def read_orphans(self):
        v = self.v
        for i in range(v.sb.orphan_blocks):
            place = v.sb.orphan_start + i
            data = bytes(v.block(place))
            magic, crc, own = HEADER.unpack_from(data)
            if magic != ORPHAN_MAGIC or own != place or \
                    crc32c(v.seed, data[:4] + bytes(4) + data[8:]) != crc:
                self.bad("orphan table block %d", i)
                continue
            for slot, ino in enumerate(struct.unpack_from("<%dI" % ORPHANS, data, 16)):
                if ino:
                    if ino > v.sb.group_count * v.sb.inodes_per_group or ino in self.orphans:
                        self.bad("orphan table refers to inode %d", ino)
                    else:
                        self.orphans[ino] = i * ORPHANS + slot

    def claim(self, node, start, count):
        """Mark blocks as used; returns False when some already are."""
        group, bit = divmod(start, GROUP)
        data, ok = self.used[group], True
        whole = count >= 16 and not any(data[(bit + 7) // 8:(bit + count) // 8])
        if whole:
            edge = [k for k in range(bit, min((bit + 7) // 8 * 8, bit + count))] + \
                   [k for k in range((bit + count) // 8 * 8, bit + count)]
        else:
            edge = range(bit, bit + count)
        for k in edge:
            if data[k // 8] >> k % 8 & 1:
                ok = False
                break
        if ok:
            set_bits(data, bit, count, True)
        return ok

    def read_inodes(self):
        v = self.v
        per_group = v.sb.inodes_per_group
        for g in range(v.sb.group_count):
            bitmap, empty = v.bitmap(g, True), False
            damaged = g in v.bad_groups or crc32c(v.seed, bitmap) != v.groups[g][4]
            if damaged:
                self.bad("inode bitmap of group %d", g)
            for index in range(per_group):
                ino = g * per_group + index + 1
                marked = bitmap[index // 8] >> index % 8 & 1
                if not marked:
                    if not index % 16:
                        empty = v.block(v.inode_place(ino)[0]) == bytes(BLOCK)
                    if empty:
                        continue
                node = v.parse_inode(ino)
                if not marked and "checksum" in node.problems:
                    continue            # free, as far as anyone can tell
                if not marked and not damaged:
                    self.bad("inode %d is in use but marked free", ino)
                hopeless = [p for p in node.problems if p in ("checksum", "type or flags")]
                if node.problems:
                    self.bad("inode %d: %s", ino, "; ".join(node.problems[:3]))
                if hopeless:
                    self.erase.append(ino)
                    continue
                self.nodes[ino] = node
        for ino in list(self.nodes):
            node = self.nodes[ino]
            if not node.nlink and ino not in self.orphans:
                self.bad("inode %d is deleted but still allocated", ino)
            for block in node.nodes:
                if not self.claim(node, block, 1):
                    self.bad("inode %d: extent node %d is used twice", ino, block)
                    self.shared.append(ino)
            for logical, count, start in node.extents:
                if not self.claim(node, start, count):
                    self.bad("inode %d: blocks %d+%d are used twice", ino, start, count)
                    self.shared.append(ino)
            end = node.extents[-1][0] + node.extents[-1][1] if node.extents else 0
            if end > -(-node.size // BLOCK) and ino not in self.orphans:
                self.bad("inode %d has blocks after its end", ino)
        for ino in self.orphans:
            if ino not in self.nodes:
                self.bad("orphan table refers to the free inode %d", ino)

    def read_tree(self):
        v = self.v
        self.links = {}
        self.parent = {}
        root = self.nodes.get(ROOT)
        if root is None or not root.is_dir or not root.nlink:
            self.bad("there is no root directory")
            return
        pending, seen = [ROOT], {ROOT}
        while pending:
            ino = pending.pop()
            node = self.nodes[ino]
            before = len(self.problems)
            entries = v.parse_dir(node, self.problems)
            if len(self.problems) != before:
                self.bad_dirs.add(ino)
            self.entries[ino] = entries
            for name in list(entries):
                target, kind = entries[name]
                child = self.nodes.get(target)
                shown = "%r in directory %d" % (name.decode("utf-8", "replace"), ino)
                if child is None or not child.nlink:
                    self.bad("%s refers to the free inode %d", shown, target)
                    del entries[name]
                    self.bad_dirs.add(ino)
                    continue
                if kind != DT[stat.S_IFMT(child.mode)]:
                    self.bad("%s has the wrong type", shown)
                    entries[name] = (target, DT[stat.S_IFMT(child.mode)])
                    self.bad_dirs.add(ino)
                if child.is_dir:
                    if target in seen:
                        self.bad("%s is a second name of a directory", shown)
                        del entries[name]
                        self.bad_dirs.add(ino)
                        continue
                    seen.add(target)
                    self.parent[target] = ino
                    pending.append(target)
                self.links[target] = self.links.get(target, 0) + 1
        self.lost = [ino for ino, node in self.nodes.items()
                     if node.nlink and ino != ROOT and ino not in self.links]
        for ino in self.lost:
            self.bad("inode %d has no name", ino)

    def check_counts(self):
        for ino, node in self.nodes.items():
            if not node.nlink or (ino != ROOT and ino not in self.links):
                continue
            expected = self.links.get(ino, 0)
            if node.is_dir:
                expected = 2 + sum(1 for child, _ in self.entries.get(ino, {}).values()
                                   if self.nodes[child].is_dir)
            if node.nlink != expected:
                self.bad("inode %d has %d links, not %d", ino, expected, node.nlink)
                self.fix_links[ino] = expected

    def check_bitmaps(self):
        v = self.v
        for g in range(v.sb.group_count):
            bitmap = v.bitmap(g)
            free_blocks, free_inodes, dirs, crc, _ = v.groups[g]
            if g not in v.bad_groups and crc32c(v.seed, bitmap) != crc:
                self.bad("block bitmap of group %d", g)
            elif bytes(bitmap) != bytes(self.used[g]):
                lost = sum(bin(a & ~b).count("1") for a, b in zip(bitmap, self.used[g]))
                missing = sum(bin(b & ~a).count("1") for a, b in zip(bitmap, self.used[g]))
                self.bad("group %d: %d blocks marked but unused, %d used but not marked", g, lost,
                         missing)
            want = GROUP - int.from_bytes(self.used[g], "little").bit_count()
            here = [ino for ino in self.nodes if (ino - 1) // v.sb.inodes_per_group == g]
            if free_blocks != want:
                self.bad("group %d: %d free blocks, not %d", g, want, free_blocks)
            if free_inodes != v.sb.inodes_per_group - len(here):
                self.bad("group %d: %d free inodes, not %d", g, v.sb.inodes_per_group - len(here),
                         free_inodes)
            if dirs != sum(self.nodes[ino].is_dir for ino in here):
                self.bad("group %d: %d directories, not %d", g,
                         sum(self.nodes[ino].is_dir for ino in here), dirs)
            tail = v.bitmap(g, True)
            if any(not tail[k // 8] >> k % 8 & 1 for k in range(v.sb.inodes_per_group, GROUP, 8)):
                self.bad("group %d: end of the inode bitmap", g)

    # Repair
    def repair(self):
        v = self.v
        v.freed = []
        # Structures that cannot be trusted lose their storage; what is left of
        # their contents is copied to new blocks below.
        rewrite = {}
        for ino, node in self.nodes.items():
            if node.problems or ino in self.shared:
                if node.flags & INLINE:
                    node.payload = node.payload[:min(node.size, PAYLOAD)]
                    node.size = len(node.payload)
                elif not node.is_dir:
                    end = max([e[0] + e[1] for e in node.extents], default=0) * BLOCK
                    node.size = min(node.size, end)
                    rewrite[ino] = [(logical, bytes(v.read_raw(start, count)))
                                    for logical, count, start in node.extents]
                else:
                    self.bad_dirs.add(ino)
                node.problems = []
                if not node.flags & INLINE:
                    node.extents, node.nodes = [], []
            end = -(-node.size // BLOCK)
            node.extents = [(l, min(c, end - l), s) for l, c, s in node.extents if l < end]
        self.erase += [i for i, node in self.nodes.items() if not node.nlink]
        for ino in self.erase:
            self.nodes.pop(ino, None)
            block, at = v.inode_place(ino)
            v.modify(block)[at:at + 256] = bytes(256)
        if ROOT not in self.nodes or not self.nodes[ROOT].is_dir:
            root = Inode(ROOT, stat.S_IFDIR | 0o755)
            self.nodes[ROOT] = root
            self.entries = {ROOT: {}}
            self.links, self.parent = {}, {}
            self.lost = [ino for ino in self.nodes if ino != ROOT]
            self.bad_dirs.add(ROOT)

        # Everything the model says is in use, nothing else.
        sb = v.sb
        v.bad_groups.clear()
        v.free_runs.clear()
        for g in range(sb.group_count):
            first, end = sb.data_start(g) - g * GROUP, sb.group_end(g) - g * GROUP
            bitmap, inodes = v.modify(sb.bitmap(g)), v.modify(sb.bitmap(g) + 1)
            bitmap[:], inodes[:] = bytes(BLOCK), bytes(BLOCK)
            set_bits(bitmap, 0, first, True)
            set_bits(bitmap, end, GROUP - end, True)
            set_bits(inodes, sb.inodes_per_group, GROUP - sb.inodes_per_group, True)
            v.groups[g] = [end - first, sb.inodes_per_group, 0, 0, 0]
            v.dirty_groups.add(g)
        v.mark(sb.total_blocks - 1, 1, True)
        for ino, node in self.nodes.items():
            g, index = divmod(ino - 1, sb.inodes_per_group)
            set_bits(v.bitmap(g, True), index, 1, True)
            v.groups[g][1] -= 1
            v.groups[g][2] += node.is_dir
            for block in node.nodes:
                v.mark(block, 1, True)
            for _, count, start in node.extents:
                v.mark(start, count, True)
            v.inodes[ino] = node
        for i in range(sb.orphan_blocks):
            v.put_node(sb.orphan_start + i, HEADER.pack(ORPHAN_MAGIC, 0, sb.orphan_start + i))

        for ino, pieces in rewrite.items():
            node = self.nodes[ino]
            for logical, data in pieces:
                for start, count in v.alloc(len(data) // BLOCK):
                    v.write_raw(start, data[:count * BLOCK])
                    node.extents.append((logical, count, start))
                    data, logical = data[count * BLOCK:], logical + count

        # Names for lost files; a lost directory keeps its own contents.
        v.dirs = self.entries
        lost = []
        inside = set()
        for ino in self.lost:
            node = self.nodes.get(ino)
            if node is not None and node.is_dir and ino not in self.entries:
                self.entries[ino] = v.parse_dir(node, []) if node.extents else {}
        for ino in self.lost:
            for name, (child, kind) in list(self.entries.get(ino, {}).items()):
                if child not in self.nodes or child == ROOT or child == ino or \
                        (self.nodes[child].is_dir and (child in inside or child in self.parent)):
                    del self.entries[ino][name]
                else:
                    self.entries[ino][name] = (child, DT[stat.S_IFMT(self.nodes[child].mode)])
                    inside.add(child)
            if ino in self.entries:
                self.bad_dirs.add(ino)
        for ino in self.lost:
            if ino in self.nodes and ino not in inside:
                lost.append(ino)
        # Lost directories that contain each other: break the cycle.
        reachable, pending = set(), list(lost)
        while pending:
            ino = pending.pop()
            reachable.add(ino)
            pending += [c for c, _ in self.entries.get(ino, {}).values() if c not in reachable]
        for ino in self.lost:
            if ino in self.nodes and ino not in reachable:
                for entries in self.entries.values():
                    for name in [n for n, e in entries.items() if e[0] == ino]:
                        del entries[name]
                lost.append(ino)
                pending = [ino]
                while pending:
                    k = pending.pop()
                    reachable.add(k)
                    pending += [c for c, _ in self.entries.get(k, {}).values() if c not in reachable]
        if lost:
            root = self.nodes[ROOT]
            place = self.entries[ROOT].get(b"lost+found")
            if place is None or not self.nodes[place[0]].is_dir:
                self.entries[ROOT].pop(b"lost+found", None)
                folder = v.make_dir(root, b"lost+found", 0o700)
                self.nodes[folder.ino] = folder
            else:
                folder = self.nodes[place[0]]
            for ino in lost:
                self.entries[folder.ino][b"inode-%d" % ino] = \
                    (ino, DT[stat.S_IFMT(self.nodes[ino].mode)])
            self.bad_dirs |= {ROOT, folder.ino}

        links = {}
        for entries in self.entries.values():
            for child, _ in entries.values():
                links[child] = links.get(child, 0) + 1
        for ino, node in self.nodes.items():
            node.nlink = links.get(ino, 0)
            if node.is_dir:
                node.nlink = 2 + sum(self.nodes[c].is_dir for c, _ in self.entries[ino].values())
                node.entries = len(self.entries[ino])
        v.dirty_dirs = set(self.bad_dirs) & set(self.nodes)
        for ino, node in self.nodes.items():
            if ino not in v.dirty_dirs:
                node.nodes, old = [], node.nodes
                for block in old:
                    v.free(block, 1, True)
                v.store(node)
        sb.state &= ~ERRORS
        v.commit()


def fsck(image, offset, size, repair, out=print):
    """Returns 0 = clean, 1 = repaired, 4 = errors remain."""
    volume = Volume(image, offset, size, write=repair, tolerant=True)
    if volume.replayed:
        out("replayed %d transactions%s" % (volume.replayed, "" if repair else " (in memory)"))
    checker = Checker(volume)
    clean = checker.run()
    orphans = len(checker.orphans)
    if orphans:
        out("%d deleted or truncated files to clean up" % orphans)
    for problem in checker.problems[:50]:
        out(problem)
    if len(checker.problems) > 50:
        out("... and %d more problems" % (len(checker.problems) - 50))
    if clean and not (repair and orphans):
        if repair:
            volume.sb.last_check = time.time_ns()
            volume.close()
        return 0
    if not repair:
        return 0 if clean else 4
    checker.repair()
    volume.sb.last_check = time.time_ns()
    volume.close()
    again = Checker(Volume(image, offset, size, tolerant=True))
    if again.run():
        out("repaired")
        return 0 if clean else 1
    for problem in again.problems[:20]:
        out("still wrong: " + problem)
    return 4


# --- sync ---------------------------------------------------------------------------------------------------
def read_manifest(path):
    """{path: (kind, mode, uid, gid, extra)} as written by tools/rootfs.py."""
    result = {}
    with open(path, encoding="utf-8") as lines:
        for number, line in enumerate(lines, 1):
            line = line.rstrip("\n")
            if not line:
                continue
            fields = line.split("\t")
            kind, target = fields[:2] if len(fields) >= 5 else ("", "")
            parts = target.split("/")
            if kind not in ("dir", "file", "link") or parts[0] or \
                    any(part in ("", ".", "..") for part in parts[1:]) or \
                    (kind != "dir" and len(fields) != 6):
                raise MnfsError("%s:%d: bad entry: %s" % (path, number, line))
            result[target] = (kind, int(fields[2], 8), int(fields[3]), int(fields[4]),
                              fields[5] if len(fields) > 5 else "")
    return result


def under(path, directory):
    return path.startswith(directory + "/")


class Sync:
    """Bring the system files of a volume up to date without touching anything
    that belongs to the user.  `installed` remembers what the previous run wrote,
    so three versions can be compared: installed, on disk, and new."""

    def __init__(self, volume, manifest, out):
        self.v, self.new, self.out = volume, manifest, out
        self.old, self.record = {}, {}
        self.counts = {"new": 0, "updated": 0, "removed": 0, "kept": 0}
        try:
            text = volume.read_file(volume.resolve(INSTALLED, follow=False)).decode("utf-8")
            for line in text.splitlines():
                kind, path, mode, uid, gid, tag = line.split("\t")
                self.old[path] = (kind, int(mode, 8), int(uid), int(gid), tag)
        except FileNotFoundError:
            pass
        except ValueError:
            out("warning: %s is damaged and will be rebuilt" % INSTALLED)
            self.old = {}

    @staticmethod
    def system(path):
        """Programs and libraries: the build decides.  Configuration below
        /System/Config and everything elsewhere can be edited by the user."""
        return under(path, "/System") and not under(path, "/System/Config")

    @staticmethod
    def tag(kind, data):
        if kind == "file":
            return "%08x:%d" % (zlib.crc32(data), len(data))
        return os.fsdecode(data) if kind == "link" else "-"

    def on_disk(self, path):
        """(parent, name, node or None)"""
        parent, name = self.v.make_parents(path)
        entry = self.v.dir(parent.ino).get(name)
        return parent, name, self.v.inode(entry[0]) if entry else None

    def describe(self, node):
        kind = "dir" if node.is_dir else "file" if node.is_file else "link" if node.is_link else "?"
        data = b"" if node.is_dir or kind == "?" else self.v.read_file(node)
        return (kind, stat.S_IMODE(node.mode), node.uid, node.gid, self.tag(kind, data))

    def install(self, path, kind, mode, uid, gid, extra):
        v, mtime, data = self.v, None, b""
        if kind == "file":
            with open(extra, "rb") as source:
                data = source.read()
                mtime = os.fstat(source.fileno()).st_mtime_ns
        elif kind == "link":
            data = os.fsencode(extra)
            if not 0 < len(data) < BLOCK:
                raise MnfsError("%s: bad link target" % path)
        want = (kind, mode, uid, gid, self.tag(kind, data))
        old = self.old.get(path)
        try:
            parent, name, node = self.on_disk(path)
        except MnfsError as error:
            if old:
                self.record[path] = old
            self.out("warning: %s" % error)
            return
        if node is None:
            # A user may remove an application; the system repairs itself.
            if old == want and kind != "dir" and not under(path, "/System"):
                self.record[path] = old
                return
            self.create(parent, name, want, data, mtime)
            self.counts["new"] += 1
        else:
            have = self.describe(node)
            if have != want:
                if have[0] == "dir" and kind == "dir":
                    mine = old is None or have[1:4] == old[1:4] or old[1:4] != want[1:4]
                else:
                    mine = self.system(path) or have == old
                    if have[0] != kind and have[0] in ("dir", "?"):
                        mine = False
                if not mine:
                    self.counts["kept"] += 1
                    if old != want:
                        self.out("kept %s: it was changed inside MiniOS" % path)
                    if old:
                        self.record[path] = old
                    return
                self.replace(parent, name, node, have, want, data, mtime)
                self.counts["updated"] += 1
        self.record[path] = want

    def create(self, parent, name, want, data, mtime):
        kind, mode, uid, gid, _ = want
        if kind == "dir":
            self.v.make_dir(parent, name, mode, uid, gid)
        else:
            form = stat.S_IFREG if kind == "file" else stat.S_IFLNK
            self.v.make_node(parent, name, form | mode, uid, gid, data, mtime)

    def replace(self, parent, name, node, have, want, data, mtime):
        v = self.v
        if have[0] == want[0] and have[4] == want[4]:   # only the attributes
            node.mode = stat.S_IFMT(node.mode) | want[1]
            node.uid, node.gid = want[2], want[3]
            node.ctime = time.time_ns()
            v.store(node)
            return
        if want[0] == "dir":
            v.remove(parent, name)
            self.create(parent, name, want, data, mtime)
            return
        # A new object under the old name, like rename() does: never half a file.
        fresh = v.new_inode((stat.S_IFREG if want[0] == "file" else stat.S_IFLNK) | want[1],
                            want[2], want[3], mtime,
                            group=(parent.ino - 1) // v.sb.inodes_per_group)
        try:
            v.set_contents(fresh, data)
        except MnfsError:
            v.delete_inode(fresh)
            raise
        v.store(fresh)
        v.remove(parent, name)
        v.add(parent, name, fresh)

    def run(self):
        for path in sorted(self.new):
            if path == INSTALLED:
                continue
            self.install(path, *self.new[path])
            self.v.relieve()
        for path in sorted(self.old, reverse=True):
            if path not in self.new:
                self.delete(path)
                self.v.relieve()
        text = "".join("%s\t%s\t%04o\t%d\t%d\t%s\n" % (kind, path, mode, uid, gid, tag)
                       for path, (kind, mode, uid, gid, tag) in sorted(self.record.items()))
        parent, name, node = self.on_disk(INSTALLED)
        data = text.encode("utf-8")
        want = ("file", 0o644, 0, 0, self.tag("file", data))
        if node is None:
            self.create(parent, name, want, data, None)
        elif self.describe(node) != want:
            self.replace(parent, name, node, self.describe(node), want, data, None)
        self.v.commit()
        return self.counts

    def delete(self, path):
        try:
            node = self.v.resolve(path, follow=False)
            parent = self.v.resolve(path.rsplit("/", 1)[0] or "/", follow=False)
        except FileNotFoundError:
            return
        name = os.fsencode(path.rsplit("/", 1)[1])
        have = self.describe(node)
        old = self.old[path]
        if have[0] != old[0] or (not self.system(path) and have != old and have[0] != "dir"):
            self.out("kept %s: it was changed inside MiniOS" % path)
            return
        if node.is_dir and self.v.dir(node.ino):
            return                      # contains files of the user
        self.v.remove(parent, name)
        self.counts["removed"] += 1


def sync(volume, manifest_path, out=print):
    counts = Sync(volume, read_manifest(manifest_path), out).run()
    out("system files: %(new)d new, %(updated)d updated, %(removed)d removed, "
        "%(kept)d kept as changed by the user" % counts)
    return counts


# --- Import of MiniOS 0.1 images ---------------------------------------------------------------------------------
V1_NODE = struct.Struct("<B3xIBxHb25sH1025s3x")
V1_DEFAULT = ("readme.txt", b"MiniOS disk filesystem. Files survive reboot.")


def read_v1(path):
    """[(parent index, name, is directory, owner, mode, data)] by node number."""
    with open_image(path) as image:
        image.seek(512)
        header = image.read(16)
        if len(header) < 16 or struct.unpack("<4I", header) != (0x53464E4D, 1, V1_NODE.size, 32):
            raise MnfsError("%s is not a MiniOS 0.1 image" % path)
        image.seek(1024)
        data = image.read(V1_NODE.size * 32)
    if len(data) < V1_NODE.size * 32:
        raise MnfsError("%s is truncated" % path)
    nodes = []
    for used, kind, owner, mode, parent, name, size, contents in V1_NODE.iter_unpack(data):
        name = name.split(b"\0")[0].decode("latin-1").replace("/", "_")
        if name in ("", ".", ".."):
            name = "unnamed"
        nodes.append((parent, name, kind == 1, owner, mode, contents[:min(size, 1024)])
                     if used and kind in (0, 1) else None)
    return nodes


def import_v1(volume, path, out=print):
    nodes = read_v1(path)
    base, name = volume.make_parents("/Users/Shared/Imported/x")
    folders, count = {0: base}, 0
    now = time.time_ns()

    def folder(index, depth=0):
        if index in folders:
            return folders[index]
        node = nodes[index] if 0 <= index < 32 else None
        if node is None or not node[2] or depth > 32:       # damaged: use the top
            return base
        parent = folder(node[0], depth + 1)
        existing = volume.dir(parent.ino).get(os.fsencode(node[1]))
        if existing and volume.inode(existing[0]).is_dir:
            folders[index] = volume.inode(existing[0])
        else:
            uid = 1000 if node[3] else 0
            folders[index] = volume.make_dir(parent, free_name(parent, node[1]), node[4] & 0o777 | 0o500,
                                             uid, 100 if uid else 0)
        return folders[index]

    def free_name(parent, wanted):
        stem, dot, extension = wanted.rpartition(".")
        if not stem:
            stem, dot, extension = wanted, "", ""
        for number in range(1, 1000):
            name = os.fsencode(wanted if number == 1 else "%s %d%s%s" % (stem, number, dot, extension))
            if name not in volume.dir(parent.ino):
                return name
        raise MnfsError("too many files called %s" % wanted)

    for index, node in enumerate(nodes):
        if node is None or index == 0:
            continue
        if node[2]:
            folder(index)
            continue
        if node[0] == 0 and (node[1], node[5]) == V1_DEFAULT:
            continue
        parent = folder(node[0])
        existing = volume.dir(parent.ino).get(os.fsencode(node[1]))
        if existing and volume.inode(existing[0]).is_file and \
                volume.read_file(volume.inode(existing[0])) == node[5]:
            continue                    # imported before
        uid = 1000 if node[3] else 0
        volume.make_node(parent, free_name(parent, node[1]), stat.S_IFREG | node[4] & 0o777 | 0o400,
                         uid, 100 if uid else 0, node[5], now)
        count += 1
        volume.relieve()
    volume.commit()
    out("imported %d files into /Users/Shared/Imported" % count)
    return count


# --- Command line ---------------------------------------------------------------------------------------------------
def describe_line(volume, node, name):
    target = " -> " + os.fsdecode(volume.read_file(node)) if node.is_link else ""
    when = time.strftime("%Y-%m-%d %H:%M", time.gmtime(node.mtime / 1e9))
    return "%s %3d %5d %5d %10d %s %s%s" % (stat.filemode(node.mode), node.nlink, node.uid, node.gid,
                                            node.size, when, name, target)


def dump(volume, path, out=print):
    """One line per object, for comparisons: type mode uid gid nlink size crc path"""
    def visit(node, path):
        crc = 0
        if node.is_file or node.is_link:
            for piece in volume.chunks(node):
                crc = zlib.crc32(piece, crc)
        size = node.entries if node.is_dir else node.size
        out("%s %04o %d %d %d %d %08x %s" % (stat.filemode(node.mode)[0], stat.S_IMODE(node.mode),
                                             node.uid, node.gid, node.nlink, size, crc, path or "/"))
        if node.is_dir:
            for name in sorted(volume.dir(node.ino)):
                visit(volume.inode(volume.dir(node.ino)[name][0]), path + "/" + os.fsdecode(name))
    path = "" if path == "/" else path.rstrip("/")
    visit(volume.resolve(path, follow=False), path)


def print_info(volume):
    sb = volume.sb
    data = sum(sb.group_end(g) - sb.data_start(g) for g in range(sb.group_count))
    free = sum(group[0] for group in volume.groups)
    print("label          %s" % sb.text_label)
    print("uuid           %s" % uuid_module.UUID(bytes=sb.uuid))
    print("size           %d MiB (%d blocks, %d groups)" % (sb.total_blocks >> 8, sb.total_blocks,
                                                            sb.group_count))
    print("free           %d MiB (%d of %d blocks)" % (free >> 8, free, data - 1))
    print("inodes         %d, %d free" % (sb.group_count * sb.inodes_per_group,
                                          sum(group[1] for group in volume.groups)))
    print("journal        %d blocks, %d transactions to replay" % (sb.journal_blocks, volume.replayed))
    print("state          %s%s" % ("clean" if sb.state & CLEAN else "in use or not unmounted",
                                   ", with errors" if sb.state & ERRORS else ""))
    print("mounts         %d" % sb.mount_count)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--offset", type=lambda text: int(text, 0), help="volume offset in bytes")
    parser.add_argument("--partition", type=int, help="partition number of a disk image")
    commands = parser.add_subparsers(dest="command", required=True)

    def command(name, *names):
        sub = commands.add_parser(name)
        for argument in names:
            sub.add_argument(argument)
        return sub
    sub = command("mkfs", "image")
    sub.add_argument("--size-mb", type=int, help="create the image if it does not exist")
    sub.add_argument("--label", default="MiniOS")
    sub.add_argument("--inodes-per-group", type=int)
    sub.add_argument("--journal-blocks", type=int)
    sub = commands.add_parser("fsck")
    sub.add_argument("-y", action="store_true", dest="repair", help="repair")
    sub.add_argument("-q", action="store_true", dest="quiet")
    sub.add_argument("images", nargs="+")
    command("sync", "image").add_argument("--manifest", required=True)
    command("ls", "image", "path").add_argument("-l", action="store_true", dest="long")
    commands.add_parser("dump").add_argument("image")
    commands.choices["dump"].add_argument("path", nargs="?", default="/")
    command("cat", "image", "path")
    command("get", "image", "path", "file")
    sub = command("put", "image", "file", "path")
    sub.add_argument("--mode", type=lambda text: int(text, 8), default=0o644)
    sub.add_argument("--uid", type=int, default=0)
    sub.add_argument("--gid", type=int, default=0)
    command("info", "image")
    command("import-v1", "image", "old_image")
    args = parser.parse_args(argv)

    if args.command == "fsck":
        result = 0
        for path in args.images:
            with open_image(path, args.repair) as image:
                prefix = path + ": " if len(args.images) > 1 else ""
                try:
                    code = fsck(image, *locate(image, args.partition, args.offset), args.repair,
                                lambda text: print(prefix + text))
                except MnfsError as error:
                    print("%s%s" % (prefix, error))
                    code = 4
                if code == 0 and not args.quiet:
                    print("%sclean" % prefix)
                result = max(result, code)
        return result

    write = args.command in ("mkfs", "sync", "put", "import-v1")
    size = args.size_mb << 20 if args.command == "mkfs" and args.size_mb else None
    with open_image(args.image, write, size) as image:
        place = locate(image, args.partition, args.offset)
        if args.command == "mkfs":
            volume = mkfs(image, *place, args.label, args.inodes_per_group, args.journal_blocks)
            volume.close()
            os.fsync(image.fileno())
            return 0
        volume = Volume(image, *place, write=write)
        if args.command == "sync":
            sync(volume, args.manifest)
        elif args.command == "ls":
            node = volume.resolve(args.path)
            names = sorted(volume.dir(node.ino)) if node.is_dir else [None]
            for name in names:
                child = volume.inode(volume.dir(node.ino)[name][0]) if name else node
                shown = os.fsdecode(name) if name else args.path
                print(describe_line(volume, child, shown) if args.long else shown)
        elif args.command == "dump":
            dump(volume, args.path)
        elif args.command in ("cat", "get"):
            node = volume.resolve(args.path)
            if not node.is_file:
                raise MnfsError("%s is not a regular file" % args.path)
            with (open(args.file, "wb") if args.command == "get" else
                  os.fdopen(os.dup(1), "wb")) as target:
                for piece in volume.chunks(node):
                    target.write(piece)
        elif args.command == "put":
            with open(args.file, "rb") as source:
                data = source.read()
            parent, name = volume.make_parents(args.path)
            if name in volume.dir(parent.ino):
                if not volume.inode(volume.dir(parent.ino)[name][0]).is_file:
                    raise MnfsError("%s exists and is not a file" % args.path)
                volume.remove(parent, name)
            volume.make_node(parent, name, stat.S_IFREG | args.mode & 0o7777, args.uid, args.gid, data)
        elif args.command == "info":
            print_info(volume)
        elif args.command == "import-v1":
            import_v1(volume, args.old_image)
        volume.close()
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (MnfsError, OSError) as problem:
        sys.exit("mnfs: %s" % problem)
