# File format, version 1

This is the complete specification of a BloodyKV database file. A program that
follows it can read and write databases without looking at the source.
[`tests/format.py`](tests/format.py) is one that reads them, and the tests make
sure that it agrees with the engine. The format may still change before 1.0. From
the first release on, every change raises the version.

All integers are little-endian unless stated otherwise. `a..b` means the bytes
from offset `a` up to and not including `b`. LEB128 is the unsigned variable
length encoding, in its shortest form. XXH64 is the hash function
[specified here](https://github.com/Cyan4973/xxHash/blob/dev/doc/xxhash_spec.md).

- [Pages](#pages)
- [References](#references)
- [Meta slots](#meta-slots)
- [Page header](#page-header)
- [Tree nodes](#tree-nodes)
- [Long values](#long-values)
- [Catalog](#catalog)
- [Free-space log](#free-space-log)
- [Sessions and incomplete commits](#sessions-and-incomplete-commits)
- [Creating, opening and committing](#creating-opening-and-committing)
- [Limits](#limits)

## Pages

A file is an array of pages of one size, a power of two from 4096 to 65536
chosen when the database is created. Page `n` starts at byte `n * page_size`.

Pages 0 and 1 are the two [meta slots](#meta-slots). Every other page is, as of
the newest commit, exactly one of these:

- a node of the catalog or of a table's tree;
- part of a long value;
- a page of the free-space log;
- unreferenced, and then listed by the free-space log.

The file may be longer than the page count in the newest meta slot says. The
excess means nothing. It is never shorter than the page count of either slot,
unless that slot's commit is [incomplete](#sessions-and-incomplete-commits).

## References

A reference is a 64-bit number:

| Bits | Meaning |
|---|---|
| 0..40 | page number |
| 40..64 | bits 40..64 of the checksum in the header of that page |

Zero is the reference to nothing. Bit 39 is never set in a file, which limits a
database to 2^39 pages.

A reader must compare the checksum bits with the page it finds. A page that
checks out by itself but does not answer to the reference is a leftover from an
earlier use of the same place: the write that should have replaced it was lost
or went elsewhere.

## Meta slots

Each slot fills one page and describes one commit.

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | the ASCII bytes `BLOODYKV` |
| 8 | 8 | checksum: XXH64 of bytes `16..page_size` of the slot, seeded with the slot number (0 or 1) |
| 16 | 4 | format version: 1 |
| 20 | 4 | page size in bytes |
| 24 | 4 | features a reader must know to read the file: 0 |
| 28 | 4 | reserved, 0 |
| 32 | 8 | number of the commit, higher than any before it |
| 40 | 8 | page count: one past the highest page in use or free |
| 48 | 8 | reference to the root of the [catalog](#catalog), or 0 |
| 56 | 8 | number of tables |
| 64 | 8 | reference to the newest page of the [free-space log](#free-space-log), or 0 |
| 72 | 8 | number of pages of the log |
| 80 | 8 | how many of them the last checkpoint wrote |
| 88 | 4 | length `t` of the log's tail |
| 92 | 4 | number of the [session](#sessions-and-incomplete-commits) that made the commit |
| 96 | 8 | 0, or the number of the first commit whose pages were not flushed before this record; no higher than the commit's own |
| 104 | 24 | reserved, 0 |
| 128 | `t` | the tail of the log |
| 128 + `t` | | zeros up to the end of the page |

The magic bytes, the checksum, the version and the page size keep their places
in every future version, so that any build can tell a file it does not
understand from a damaged one.

## Page header

Every page but the meta slots and the later pages of long values starts with:

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | checksum: XXH64 of the covered bytes from offset 8 on, seeded with the page number |
| 8 | 8 | number of the commit whose transaction wrote the page |
| 16 | 1 | kind: 1 branch, 2 leaf, 3 long value, 4 free-space log |
| 17 | 1 | level: 0 for a leaf, one more than its children for a branch, 0 for the other kinds |
| 18 | 2 | cells in a node; bytes of entries in a log page |
| 20 | 2 | length of the prefix in a node |
| 22 | 2 | bytes at the end of a node that belong to cells, dead ones included |
| 24 | 2 | how many of those no live cell uses |
| 26 | 2 | reserved, 0 |
| 28 | 4 | number of the [session](#sessions-and-incomplete-commits) that wrote the page, or 0 |
| 32 | 8 | link: see each kind |

The checksum covers the whole page, except for long values, where it covers the
header and the value.

## Tree nodes

```
 0        40          40+p             40+p+8n          page_size-heap     page_size
 | header | prefix(p) | n slots, 8 each |      free      | cells             |
```

All keys of a node start with its prefix, which may be empty. Each slot
describes one cell, and slots are in ascending order of their keys, compared as
unsigned bytes with a shorter key first when it is a prefix of the other.

| Offset in slot | Size | Field |
|---:|---:|---|
| 0 | 2 | offset of the cell in the page |
| 2 | 2 | length `s` of the key's suffix: the key without the node's prefix |
| 4 | 4 | the first four bytes of the suffix as a big-endian number, padded with zeros, stored little-endian |

A cell is the `s` suffix bytes followed by a payload. Cells may be in any order
and leave gaps; the sizes of all live cells add up to `heap - dead`.

**Leaf** (kind 2, level 0). The link is 0 and there is at least one cell. The
payload is two bytes of tag and then the value:

- If bit 15 of the tag is clear, the tag is the length of the value, which
  follows.
- If it is set, the tag is `0x8010` and 16 bytes follow: the reference to the
  first page of a [long value](#long-values), and the length of that value.

A value is kept in its leaf if and only if the length of its whole key plus 2
plus its own length is at most `(page_size - 40) / 4 - 8`, rounded down.

**Branch** (kind 1, level 1 or more). The link is the reference to the leftmost
child. The payload of a cell is the 8-byte reference to another child. With
cells `0..n`, the child of cell `i` holds the keys from the key of cell `i`, up
to but not including the key of cell `i + 1`; the leftmost child holds those
below the key of cell 0. Every child is one level lower. A branch may have no
cells, and then has just the leftmost child.

Separators are only boundaries: the key of a cell in a branch need not exist in
any leaf.

## Long values

A long value takes `ceil((40 + length) / page_size)` consecutive pages. The
first starts with a page header of kind 3 whose link is the length of the
value. The value follows at offset 40 and runs on through the later pages
without further headers. What is left of the last page means nothing; write zeros.

## Catalog

The catalog is a tree like any other. Its keys are table names in UTF-8, 1 to
255 bytes long. Its values are 32 bytes:

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | reference to the root of the table's tree, or 0 if it is empty |
| 8 | 8 | number of entries |
| 16 | 8 | how many of them have a long value |
| 24 | 8 | reserved, 0 |

## Free-space log

The log is a stream of entries that says which pages are unreferenced. An entry
is one byte of operation followed by two LEB128 numbers `a` and `b`:

| Operation | Name | Meaning |
|---:|---|---|
| 4 | base | The stream starts here. Commit `a` left the file with `b` pages. |
| 5 | free | Pages `a..a+b` were unreferenced at the base. |
| 1 | commit | Commit `a` left the file with `b` pages. Pages this adds to the file start out unreferenced; pages it takes off the end must have been. |
| 2 | take | That commit put data into pages `a..a+b`, which were unreferenced. |
| 3 | retire | That commit no longer refers to pages `a..a+b`, which held data. |

The stream starts with a base entry, which occurs nowhere else. Free entries
follow it, and then, for each commit, a commit entry and its takes and retires.
A commit that restarts the log writes a base entry with its own number and the
free entries that describe the state after it, and nothing else.

The stream is the contents of the log's pages, oldest first, followed by the
tail in the meta slot. An entry may straddle the border between two of them. A
log page (kind 4) holds entries from offset 40, as many bytes as its count
field says, and its link is the reference to the next older page, or 0. The
pages of the log themselves hold data as far as the log is concerned.

A reader must reject a log that contradicts itself: one that takes a page that
is not unreferenced, retires or frees one that is, or names a page outside the
file.

**Reuse.** A page that commit `T` retired is still part of the snapshots from the
commit that wrote it up to `T - 1`. A writer may reuse it only when none of those
is needed any more. The snapshots in both meta slots count as needed, and so does
every snapshot someone is reading. The log does not say when a page was written,
so a program that reads it back has to assume that every snapshot before `T` has
the page: with commit `P` in the older slot, it may be reused if `T <= P`. Entries
of a base with number `B` say only that the pages were retired by `B` at the
latest, so they are treated as retired by `B`.

## Sessions and incomplete commits

A session is what one program does to a file from opening it to closing it. Its
number is one more than that in the record it opened at, and stays at 2^32 - 1
once it got there. A page carries the number of its session if a commit record
with that number was on the disk before the transaction began which wrote it,
and 0 otherwise.

Let `u` be the field at offset 96 of a meta slot. If it is 0, everything the slot
leads to was flushed before the slot was written. Otherwise the slot may have
reached the disk without the pages of commits from `u` on. Its commit is
complete only if

- the file is as long as the page count says;
- the free-space log can be read, does not contradict itself, and starts with a
  base lower than `u`;
- every page that a commit `c >= u` took, and that is still in use, is there. The
  pages of such a run are nodes, pages of the log and long values, one after the
  other. Each has to have the right checksum, `c` as the number of its commit, and
  the session of the slot. A page is still in use if it is below the page count and
  was not retired or taken again since.

An incomplete commit counts as if its slot were not valid. It was never promised
to anyone.

A writer may set `u` only if its session's number is below 2^32 - 1 and was in a
record on the disk before the commits from `u` on began, and if no place was written
twice with the same numbers of commit and session since then. A transaction that was
given up after it had written pages counts as well: the next one has the same number.

## Creating, opening and committing

**Creating.** A new database is two meta slots, for commits 0 and 1, with two
pages, no catalog, no tables and a log that consists of the entry `base 0 2` or
`base 1 2` in the tail. These bytes depend only on the page size. A file that is
at most two pages long, and in which every 512-byte sector is either the one
those bytes call for or all zeros, is a creation that was interrupted, and may be
created again.

**Opening.** Read both slots. Slot 1 starts one page in; if slot 0 is not valid,
every page size has to be tried. A slot is valid if its magic bytes, page size
and checksum are right. If either valid slot has an unknown version or feature,
the file must not be written to. Otherwise the valid slot with the higher commit
number is the current state, if that commit is complete, and the other slot if it
is not.

What was read may have come from the system's memory and not be on the disk, even
if a later flush succeeds. Before anything relies on it, write the slot again with
the same bytes, and the pages that had to be there for its commit to be complete,
and flush. If the other slot is not valid, or its commit not complete, write this
commit to it as well: what the disk has there may be an older commit that leads to
pages which are free by now.

**Committing.** Write all new pages to places the rule above allows, flush them,
write the meta slot that is not current, and flush that. The first flush may be left
out if the slot says so, as described [above](#sessions-and-incomplete-commits).

## Limits

| | |
|---|---|
| page size | 4 KiB to 64 KiB |
| key length | 0 to `(page_size - 40) / 4 - 26` bytes: 988 for 4 KiB pages, 16348 for 64 KiB |
| value length | 0 to 2^32 - 1 bytes |
| table name | 1 to 255 bytes of UTF-8 |
| pages | fewer than 2^39: 2 PiB with 4 KiB pages |
