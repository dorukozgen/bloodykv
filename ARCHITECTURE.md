# Architecture

BloodyKV is an embedded storage engine: a library that keeps ordered binary
keys and values in one file and changes them in transactions. This document
explains how it works and why it is safe. The bytes are specified in
[FORMAT.md](FORMAT.md), the reasons for the larger choices are in
[docs/decisions.md](docs/decisions.md), and how all of it is tested is in
[docs/testing.md](docs/testing.md).

When two goals conflict, the earlier one in this list wins: integrity of the
data, durability, predictable behavior, speed, memory use, a small API, code
that is easy to change, room to grow, portability.

- [The shape of it](#the-shape-of-it)
- [Pages and references](#pages-and-references)
- [The tree](#the-tree)
- [Snapshots](#snapshots)
- [The write transaction](#the-write-transaction)
- [Committing](#committing)
- [Free space](#free-space)
- [Opening a file](#opening-a-file)
- [Threads](#threads)
- [When things fail](#when-things-fail)
- [Invariants](#invariants)
- [What is not here](#what-is-not-here)

## The shape of it

```
   Database, ReadTx, WriteTx, Range      src/database   handles, catalog, commit, recovery
                  |
      changed pages, placement           src/tx         what a write transaction owns
                  |
        B+Tree: read, edit, check        src/btree      trees over any source of pages
                  |
   nodes, references, checksums          src/page       one page at a time, no I/O
                  |
    allocator and free-space log         src/space      which pages are in use
                  |
  meta slots, mapped pages, file         src/storage    the only code that touches the disk
                  |
              std.sys.Fs
```

Each layer uses only those below it, with one exception: the tree asks for its
pages through the `PageSource` trait, so the same code walks a snapshot, a
write transaction's unsaved changes, or a bare file during verification. The
trait is resolved at compile time and costs nothing at run time.

Everything in `src/page`, `src/space` and `src/btree` is computation on bytes.
It does no I/O and can be tested, and is, without a file.

The [C interface](docs/c.md) in `bindings/c` is a package of its own on top of this, and uses
nothing that is not open to every other program.

## Pages and references

The file is an array of pages. A committed page never changes: a transaction
that wants to change one writes a new version somewhere else and then a new
version of everything that refers to it, up to the root. That is copy-on-write,
and the rest of the design follows from it.

A reference to a page is its number together with 24 bits of its checksum. This
turns every pointer into a promise about its target. Disks sometimes lose a
write, or put it in the wrong place, and what is left behind is an older page
that is perfectly valid by itself. Following a reference to it fails, because
the older page has another checksum. Comparing those bits costs one comparison
and is done on every visit.

The full checksum is another matter: hashing 4 KiB takes about 400 ns, several
times as long as searching the page. A page is hashed, and its layout checked,
the first time it is read after the database was opened. A shared bitmap
remembers which pages passed. `Options { verify_reads: .Always }` hashes every
time instead. So do pages larger than 4 KiB and long values as long as their commit is
not on the disk; the reason is [below](#when-things-fail).

After the layout check, code that searches a page cannot leave its bounds,
whatever the file contains. A damaged file produces `Error.Corrupt` with the page
number and the kind of damage.

## The tree

A table is a B+Tree. Its nodes are slotted pages with two additions that
measurements asked for (see [decision 4](docs/decisions.md#4-node-layout)):

- The bytes that all keys of a node start with are stored once.
- Each slot carries the first four bytes of what remains of its key, as a
  number. Most steps of a binary search compare two integers that sit next to
  each other, instead of fetching a cell from elsewhere in the page.

A node splits when a cell does not fit even after rebuilding it. The halves are
about equally full, except at the edge of the tree that keys are being added to
in order, where the full node is left full. A node that falls below a quarter is
joined with a neighbour, or takes cells from it. If neither fits, it stays as it
is: keys brought together may share less and need more room than they did apart.
Such a node wastes some space and breaks nothing.

No cell takes more than a quarter of a page, so four always fit and a split
always works out. Longer values move to pages of their own, in one consecutive
run, so that they too can be returned as one slice.

The names of the tables and the roots of their trees are in one more tree, the
catalog. The meta slot refers to the root of the catalog, and through it to
everything else.

## Snapshots

Since committed pages do not change, the root of the catalog is all it takes to
name a complete and consistent state of the database. A read transaction copies
the newest root when it begins and looks at nothing else afterwards. It takes no
locks while reading, never waits for the writer and never makes it wait.

Reads go through a memory mapping of the file, and return slices of it without
copying. Each transaction owns the mapping it reads through. This is what makes
those slices safe: their lifetime is tied to the transaction by the compiler, so
a program that keeps one too long does not build. Mappings are expensive to make
and cheap to keep, so a transaction that ends leaves its mapping for the next.

A mapping made earlier has to show pages written later. On Linux it does,
because the mapping is the page cache. POSIX does not promise that for private
mappings, and the in-memory file systems used in tests answer with a copy.
There, a transaction gets a mapping at least as new as its snapshot.

## The write transaction

There is one write transaction at a time. It keeps the nodes it changes in
memory. References to those carry a frame number instead of a page number, which
makes the question "is this page mine to change?" a matter of looking at one
bit.

Page numbers are handed out only at the end, when the transaction knows which
nodes it is left with. Nodes that were made and dropped along the way never
reach the allocator, and leaves that are neighbours in key order become
neighbours in the file.

A transaction that changes more than `max_dirty_bytes` writes its nodes to the
file ahead of its commit and goes on. That is safe at any moment, since nothing
committed refers to those places. Savepoints use the same step: once everything
is in the file, a savepoint is a list of roots.

The transaction is a linear value. Code that neither commits nor rolls it back,
on any path including the failing ones, is refused by the compiler.

## Committing

```
1  write the new pages
2  flush                      nothing below may overtake anything above
3  write the older meta slot  the commit record: roots, counts, free-space log
4  flush                      durable from here on
5  publish                    transactions that begin now see it
```

**Why a crash cannot hurt.** Take a crash at any moment and call the newest
complete commit record on the disk R.

- Before step 3 reaches the disk, R is the previous commit. Steps 1 and 2 only
  wrote to pages that R does not refer to (see below), so its snapshot is whole.
- During step 3 the slot being written may be torn. Its checksum then fails and R
  is the previous commit, in the other slot, which nobody touched.
- Once step 3 has reached the disk, R is the new commit. Everything it refers to
  was flushed in step 2, before the record was even written.

So the file always opens at a state some transaction committed, and never at one
older than the last commit that returned. No log has to be replayed and no page
repaired: recovery is choosing a slot.

This relies on two things about the system below, and no others: a flush that
succeeds has made earlier writes durable, and a write changes only the bytes it
was asked to. Writes may be torn at any byte, reordered between flushes, or lost
when a flush fails.

**Deferred commits** stop after step 1 and publish. They are atomic and isolated
like any other; a crash takes the database back to the last durable commit.

**Single-flush commits** leave out step 2, which saves about half the time of a small
commit. Their record can reach the disk before their pages do, so it says from which
commit on the pages were not flushed ahead of it. Whoever opens the file looks at
those pages first. The free-space log lists what each of these commits took, and each
page carries a stamp: the number of its commit, and that of the session, which goes up
whenever a database is opened and written to. If a page is missing, torn, or left over
from another commit or session, opening goes back to the other record. That one is
whole, and nobody was promised the newer one, because its flush had not returned.

Such a check is only as good as the stamps: no place may be written twice with the
same one. The numbers of commits repeat after a crash, which the number of the session
tells apart once it is on the disk itself, and when a transaction is given up after it
wrote pages. So some commits flush twice even if they were asked not to:

- the first durable one of a session;
- one of a transaction that wrote ahead of its commit, or that has the number of one
  which was given up after writing. Making deferred commits durable takes no number, so
  it does not change that;
- one that starts the free-space log over, since that no longer says what it took;
- one that wrote more than 1 MiB, together with the deferred commits before it. Opening
  the file reads all of that.

What remains is more trust in the checksum. The other commits need it to tell a torn
record from a whole one, and these for their pages as well. XXH64 does that, unless
somebody chooses both the data and the moment of the crash.

## Free space

The allocator keeps a bitmap of free pages in memory and hands out the lowest
first. What makes copy-on-write delicate is deciding when a replaced page is free.

**The rule.** A page retired by commit T is part of every snapshot from the one
that wrote it up to T - 1, and of no other. It is free when no snapshot older than
T is needed any more. Needed are:

- every snapshot a read transaction is on;
- the snapshots in both meta slots.

With the older slot at commit P and the oldest reader at commit S, pages retired
by T are free when T <= P and T <= S.

Protecting both slots, rather than just the newest, costs one commit's worth of
pages. In return the previous commit is complete at every moment, even while the
next one is being written, so that losing the newest record to a failing medium
costs one commit and not the database.

A new reader always starts at the newest snapshot, which is never older than the
limit the writer worked out, so there is no race between the two.

**Deferred commits** get a shortcut. A page written by one and retired by another,
with no durable commit in between, is in no snapshot that either meta slot will ever
describe. Only a reader that began between the two can have it, and if there is
none, the page is free at once. Without this, a program that defers all its commits
would see its file grow until the next durable one.

**Making it durable.** The state of the allocator is a log: each commit appends
which pages it took and which it retired. The end of that log lives inside the
meta slot, so a small commit records its page traffic without writing a page for
it. A full tail moves into a page of its own, and now and then the log restarts
from a list of all free pages, which bounds its length. Reading it back checks
every entry against the state so far: a page freed twice, or taken while in use,
is reported as damage and not acted on.

Free pages at the end of the file are dropped from the page count, so a database
that shrank does not stay large. The file itself is cut when the database closes,
but never shorter than either meta slot says.

## Opening a file

Opening takes an exclusive lock, picks the newest valid slot and replays the
free-space log. After a single-flush commit it also reads the pages of that commit. The
work depends on the length of the log and not on the size of the database or on how it
was closed: there is no clean shutdown to miss.

What a file shows at that moment may exist in the system's memory and nowhere else.
Perhaps the program that made the last commit was stopped before its flush returned.
Perhaps the flush failed, and the system forgot which pages it had not written. To
trust such a commit would be dangerous: it can still vanish, and the next one
overwrites the only record that did reach the disk. So opening writes the record it
chose once more, with the same bytes, and the pages that were flushed along with it,
and flushes them. What a newly opened database shows is on the disk. If the other slot
turned out to hold nothing usable, it gets the same record, so that there are two again.

A file that a crash caught during its creation is recognized by its bytes, which
are the same for every new database, and is created again.

## Threads

Handles can be used from any thread. They share:

| What | Protected by |
|---|---|
| the file descriptor | nothing: every read and write names its own offset |
| the newest snapshot, the list of readers, idle mappings | a mutex, held for a few instructions when a transaction begins, ends or commits |
| the allocator and the page buffers | moved out of the shared state by the one write transaction, and moved back when it ends |
| the turn to write | a semaphore |
| the bitmap of checked pages | atomics; losing an update only means checking a page again |

No lock is held while reading, searching or writing pages.

## When things fail

An error says what the caller may do next:

| Error | The transaction | The handle |
|---|---|---|
| a mistake in the call, such as `KeyTooLarge` | goes on | as before |
| `Corrupt`, `DiskFull` or `Io` while changing something | can only be ended: everything else fails with the same error | as before |
| the same from a commit | rolled back | as before |
| `Io` on a flush | rolled back | reads only, until reopened |
| `CommitUnknown` | stored or not: reopening tells | reads only, until reopened |

A failed flush is final because the operating system may have dropped the pages it
could not write and will report success the next time. Trying again would turn a
reported failure into silent loss. Reopening does not trust the file either; see
[above](#opening-a-file).

Until then reads go on. But the system may drop what it could not write from its memory,
even before anyone hears of the failure, and show what the disk has instead. That only
concerns what deferred commits wrote, and it is noticed: reading it fails with `Corrupt`.
The system drops blocks of 4 KiB or more. If a page is no larger, its header goes with the
rest and no longer answers to the reference. Anything larger is checked in full each time,
until its commit is on the disk. What cannot be helped is a slice that was handed out
before: its bytes may change.

Closing a handle that has stopped writing fails with `Poisoned` if deferred commits are
lost with it.

## Invariants

Each of these is checked by the code named next to it, which the tests run after
every step of random histories, and which `Database.verify` runs on demand.

| | Invariant | Checked by |
|---|---|---|
| 1 | A page answers to every reference to it. | `page_is_intact` |
| 2 | Cells lie within their page, their sizes add up, and keys are in strict order. | `node_damage` |
| 3 | A child is exactly one level below its parent. | `check_level` |
| 4 | Every key below a branch cell is within the range the branch gives it. | `tree_census` |
| 5 | A table has as many entries and long values as its record says. | `tree_census` |
| 6 | Every page is in use exactly once, or known to be unreferenced, and never both. | `tx_verify` |
| 7 | The free-space log replays to the allocator's state. | `space_load` |
| 8 | No page that a needed snapshot can reach is ever written. | the reuse, allocator and crash tests |
| 9 | The file opens at a committed state no older than the last promised one. | the crash tests |
| 10 | What a newly opened database shows is on the disk. | the crash tests |

## What is not here

- **Several processes.** One process has the file open at a time. Sharing it would
  need the list of readers in shared memory and a way to clean up after readers
  that died.
- **A page cache.** The operating system has one. Mapping the file uses it directly.
- **A write-ahead log.** Copy-on-write does not need one for atomicity, and a
  second copy of every change would be written for it.
- **SQL, networking, replication, encryption, compression.** They can be built on
  top, or later. See [ROADMAP.md](ROADMAP.md).
