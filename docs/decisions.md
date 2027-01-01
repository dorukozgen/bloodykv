# Design decisions

Each entry says what was decided, what else was considered, and why. Statements
about other engines name the file or page they come from, as read on 2027-01-01:
redb 5.0.1, LMDB 1.0.2, libmdbx 0.14.4, bbolt 1.5.1, SQLite 3.56.0. They were
studied for their designs; no code was taken from any of them.

- [1. Copy-on-write without a write-ahead log](#1-copy-on-write-without-a-write-ahead-log)
- [2. Two flushes for each commit, or one on request](#2-two-flushes-for-each-commit-or-one-on-request)
- [3. Both meta slots stay whole](#3-both-meta-slots-stay-whole)
- [4. Node layout](#4-node-layout)
- [5. References that carry checksum bits](#5-references-that-carry-checksum-bits)
- [6. Mappings owned by transactions](#6-mappings-owned-by-transactions)
- [7. A log for free space](#7-a-log-for-free-space)
- [8. Page numbers at commit time](#8-page-numbers-at-commit-time)
- [9. One writer, one process](#9-one-writer-one-process)
- [10. No foreign code](#10-no-foreign-code)
- [11. Opening a database writes to it](#11-opening-a-database-writes-to-it)
- [12. A C interface of numbers and copies](#12-a-c-interface-of-numbers-and-copies)

## 1. Copy-on-write without a write-ahead log

**Decision.** Changed pages are written to new places. There is no log of changes.

**Alternatives.** A write-ahead log, as in SQLite's WAL mode, makes small commits
sequential writes and needs only one flush for each. It also writes every change
twice, needs checkpoints, which readers can hold up indefinitely
(sqlite.org/wal.html §6), and has to be replayed after a crash. A log-structured
merge tree writes even less at first and rewrites data many times later: the
worked example in RocksDB's tuning guide adds up to about 33 times.

**Why.** Snapshots, atomic commits and instant recovery all come from one
mechanism that fits in a few pages of explanation. The price is that a small
commit writes every page from the leaf to the root, about 24 KiB for a table with
a million entries.

## 2. Two flushes for each commit, or one on request

**Decision.** Data pages are flushed before the commit record is written, and the
record is flushed after it. `Durability.SingleFlush` leaves out the first flush, and
opening the file then looks at the pages of the newest commit.

**Alternatives.** redb writes both and flushes once by default. Recovery then has
to verify the checksum of every page the newest commit can reach, and fall back if
one is missing (redb `docs/design.md`, `src/db.rs` `do_repair`). Its documentation
adds that someone who controls the data and the moment of a crash could make a
partial commit look complete, because the checksum is not a cryptographic one.

**Why.** Two flushes are what LMDB and bbolt do by default, the correctness argument
is short, and it does not depend on the quality of a checksum. That makes them the
default here. But flushing is most of what a small commit takes, and a program that
makes many of them may prefer one flush.

The free-space log names every page a commit wrote. So opening reads just those, 1 MiB
at the most, and not everything the commit can reach. To tell a page from what an
earlier write left in its place, it carries the number of its commit and of the session;
a checksum alone would take an old page for a good one. What it costs is trust in the
checksum, as in redb, and one thing more: if a page of the newest commit is damaged
later on, that looks like a commit that was not finished, and it is taken back instead
of being reported.

## 3. Both meta slots stay whole

**Decision.** A page is reused only when neither of the last two durable commits
refers to it.

**Alternatives.** bbolt and redb let the next writer reuse what the previous commit
freed (bbolt `internal/freelist/shared.go`, redb `CHANGELOG.md` 4.2.0). That is
enough to survive a power loss, since the newest record is never overwritten.

**Why.** LMDB waits one commit longer (`mdb.c` `mdb_find_oldest`), and the reason is
worth a few pages of space: without it, the older slot describes a damaged snapshot
most of the time and is no help when the newest record itself goes bad.

## 4. Node layout

**Decision.** Slots of eight bytes that hold the cell's offset, the length of the
key and the first four bytes of the key; and the bytes common to all keys of a node
stored once.

**Alternatives.** The classic layout has slots of two bytes that only point to the
cells. It fits a few more entries and is simpler to edit.

**Evidence.** Time to find one of the keys of a random 4 KiB page, out of 65,536
pages (256 MiB) for the first two rows and 49,152 for the last, so that few of them
are in the processor's caches; values of 24 bytes; Intel Core Ultra 5 125U.

| Keys | 2-byte slots | 8-byte slots | 8-byte slots, shared prefix |
|---|---:|---:|---:|
| 16 random bytes | 1527 ns, 88 entries | 763 ns, 81 entries | the same: nothing shared |
| `user:000000000042` | 947 ns, 86 entries | 1087 ns, 79 entries | 603 ns, 107 entries |
| 8-byte counters | 1430 ns, 107 entries | 1378 ns, 96 entries | 936 ns, 113 entries |

**Why.** The first bytes of a key decide most comparisons, and next to the offsets
they are already in the cache. That fails when all keys of a page start alike, which
is common: ids, paths, compound keys. Storing the shared bytes once fixes it and more
than pays for the larger slots.

The cost is a key that has to be put together before it can be returned from a scan
when its page has a prefix, and care when nodes are joined: cells can grow when their
new neighbours share less.

## 5. References that carry checksum bits

**Decision.** A page reference is 40 bits of page number and 24 bits of the page's
checksum.

**Alternatives.** bbolt has checksums on its meta pages only (`internal/common/page.go`), and
LMDB has them on data pages only if the application supplies a function for it (`lmdb.h`
`mdb_env_set_checksum`). A checksum inside each page finds damaged pages but not lost writes,
which leave an older page that is valid. redb and WiredTiger keep the whole checksum of a child
next to the reference to it (redb `docs/design.md`, WiredTiger `arch-block.html`), which takes
room from the keys: 16 bytes for each child in redb.

**Why.** Page numbers do not need 64 bits. Using the spare ones makes a stale page
detectable with a probability of all but one in 16 million, at no cost in space. The
page number also seeds the checksum, so that a page in the wrong place fails by itself.

## 6. Mappings owned by transactions

**Decision.** Each transaction reads through a mapping it owns for as long as it runs.
Mappings are kept and handed on.

**Alternatives.** LMDB and libmdbx reserve a large range of addresses once and map the
file into it as it grows, so one mapping serves everyone. Blood's standard library maps
only what the file holds and offers no slices over memory it did not map itself (see
[blood.md](blood.md)), so this would need foreign code. bbolt replaces its one mapping
when the file outgrows it, which has to wait for all readers and makes new ones wait as
well (`db.go` `mmap`). A page cache in the process, as in redb, copies every page once
more.

**Why.** Ownership gives zero-copy reads that the compiler can check, a growing file
never makes anyone wait, and no foreign code is needed. The cost is page tables: a reader
that has touched the whole of a 1 GiB database holds 2 MiB of them, and idle mappings are
limited to 64.

## 7. A log for free space

**Decision.** Commits append the pages they took and retired to a log whose end lives in
the meta slot, and which restarts from a full list when it has grown long enough.

**Alternatives.** bbolt writes the complete list of free pages with every commit, or none
and scans the whole database when opening it (`tx.go`, `db.go`). LMDB keeps the list in a
B-tree of its own, which the commit changes while it is allocating from it. redb rebuilds
it after a crash by walking all trees (`src/db.rs`).

**Why.** A small commit writes no extra page, opening takes time that depends on the log
and not on the database, and there is no point at which the allocator has to allocate
while describing itself: the log's pages are taken first and then listed like all others.
Replaying the entries against each other also finds double frees and double allocations.

## 8. Page numbers at commit time

**Decision.** Changed nodes live in frames in memory and get a page number when they are
written.

**Alternatives.** Allocating when a page is first changed is simpler to picture, but needs
a lookup from page number to buffer on every step down the tree, and spreads pages over the
file in the order they happened to be touched.

**Why.** A frame reference leads straight to its buffer, temporary nodes cost the allocator
nothing, and leaves that follow each other in key order follow each other in the file.

## 9. One writer, one process

**Decision.** One write transaction at a time, any number of readers, and one process with
the file open.

**Alternatives.** Concurrent writers need conflict detection, retries in every application
and a far larger proof. Several processes need shared memory for the list of readers, and a
way to notice readers that died: LMDB's documentation warns about stale reader slots
(`lmdb.h`).

**Why.** With a single writer a transaction never fails because of another one. Applications
that embed a database nearly always have one process. Both can be lifted later without
changing the format.

## 10. No foreign code

**Decision.** The engine uses `std.sys.Fs` and nothing below it: no C, no foreign function
declarations, no `unsafe`.

**Alternatives.** Foreign calls would allow a shared mapping over reserved addresses and
`pwritev`, at the price of a permission that every application using the engine has to
grant.

**Why.** Memory safety then rests on the compiler alone. Tests can replace the file system
underneath the whole engine, which is how crashes and failing disks can be tested. And it is fast
enough; see [the benchmarks](../benchmarks/README.md).

## 11. Opening a database writes to it

**Decision.** Opening writes the newest commit record once more, with the same bytes, and flushes it.
If its commit was made with a single flush, the pages that were flushed along with it are written as well.

**Alternatives.** The file could be trusted as it is. But when a flush fails, Linux counts the pages it
could not write as written ([PostgreSQL's notes](https://wiki.postgresql.org/wiki/Fsync_Errors), and
[Rebello et al., USENIX ATC 2020](https://www.usenix.org/conference/atc20/presentation/rebello) for ext4,
XFS and Btrfs). A program that is started again may then find a commit that is not on the disk, and a
flush that succeeds without writing it. LMDB puts the old record back when it cannot write the new one
(`mdb.c` `mdb_env_write_meta`), which does not help when the program is stopped in between. redb marks the
file as being in use whenever it opens one, and flushes that (`begin_writable`).

**Why.** The first version trusted the file, and a test that went on after a failed flush lost whole
databases: the next commit overwrote the only record that had reached the disk, and then the power
failed. Now the rule is simple: what a newly opened database shows is on the disk. It costs one flush
for every opening: about 0.25 ms on the SSD used for the benchmarks, and up to 1 ms if the file was closed
a moment ago, because closing cuts it to size and its new length then goes to the disk as well.

## 12. A C interface of numbers and copies

**Decision.** C programs get numbers that the library looks up, and never an address. Keys and values are
copied into their buffers. Every function answers a status, and the one for success is 1.

**Alternatives.**

- Pointers into the mapped file, as LMDB returns them (`lmdb.h` `mdb_get`). They cost nothing, and are good until
  the transaction ends or changes something.
- Lending a slice to a function of the program while it runs. That costs no copy either. But the transaction is
  in use meanwhile, so the program could not look something else up for an entry it is being shown. And
  functions that are called back are the hardest part of using C from another language.
- A range that stays where it is between two calls, like the engine's. It borrows from its transaction, and what
  borrows cannot be kept for the next call (see [blood.md](blood.md)). So C's ranges remember the keys they are
  between, and each step is a search.
- 0 for success, as usual in C. But a call that breaks off, because a pointer is NULL or memory runs out, answers
  0 in Blood, and nothing can be done about that. A commit that never happened would look like one that did.

**Why.** The engine hands out slices of the file because the compiler sees to it that nobody keeps them too long.
In C nobody does, and the price of a mistake would be a value that silently turns into another one. A copy stays
what it is, and a number that leads nowhere is noticed. What remains to the program is to give the right sizes
for its own buffers. This costs time, up to half as much again for a lookup and far more for a scan
([c.md](c.md#good-to-know)). But integrity comes first here, and the interface needs no unsafe code this way.
