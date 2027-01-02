# Benchmarks

```sh
benchmarks/run.sh                            # a million entries, 500 commits, 3 rounds, all engines
benchmarks/run.sh 1000000 500 4              # the same with 4 rounds, as for the results below
benchmarks/run.sh 200000 200 1 bloodykv redb # smaller, and only two engines
```

What each round measured is in `bench-out/results.jsonl` afterwards.

This needs Blood, Clang, Rust and Python 3. `BENCH_DIR` chooses where the databases go; put them on
the disk you want to measure.

- [What is measured](#what-is-measured)
- [Results](#results)
- [Reading them](#reading-them)
- [What is missing](#what-is-missing)

## What is measured

One program runs BloodyKV ([`bloodykv/`](bloodykv/main.blood)), one the key-value store that comes with
Blood ([`kv/`](kv/main.blood)), and one the other engines ([`rivals/`](rivals/src/main.rs)). All of them
make the same calls in the same order, with the same keys and values:

- 16-byte keys, either counting up or looking random; values of 100 bytes.
- A table filled in order and one filled in random order, each in a single transaction.
- Random lookups on one to eight threads, each thread in one read transaction.
- A scan of the whole table, and ranges of ten entries from random keys.
- Updates of random entries, one or a hundred to a commit, every commit durable when it returns.
- The same with one update to a commit, from eight threads at once.
- Removal of half of the entries in random order, in a single transaction.

What is meant to be equal:

| | |
|---|---|
| Durability | Every commit survives a power loss. That takes two flushes in BloodyKV and LMDB and one in redb (its default, which checks more when it recovers), in SQLite (`journal_mode=WAL`, `synchronous=FULL`), in SurrealKV (`Durability::Immediate`; by default it does not wait for the disk) and in kv (`Durability.Ordered`, which is `fdatasync`; its default is `fsync`, which takes as long here). The rows that say so use BloodyKV's `Durability.SingleFlush`, which takes one. |
| Arithmetic | Blood checks for overflow in optimized builds, so the Rust code does as well. |
| Caches | All databases fit in memory and are warm. SQLite maps its file (`mmap_size`) as BloodyKV and LMDB do, and kv its files (`open_mapped`): through the cache it comes with, its lookups take four times as long. SurrealKV may cache 1 GiB, like redb by default; the 32 MiB it comes with are less than the data, and make its lookups five times slower. |
| Order | The engines take turns, round after round, and every other round goes the other way. Before each run, the disk gets time to finish what the last one left. That is not always enough: this disk has times, often longer than a minute, in which every flush takes five times as long, and whoever runs then is not to blame. So of all rounds the fastest counts, for each line of the table by itself. |

What is not: LMDB and SQLite are C, and called through Rust (`heed` 0.22.1, `rusqlite` 0.44.0), which
costs them next to nothing. SQLite parses nothing during the measurements, but a prepared statement
does more than a function call. redb and SurrealKV read through caches of their own, where the others
read the mapped file.

SurrealKV and kv are log-structured merge trees, and the only ones here that are not B-trees. A commit goes to
a log and into memory, and is sorted into files later. Neither has tables, so a key begins with one more byte
that says which table it is from.

SurrealKV does the sorting on threads in the background. Work they have left when a measurement ends is not in
its time, but may slow down the next one; "written in all" has everything. It writes its log into space
that it has filled beforehand (`with_wal_preallocation`), which is not its default, but makes its durable
commits about one and a half times as fast.

kv is the package [`kv`](https://github.com/anomalyco/blood/tree/dev/pkg/kv) in the repository of Blood. It is
written in Blood like BloodyKV, and built by the same compiler. Its program does a few things in its own way:

- Every transaction is one `WriteBatch`, which is there completely or not at all. `with_tx`, which can also read
  what it has written, takes a million entries as well, but about twice as long.
- After the loads and the removal it calls `flush`, as a part of them. kv has no threads in the background: the
  first commit that finds more than 16 MiB in memory puts them into a file before it does anything else. That
  would be the first of the small updates, which takes 0.4 seconds then. `flush` also makes the entries
  durable, so their log does not have to be.
- Several threads look keys up with scans. `get` wants the database for itself, but scans share it. Between a key
  and the same key with a zero behind it there is room for nothing else, and scanning that takes about as long as
  a `get`. Nobody can write during either of them, so they need no snapshot.
- Where several threads commit, there is a lock around the database.

[`bloodykv/small.blood`](bloodykv/small.blood) measures single operations without the disk. It is for
working on the engine, not for comparing it.

## Results

2027-01-02, on a laptop on mains power: Intel Core Ultra 5 125U, 30 GiB of memory, NVMe SSD with ext4, Linux
7.0.0, Blood 0.0.30 with Clang 21.1.8. redb 5.0.1, LMDB 0.9.70 (the development version that `heed` brings),
SQLite 3.55.0, SurrealKV 1.4.0, kv at commit `9048f212` of Blood's branch `dev`. One million entries, 500 commits,
the fastest of four rounds. Each engine was started only while nothing else kept the machine busy.

| ns per operation | bloodykv | lmdb | redb | sqlite | surrealkv | kv |
|---|---:|---:|---:|---:|---:|---:|
| insert sequential, one transaction | 237 | 293 | 790 | 751 | 1,484 | 511 |
| insert random, one transaction | 614 | 1,017 | 1,942 | 2,663 | 4,224 | 756 |
| read random, 1 thread | 424 | 666 | 928 | 1,115 | 1,855 | 371 |
| read random, 2 threads | 221 | 335 | 551 | 562 | 981 | 175 |
| read random, 4 threads | 111 | 170 | 324 | 307 | 697 | 91 |
| read random, 8 threads | 58 | 91 | 188 | 171 | 629 | 50 |
| scan everything in order | 31 | 24 | 60 | 99 | 180 | 9 |
| range of 10 from a random key | 982 | 932 | 1,637 | 2,301 | 3,789 | 1,414 |
| update 1 per durable commit | 452 µs | 401 µs | 275 µs | 274 µs | 285 µs | 379 µs |
| update 1 per durable commit, single flush | 250 µs | - | - | - | - | - |
| update 100 per durable commit | 20,768 | 14,071 | 14,830 | 14,332 | 17,743 | 4,369 |
| update 100 per durable commit, single flush | 15,999 | - | - | - | - | - |
| update 1 per durable commit, 8 threads | 456 µs | 448 µs | 283 µs | 404 µs | 50 µs | 376 µs |
| update 1 per durable commit, 8 threads, single flush | 247 µs | - | - | - | - | - |
| remove half, one transaction | 969 | 1,300 | 2,915 | 3,873 | 3,157 | 444 |
| reopen | 1,034 µs | 210 µs | 323 µs | 185 µs | 2,082 µs | 1,778 µs |

| µs per commit, p50 / p95 / p99 | bloodykv | lmdb | redb | sqlite | surrealkv | kv |
|---|---:|---:|---:|---:|---:|---:|
| update 1 per durable commit | 412 / 540 / 1,167 | 394 / 448 / 501 | 239 / 427 / 745 | 218 / 439 / 587 | 226 / 295 / 384 | 373 / 435 / 538 |
| update 1 per durable commit, single flush | 234 / 344 / 465 | - | - | - | - | - |
| update 100 per durable commit | 1,685 / 3,680 / 5,930 | 1,321 / 1,733 / 2,607 | 1,329 / 2,078 / 3,387 | 953 / 5,691 / 7,256 | 946 / 1,542 / 2,076 | 430 / 496 / 580 |
| update 100 per durable commit, single flush | 1,442 / 2,637 / 3,563 | - | - | - | - | - |

| bytes written per operation | bloodykv | lmdb | redb | sqlite | surrealkv | kv |
|---|---:|---:|---:|---:|---:|---:|
| insert random, one transaction | 184 | 189 | 179 | 1,343 | 412 | 253 |
| update 1 per durable commit | 24,625 | 24,696 | 33,088 | 4,120 | 67,333 | 166 |
| update 1 per durable commit, single flush | 24,625 | - | - | - | - | - |
| update 100 per durable commit | 7,702 | 8,074 | 8,215 | 8,059 | 132 | 127 |
| update 100 per durable commit, single flush | 7,702 | - | - | - | - | - |

| at the end, MiB | bloodykv | lmdb | redb | sqlite | surrealkv | kv |
|---|---:|---:|---:|---:|---:|---:|
| files | 428 | 487 | 544 | 269 | 185 | 248 |
| written in all | 670 | 746 | 688 | 3,013 | 1,042 | 505 |

## Reading them

Numbers that are not in the tables were measured on the same day, with variations of the same programs.

- **Lookups** are where the node layout pays off: most steps of a search stay within a few neighbouring
  cache lines. They scale with the threads because readers share nothing they write to. Only kv is faster, and
  needs an eighth less time with one thread and a seventh less with eight. A table in memory tells it
  which block a key is in, where a B-tree goes down page by page. That is less work: among 2,000 entries, which the
  caches of the CPU have room for, a lookup takes 72 ns in kv and 184 ns in BloodyKV. SurrealKV has to look in
  memory and in several files for the newest version of a key. It takes more than four times as long as BloodyKV,
  and eleven times with eight threads.
- **kv is read at its best moment**, right after the loads, when each table is one sorted file and nothing is in
  memory. That ends with the first commit. With the 25,500 updates of one thread in memory, lookups of one
  thread take 1.3 times as long, those of eight threads almost ten times, because they are scans, and scanning
  everything takes nine times as long. BloodyKV looks keys up as fast after the updates as before, and scans about a
  tenth slower. kv also merges files as soon as there are four, as a part of the commit that brings the fourth.
  Here are only three, so none of its times has that in it.
- **Large transactions** change pages in memory and give them their place only at the end. redb and LMDB
  write about as many bytes, so the difference lies in the work before that. SurrealKV and kv write everything at
  least twice, to their log and to their files. kv takes a quarter longer than BloodyKV with random keys, and twice as
  long with keys in order. Removing takes it less than half as long: it notes that a key is gone, and does
  not look for it.
- **Scans** take a third more time than LMDB's, which has less to do for each entry: it returns keys as
  they are in the page, where BloodyKV has to put the shared prefix back in front. kv takes less than a third
  of BloodyKV's time. It goes through a block in one loop, which calls a function of the program for each
  entry, where the others are asked for one entry after the other. Ranges of ten take it 1.4 times as long as
  BloodyKV: a scan that may stop early always merges memory and files, even if one file has it all, and copies
  every entry.
- **A single update for each commit** is a contest in flushing. BloodyKV and LMDB flush twice. The others flush
  once, and so does BloodyKV if asked to, which saves almost half of the time. The single flush of kv takes nearly
  as long as two: its log grows with every commit, and the file system has to write down the new size as well. An
  append takes 0.37 ms on this disk, and 0.19 ms if the space has been filled before, as in SurrealKV's log.
- **A hundred updates to a commit** make flushing matter less. kv is more than three times as fast as any other
  engine. It appends 127 bytes to its log for an update, where a B-tree writes two pages. SurrealKV appends
  as little, and takes longer all the same. Why, was not looked into.
- **Durable commits** vary more from one run to the next than lookups, loads and scans do. Earlier on the same
  day, BloodyKV took 409 µs for a single update and 16,404 ns for each of a hundred. Here it is 452 µs and
  20,768 ns. Differences of that size mean nothing.
- **Updates from eight threads** get no faster than those from one where there is one writer at a time, as in
  all engines but SurrealKV. That takes commits from all threads, writes them to its log together and flushes
  once for several of them, which makes it five times as fast as the next engine here. kv can flush once for
  several batches (`write_group`), but leaves it to the program to gather them. With a queue that did, eight
  threads took 90 µs for a commit. This is not in the table, because programs could do the same with every
  engine: put the updates of several threads into one transaction.
- **Opening** reads the free-space log, and then
  [writes and flushes the newest record](../docs/decisions.md#11-opening-a-database-writes-to-it) to be sure
  that it is on the disk. LMDB only reads its two meta pages. redb was closed properly here; after a crash it
  has more to do. SurrealKV reads its log and the list of its files. So does kv, and it checks the index and the
  filter of each file. Its log is empty after the last `flush`. With the updates and the removal still in it,
  opening takes 0.2 seconds. All databases were closed just before, which makes the flush slower than it would be
  later.
- **File size** is that after removing half of one table. B-trees that write changed pages to new places
  need room for the copies. SQLite puts them back where they were, after writing them to its log. The files of
  SurrealKV and kv are written once, in order and without gaps, and sorted into new ones later. Those of kv
  still have everything that was removed.
- **Bytes written per operation** say little about SurrealKV, whose threads go on with earlier work in the
  meantime, and about the updates of kv, which are only in its log until the next `flush`. What an engine wrote
  from the beginning to the end is the fairer number. BloodyKV's has no commits with a single flush in it, which
  it does on top of what the others do.

## What is missing

- Databases larger than memory, and cold caches. Nothing here says how any of these engines behaves
  when most lookups have to go to the disk.
- Values other than 100 bytes, and keys other than 16.
- Mixed loads, where readers and a writer compete.
- Memory. The peak that the system reports counts every mapping of the file by itself, so it says
  nothing about an engine that maps the file once for each reader.
- Databases that have been written to for long. Merge trees then have files to merge, and B-trees gaps to fill.
- RocksDB, libmdbx and bbolt.
- Other machines. This is a laptop with a desktop session running; its clock speed depends on the
  temperature, and a few percent either way mean nothing.
