# Testing

```sh
blood test                                   # everything, less than half a minute
blood test -k "power loss" --seeds 200       # one group of tests, with more histories
blood test --release                         # the optimized build
python3 tests/mutants.py                     # do the tests notice a broken engine?
python3 tests/format.py                      # does a reader that shares no code agree with the engine?
python3 tests/kill.py                        # does a database survive programs that are killed?
python3 tests/c.py                           # does the C interface do what it says, whatever a program does?
python3 tests/golden.py                      # can databases of earlier releases still be used?
```

Tests whose name ends in random histories take a seed. By default they run with seeds 0 to 7; a
failure prints the seed, and the same seed always does the same thing.

## What is tested, and how

**Pages, runs, the allocator, the log** (`src/**/*_tests.blood`). Each is compared with a plain
model over random operations. Every byte of a page is corrupted in turn to show that the layout
check reports damage instead of trapping.

**The tree** (`src/btree/tree_tests.blood`). Random inserts, updates and removals with four kinds
of keys (short, with shared prefixes, close to the size limit, arbitrary bytes) against a sorted
list. After each round the whole tree is walked and every [invariant](../ARCHITECTURE.md#invariants)
checked, in memory and after committing it to a file.

**The API** (`tests/database_tests.blood`, `tests/savepoint_tests.blood`). On the in-memory file
system and on the host's, because mappings behave differently on the two.

**Threads** (`tests/concurrency_tests.blood`). Readers on four threads add up the accounts of a bank
while a writer moves money between them. Every sum must be right, and no reader may see time go
backwards.

**Power loss** (`tests/crash_tests.blood`). See below.

**Failing disks** (`tests/fault_tests.blood`). Every write, resize and flush of a random history
fails once, in a run of its own, with an I/O error and with a full disk. The error must tell the
truth: whether the transaction is stored, whether the handle can go on, and what a reopened
database holds. If a change fails half way, every call with its transaction has to fail with the same error, and
the next transaction has to work.

**Reusing pages** (`tests/reuse_tests.blood`). The test notes every page of every snapshot by walking its
trees. During a random history with readers, savepoints and transactions that are given up, it looks at each
write, which must not touch a page of the newest snapshot, of those the two commit records describe, or of
one that is being read.

**Single-flush commits** (`tests/single_flush_tests.blood`). They take part in all random histories. Some
tests count flushes, and two put back, page by page, what a lost session or a transaction that was given up
had written to the same places under the same commit number.

**Dropped blocks** (`tests/dropped_tests.blood`). A block of a deferred commit's data goes back to what the
disk has, as if the system had dropped it. Reading it must fail.

**Killed programs** (`tests/kill.py`). A program commits without a pause to a file on a real file system,
and is killed after a fraction of a second, a hundred times a second for twenty seconds. Each time the file
has to verify, be no older than the last commit the program spoke of, and hold what that commit wrote.

**Failed flushes** (`tests/crash_tests.blood`). Linux goes on showing what it could not write, and never
writes it. So each disk operation of a short history fails once, the database is opened again as by a
program that was started again, commits some more, and then loses power anywhere after the new start.
What it showed when it was opened has to be there.

**Damaged files** (`tests/corruption_tests.blood`). Bits flipped all over a file, pages replaced by
what they held one commit earlier, as after a lost write, and files cut short. Each must be
reported, with the right page, or be in a place that means nothing. Damage in one table must not
keep another from being read.

**The file format** (`tests/format.py`). A reader in Python, written from [FORMAT.md](../FORMAT.md) alone.
The engine writes databases with random histories (`tools/samples`). The reader checks everything the
specification says about each, and has to find the same entries. Then pages of a single-flush commit are
damaged, and both have to go back to the same older commit.

**Databases of earlier releases** (`tests/golden.py`). Each [release](releases.md) leaves a few databases in
`tests/golden/`, with a list of what they hold. Together they have pages of every size in use, long values, a
free-space log of its own pages and a commit with a single flush. The engine has to find every entry in them,
and to be able to go on writing.

**The protocol** (`tests/protocol_tests.blood`). A model of the commit protocol and of the rule for
reusing pages, with a reader, commits with two flushes, with one and with none, deferred commits made
durable later, transactions given up half way, and a crash at any point with every subset of unflushed
writes. It is small enough to go through all of the 1,083,466 states it can reach. In a second run with
1,911,757 states, a flush fails or the program is stopped, and starts again on a system that kept running.
Fifteen ways of getting the protocol wrong are checked to be caught.

**The C interface** (`bindings/c/test.c`). A C program calls every function, with the static and with the
shared library. Ranges are compared with a sorted list, from both ends, for random bounds and prefixes, and also
in a table with several levels. The program also makes the mistakes that programs in C make: it uses handles that
are closed, made up or of another kind, ends transactions twice while other threads work, closes databases that
are in use, passes NULL and buffers that are too small or overlap, and uses one transaction on several threads. It
opens as many transactions as there can be. On Linux it also lets the disk be full, lets flushes fail, and refuses
each piece of memory that an insert, a commit or a rollback asks for. Every time the answer has to be the right
one, and what was open before has to go on working. At the end comes a storm: a million calls on four threads, in
any order and with handles that may be good or not, after which every file has to be free again. The example in
[c.md](c.md) is compiled, and has to print what it says there.

**Platforms and sanitizers.** CI runs the test suite, the reader in Python, the databases of earlier releases,
the killed programs and the C program on Linux on x86-64 and arm64 and on macOS on arm64. On Linux on x86-64 it
also tries more histories and the broken engines below, and runs the suite under the address and undefined
behavior sanitizers, the tests with threads under the thread sanitizer, and the C program under all three. The
address sanitizer also finds memory that is not freed once everything is closed.

## Power loss

`tests/crash_disk_tests.blood` puts a layer between the engine and the file system that records
every write, resize and flush, in order. From that record it can put together any file a power loss
could have left behind:

- what came before the last flush is there;
- of what came after it, each sector of 512 bytes, or in half of the files each block of 4096, may be
  there or not, independently of all others;
- the same goes for changes to the length of the file.

The test runs a random history of transactions, and then, after every recorded operation, makes
several such files: one that lost everything it could, one that lost nothing, and two that lost a
random part. Each must

1. open;
2. pass `Database.verify`, which reads every page;
3. hold exactly one of the states the history went through, compared entry by entry;
4. not be older than the last commit that was promised to be durable;
5. go on: three more transactions, then verify and compare again.

Some of the files are crashed a second time while recovering from the first. A third of them lose
the newest commit record as well, as a failing medium might, and must then open at the commit
before it.

There are five kinds of histories, with pages of 4, 8 and 16 KiB. In all of them the database is closed
and opened again now and then, deferred commits are made durable later, and transactions are given up after
they have written something. Short ones are crashed after every single operation. Long ones, in which the free-space log outgrows
the meta slot and restarts from a checkpoint, are sampled.

## Do the tests notice?

A test that cannot fail proves nothing. `tests/mutants.py` breaks the engine on purpose, one rule at
a time, in a copy of the repository, and runs the tests that should object:

| Broken rule | Noticed by |
|---|---|
| No flush before the commit record | power loss |
| No flush after it | power loss |
| The commit record's checksum is not checked | power loss |
| Pages reused one commit too early | power loss, when the newest record is lost too |
| Pages reused while a reader needs them | the isolation test |
| Pages of deferred commits reused while a reader needs them | the same test for deferred commits |
| Pages on disk taken for pages only deferred commits had | power loss |
| The newest commit not written again when the database opens | power loss after a new start |
| Only its record written again, and not the pages flushed along with it | the same test |
| A commit taken back, and its record left there | the test with what a lost session left |
| Single-flush commits believed without looking at their pages | power loss |
| Pages of lost sessions taken for new ones | the test with what a lost session left |
| A single flush although a place was written twice | the test that does so |
| A single flush however much was written | the test that counts flushes of large commits |
| A sync forgets that a transaction was given up after writing | the test that puts back its pages |
| Large pages of deferred commits checked only once, or not at all | the dropped blocks |
| Pages expected that were cut off the end of the file | the allocator tests |
| The file cut shorter than the older record says | power loss, when the newest record is lost too |
| The checksum bits of references ignored | the lost write test |
| Page checksums ignored | the flipped bit test |
| Cells moved between nodes without checking that they fit | the tree tests |
| A half changed transaction used on | the tests with a change that fails half way |
| C: handles of ended transactions accepted | the C program |
| C: ended handles taken for ones in use | the C program |
| C: transactions in use taken for ended ones | the C program |
| C: a database closed under its write transaction | the C program |
| C: a thread left waiting for itself | the C program |
| C: calls with one database refusing each other | the C program |
| C: places of transactions used only once | the C program |
| C: values cut to the size of a buffer | the C program |
| C: a range that goes past what did not fit | the C program |
| C: a failed flush told like any other failure | the C program |

Three of these got past the first version of the tests. No commit record in the crash tests was
longer than a sector, so none was ever torn. None was ever lost after it had been flushed. And the
test for readers of deferred commits ran on the in-memory file system, where a mapping is a copy that
cannot change.

One rule was missing from the engine itself. Every test stopped at a failed flush, and none went on with
what it had left behind. The first that did lost databases
([decision 11](decisions.md#11-opening-a-database-writes-to-it)).

And one mistake was found by reading the code: after a single-flush commit, pages that had come and gone
at the end of the file were missed, and the commit was taken back, even by closing the database and opening
it again. Random histories hardly ever get there. So the allocator's test now checks for each of its commits
which pages would be expected, with garbage in all others, and finds this mistake within a few runs.

Two more came out of a review of this code. Neither the model nor the histories had a step that makes
deferred commits durable without a new one, which let pages of a transaction that was given up pass for
those of the next. And no test had looked at what a handle reads while the system drops blocks it could not
write. The model, the histories and the tests for reused pages and dropped blocks have been extended for
this.

## What is not covered

- Real power failures. The model is stricter than most disks, but it is a model. Pulling the plug on
  real hardware is part of what has to happen before anyone should call this ready for production.
- Files larger than memory, and runs of days instead of minutes.
- Windows, and macOS on Intel processors.
