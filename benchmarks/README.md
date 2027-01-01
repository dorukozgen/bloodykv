# Benchmarks

```sh
benchmarks/run.sh                            # a million entries, 500 commits, 3 rounds, all engines
benchmarks/run.sh 1000000 500 5              # the same with 5 rounds, as for the results below
benchmarks/run.sh 200000 200 1 bloodykv redb # smaller, and only two engines
```

This needs Blood, Clang, Rust and Python 3. `BENCH_DIR` chooses where the databases go; put them on
the disk you want to measure.

- [What is measured](#what-is-measured)
- [Results](#results)
- [Reading them](#reading-them)
- [What is missing](#what-is-missing)

## What is measured

One program runs BloodyKV ([`bloodykv/`](bloodykv/main.blood)) and another the other engines
([`rivals/`](rivals/src/main.rs)). Both make the same calls in the same order, with the same keys
and values:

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
| Durability | Every commit survives a power loss. That takes two flushes in BloodyKV and LMDB and one in redb (its default, which checks more when it recovers), in SQLite (`journal_mode=WAL`, `synchronous=FULL`) and in SurrealKV (`Durability::Immediate`; by default it does not wait for the disk). The rows that say so use BloodyKV's `Durability.SingleFlush`, which takes one. |
| Arithmetic | Blood checks for overflow in optimized builds, so the Rust code does as well. |
| Caches | All databases fit in memory and are warm. SQLite maps its file (`mmap_size`) as BloodyKV and LMDB do. SurrealKV may cache 1 GiB, like redb by default; the 32 MiB it comes with are less than the data, and make its lookups five times slower. |
| Order | The engines take turns, round after round, and the table shows medians. Before each run, the disk gets time to finish what the last one left. |

What is not: LMDB and SQLite are C, and called through Rust (`heed` 0.22.1, `rusqlite` 0.44.0), which
costs them next to nothing. SQLite parses nothing during the measurements, but a prepared statement
does more than a function call. redb and SurrealKV read through caches of their own, where the others
read the mapped file.

SurrealKV is a log-structured merge tree, and the only one here that is not a B-tree. A commit goes to a log
and into memory, and threads in the background sort it into the files later. Work they have left when a
measurement ends is not in its time, but may slow down the next one; "written in all" has everything. It has
no tables, so a key begins with one more byte that says which table it is from. It writes its log into space
that it has filled beforehand (`with_wal_preallocation`), which is not its default, but makes its durable
commits about one and a half times as fast.

[`bloodykv/small.blood`](bloodykv/small.blood) measures single operations without the disk. It is for
working on the engine, not for comparing it.

## Results

2027-01-02, on a laptop: Intel Core Ultra 5 125U, 30 GiB of memory, NVMe SSD with ext4, Linux 7.0.0,
Blood 0.0.30 with Clang 21.1.8. redb 5.0.1, LMDB 0.9.70 (the development version that `heed` brings),
SQLite 3.55.0, SurrealKV 1.4.0. One million entries, 500 commits, the median of five rounds.

The laptop ran on its battery, where it is slower: the day before, plugged in, the first four engines needed
about half the time for most of this. Now and then the disk took several times as long for each flush, for as
long as an engine ran. The medians leave that out.

| ns per operation | bloodykv | lmdb | redb | sqlite | surrealkv |
|---|---:|---:|---:|---:|---:|
| insert sequential, one transaction | 478 | 639 | 1,184 | 1,208 | 2,802 |
| insert random, one transaction | 1,189 | 1,972 | 3,686 | 4,992 | 6,684 |
| read random, 1 thread | 763 | 1,252 | 1,762 | 2,176 | 3,892 |
| read random, 2 threads | 387 | 627 | 931 | 1,072 | 1,691 |
| read random, 4 threads | 217 | 309 | 503 | 598 | 920 |
| read random, 8 threads | 113 | 171 | 262 | 291 | 553 |
| scan everything in order | 63 | 46 | 73 | 213 | 265 |
| range of 10 from a random key | 1,637 | 1,804 | 2,004 | 4,260 | 6,027 |
| update 1 per durable commit | 732 µs | 634 µs | 506 µs | 481 µs | 361 µs |
| update 1 per durable commit, single flush | 350 µs | - | - | - | - |
| update 100 per durable commit | 41,588 | 33,981 | 29,039 | 31,309 | 24,978 |
| update 100 per durable commit, single flush | 36,424 | - | - | - | - |
| update 1 per durable commit, 8 threads | 597 µs | 707 µs | 503 µs | 774 µs | 79 µs |
| update 1 per durable commit, 8 threads, single flush | 356 µs | - | - | - | - |
| remove half, one transaction | 1,813 | 2,403 | 4,900 | 7,013 | 5,134 |
| reopen | 1,843 µs | 345 µs | 1,758 µs | 446 µs | 16,682 µs |

| µs per commit, p50 / p95 / p99 | bloodykv | lmdb | redb | sqlite | surrealkv |
|---|---:|---:|---:|---:|---:|
| update 1 per durable commit | 693 / 950 / 1,571 | 618 / 928 / 1,216 | 501 / 723 / 860 | 432 / 881 / 1,034 | 268 / 438 / 538 |
| update 1 per durable commit, single flush | 304 / 508 / 559 | - | - | - | - |
| update 100 per durable commit | 3,977 / 5,735 / 7,613 | 3,253 / 4,595 / 6,610 | 2,802 / 3,886 / 4,626 | 2,054 / 13,013 / 14,658 | 1,361 / 2,467 / 3,820 |
| update 100 per durable commit, single flush | 3,464 / 5,091 / 5,946 | - | - | - | - |

| bytes written per operation | bloodykv | lmdb | redb | sqlite | surrealkv |
|---|---:|---:|---:|---:|---:|
| insert random, one transaction | 184 | 189 | 179 | 1,343 | 412 |
| update 1 per durable commit | 24,625 | 24,696 | 33,088 | 4,120 | 67,333 |
| update 1 per durable commit, single flush | 24,625 | - | - | - | - |
| update 100 per durable commit | 7,702 | 8,074 | 8,215 | 8,059 | 132 |
| update 100 per durable commit, single flush | 7,702 | - | - | - | - |

| at the end, MiB | bloodykv | lmdb | redb | sqlite | surrealkv |
|---|---:|---:|---:|---:|---:|
| files | 428 | 487 | 544 | 269 | 185 |
| written in all | 670 | 746 | 688 | 3,013 | 1,042 |

## Reading them

- **Lookups** are where the node layout pays off: most steps of a search stay within a few neighbouring
  cache lines. They scale with the threads because readers share nothing they write to. SurrealKV has to look
  in memory and in several files for the newest version of a key, and takes five times as long.
- **Large transactions** change pages in memory and give them their place only at the end. redb and LMDB
  write about as many bytes, so the difference lies in the work before that. SurrealKV writes everything at
  least twice, to its log and to its files.
- **Scans** take a third more time than LMDB's, which has less to do for each entry: it returns keys as
  they are in the page, where BloodyKV has to put the shared prefix back in front.
- **A single update for each commit** is a contest in flushing. BloodyKV and LMDB flush twice. The others flush
  once, and so does BloodyKV if asked to, which saves half of the time. With a hundred updates to a commit
  flushing matters less. SurrealKV is the fastest there, since it only adds them to its log, while a B-tree
  writes a page or two for each of them.
- **Updates from eight threads** get no faster than those from one where there is one writer at a time, as in
  the first four engines. SurrealKV takes commits from all threads, writes them to its log together and flushes
  once for several of them. That makes it more than four times as fast as any other engine here.
- **Opening** reads the free-space log, and then
  [writes and flushes the newest record](../docs/decisions.md#11-opening-a-database-writes-to-it) to be sure
  that it is on the disk. LMDB only reads its two meta pages. redb was closed properly here; after a crash it
  has more to do. All databases were closed just before, which makes the flush slower than it would be later.
- **File size** is that after removing half of one table. B-trees that write changed pages to new places
  need room for the copies. SQLite puts them back where they were, after writing them to its log. The files of
  SurrealKV are written once, in order and without gaps, and sorted into new ones later.
- **Bytes written per operation** say little about SurrealKV, whose threads go on with earlier work in the
  meantime. What it wrote from the beginning to the end is the fairer number. BloodyKV's has no commits with a
  single flush in it, which it does on top of what the others do.

## What is missing

- Databases larger than memory, and cold caches. Nothing here says how any of these engines behaves
  when most lookups have to go to the disk.
- Values other than 100 bytes, and keys other than 16.
- Mixed loads, where readers and a writer compete.
- Memory. The peak that the system reports counts every mapping of the file by itself, so it says
  nothing about an engine that maps the file once for each reader.
- RocksDB, libmdbx and bbolt.
- Other machines. This is a laptop with a desktop session running; its clock speed depends on the
  temperature, and a few percent either way mean nothing.
