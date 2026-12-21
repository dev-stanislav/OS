# MNFS 2 on-disk format

MNFS 2 is the native filesystem of MiniOS. All integers are little endian;
"block" means 4096 bytes; block numbers count from the start of the volume
(normally a partition). Implementations: the kernel driver (`kernel/fs/mnfs`)
and the host tool (`tools/mnfs.py`). They share no code, and the tests check
each against the other.

Limits: volumes up to 2^32 blocks (16 TiB), files up to 2^32−1 blocks (about
16 TiB, sparse), names up to 255 bytes (any bytes except `/` and NUL, normally
UTF-8, case sensitive), 32768 inodes per 128 MiB.

## Layout

    block 0          left alone (boot code)
    block 1          superblock
    block 2 ...      group table, orphan table, journal
    then group 0:    block bitmap, inode bitmap, inode table, data
    32768*g          group g: block bitmap, inode bitmap, inode table, data
    last block       backup superblock

The position of everything follows from the superblock, so the pointers in the
group table are only a cross-check and a damaged group table can be rebuilt.

    overhead(g)  = g == 0 ? 2 + group_blocks + orphan_blocks + journal_blocks : 0
    bitmap(g)    = 32768*g + overhead(g)
    inode_bitmap = bitmap + 1
    inode_table  = bitmap + 2        (inodes_per_group / 16 blocks)
    group_blocks = ceil(group_count / 64)

## Checksums

Every metadata structure has a CRC32C (Castagnoli) computed with its own `crc`
field as zero. The initial value is `seed = crc32c(0, uuid)`, so remains of an
older filesystem are never mistaken for current data. The superblock itself
starts from 0. File contents have no checksum.

| Structure | covers |
|---|---|
| superblock | bytes 0–511 (one sector: updates are atomic) |
| group descriptor | crc32c(seed, group number as u32), then 64 bytes |
| inode | crc32c(seed, inode number as u32), then 256 bytes |
| bitmaps | the block; stored in the group descriptor |
| extent node, directory block, orphan block | the block (it contains its own block number) |

## Superblock

| off | type | field |
|---|---|---|
| 0 | char[8] | magic `MiniFS2\n` |
| 8 | u32 | crc |
| 12 | u32 | version = 2 |
| 16 | u32 | compatible features (unknown bits are ignored) |
| 20 | u32 | incompatible features (unknown bit: do not mount) |
| 24 | u32 | read-only compatible features (unknown bit: mount read-only) |
| 28 | u32 | block size = 4096 |
| 32 | u64 | total blocks |
| 40 | u32 | blocks per group = 32768 |
| 44 | u32 | group count = ceil(total / 32768) |
| 48 | u32 | inodes per group (multiple of 16, 16…32768) |
| 52 | u32 | inode size = 256 |
| 56 | u64 | first block of the group table = 2 |
| 64 | u64 | first block of the journal |
| 72 | u32 | journal blocks (128…8192) |
| 76 | u32 | orphan table blocks (1…16) |
| 80 | u64 | first block of the orphan table |
| 88 | u8[16] | uuid |
| 104 | u32[2] | hash seed |
| 112 | char[32] | label, NUL padded UTF-8 (at most 31 bytes) |
| 144 | u32 | state: bit 0 cleanly unmounted, bit 1 errors were found |
| 148 | u32 | mount count |
| 152 | s64 | creation time (every time is unix time in ns) |
| 160 | s64 | last mount |
| 168 | s64 | last check |

Incompatible feature bits: 1 = journal, 2 = hashed directories. Both are always
set in version 2.0. No other bits are defined yet.

The superblock is written only by mkfs, mount, unmount and fsck, never through
the journal; first the primary, then the backup.

## Groups

A group descriptor is 64 bytes, 64 per block:

| off | type | field |
|---|---|---|
| 0 | u32 | crc |
| 4 | u32 | free blocks |
| 8 | u32 | free inodes |
| 12 | u32 | crc of the block bitmap |
| 16 | u32 | crc of the inode bitmap |
| 20 | u32 | directories |
| 24 | u64 | block bitmap |
| 32 | u64 | inode bitmap |
| 40 | u64 | inode table |
| 48 | | zero |

In both bitmaps a set bit means "in use"; bit n is bit n%8 of byte n/8. Bits
past the end of the volume or past `inodes_per_group` are set. An extent never
crosses a group boundary.

## Inodes

Inode numbers start at 1 (the root directory). Inode n is entry
(n−1) % inodes_per_group of group (n−1) / inodes_per_group. An inode table
entry means something only while its bitmap bit is set, so mkfs does not clear
the tables (the seed of the checksums changes with every mkfs).  Deleting an
inode clears its entry: an entry with a valid checksum whose bit is clear is
damage, which the driver checks before it reuses a number.

| off | type | field |
|---|---|---|
| 0 | u32 | crc |
| 4 | u32 | generation (random) |
| 8 | u32 | mode: type and permissions as in `struct stat` |
| 12 | u32 | nlink (directories: 2 + number of subdirectories) |
| 16 | u32 | uid |
| 20 | u32 | gid |
| 24 | u32 | flags: 1 = the payload holds the contents |
| 28 | u16 | entries in the payload |
| 30 | u16 | depth of the extent tree (0…4) |
| 32 | u64 | size in bytes |
| 40 | u64 | allocated blocks: data and extent nodes |
| 48 | u64 | device number |
| 56 | s64[4] | atime, mtime, ctime, birth time |
| 88 | u32 | directories: number of names |
| 92 | u32 | zero |
| 96 | u8[160] | payload |

* **Inline contents** (flag 1): regular files and symbolic links of at most 160
  bytes keep their contents in the payload; bytes after `size` are zero.
* Otherwise the payload is the root of a B+ tree of extents. With depth 0 it
  holds up to 10 extents `{u32 logical, u32 count, u64 start}`, sorted, not
  overlapping, `count` ≥ 1. With depth d > 0 it holds index entries
  `{u32 logical, u32 zero, u64 block}` that point to nodes of level d−1.
* An extent node is a block: `u32 magic "MNXT", u32 crc, u64 own block, u32
  inode, u16 count, u16 level, u64 zero`, then up to 254 entries of 16 bytes:
  extents on level 0, index entries above. The `logical` of an index entry is
  less than or equal to the first `logical` of the node it points to, and
  greater than everything in the nodes before it. Nodes are never empty.
* A logical block without an extent is a hole and reads as zero. Bytes in the
  last block after `size` are undefined; whoever extends the file clears them.
* Blocks after `size` exist only while the inode is in the orphan table.

## Directories

The file contents of a directory are directory blocks; size is a multiple of
4096 and there are no holes. Block 0 is the root of a search tree ordered by
name hash. Header of each block:

| off | type | field |
|---|---|---|
| 0 | u32 | magic `MNDR` |
| 4 | u32 | crc |
| 8 | u64 | own block number |
| 16 | u32 | inode of the directory |
| 20 | u16 | level: 0 = leaf |
| 22 | u16 | count of records or index entries |
| 24 | u16 | bytes used, including the header |
| 26 | | zero up to 32 |

* **Index block** (level > 0, at most 508 entries): `{u32 hash, u32 logical
  block}` sorted by strictly ascending hash. Entry i leads to all names with
  hash(i) ≤ h < hash(i+1). The first hash equals the lower bound of the block
  itself (0 for the root). The tree has at most 4 levels.
* **Leaf**: records without gaps, sorted by ascending hash (equal hashes in any
  order): `u32 hash, u32 inode, u8 name length, u8 type (DT_*), name`, padded
  with zeros to a multiple of 4. Names with equal hashes are always in the same
  leaf. Leaves may be empty; emptying the whole directory makes it one leaf.
* `.` and `..` are not stored.
* The hash is HalfSipHash-1-3 (32-bit output) of the name with the hash seed of
  the superblock as key.

Splitting the root moves its contents to a new block, so block 0 stays the root.

## Orphan table

Blocks `u32 magic "MNOR", u32 crc, u64 own block, u32 inode[1020]` list inodes
whose storage must be cleaned up if the system stops: files with nlink 0 that are
still open (delete them), and files being truncated (free the blocks after
`size`). 0 is an empty slot. Mounting for writing processes the table.

## Journal

A write-ahead log for metadata (every structure above except the superblock).
File data is *ordered*: it is written to its place and flushed before the
transaction that refers to it.

Block 0 of the journal, the header: `u32 magic "MNJH", u32 crc (over 64 bytes),
u64 seq, u32 journal blocks`, zeros. Transactions follow from journal block 1,
the first with number `seq`, each next one with the number increased by one:

    descriptor  u32 magic "MNJD", u32 crc (block), u64 seq, u32 count,
                u32 revokes, u64 zero, u64 target[count], u64 revoked[revokes]
                (count + revokes <= 508)
    count blocks of new contents
    ... more descriptors with their blocks ...
    commit      u32 magic "MNJC", u32 crc (over 64 bytes), u64 seq,
                u32 blocks (of this transaction before the commit block),
                u32 crc of those blocks (from the seed), s64 time

All of it is written at once followed by one cache flush: the checksum in the
commit block proves that everything arrived, in whatever order the drive wrote.

*Replay*: read transactions until one is missing, has a wrong number or a wrong
checksum. Write the blocks of the complete ones to their targets in order, except
where the same or a later transaction revokes the target. Flush, then write the
header with a new, larger `seq`, flush. Replaying twice gives the same result.

*Checkpoint*: when little room is left, all logged blocks are written to their
places, the drive is flushed, the header gets the next `seq` and is flushed;
only then is the log overwritten from block 1.

Rules that make a crash at any write harmless:

1. A block freed by a transaction is not reused before that transaction has
   committed (its bit in the bitmap is cleared at commit time).
2. A freed metadata block is revoked, so that an old copy in the log can never
   overwrite the file data that lives there later.
3. Metadata is written to its place only after its transaction has committed.
4. Operations are atomic: they change the running transaction completely or
   not at all. Several operations share a transaction, which commits after 5
   seconds, on fsync/sync, or when it grows large.

## Consistency check

`tools/mnfs.py fsck` replays the journal, processes the orphan table and then
verifies everything stated here: superblocks, descriptors, checksums, extent
trees (order, range, no block used twice), directory trees (hash order, names,
types, targets), connectivity from the root, link counts, both bitmaps and all
counters. `-y` repairs; files without a name are moved to `/lost+found`.
