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
- Removal of half of the entries in random order, in a single transaction.

What is meant to be equal:

| | |
|---|---|
| Durability | Every commit survives a power loss. That takes two flushes in BloodyKV and LMDB and one in redb (its default, which checks more when it recovers) and in SQLite (`journal_mode=WAL`, `synchronous=FULL`). The rows that say so use BloodyKV's `Durability.SingleFlush`, which takes one. |
| Arithmetic | Blood checks for overflow in optimized builds, so the Rust code does as well. |
| Caches | All databases fit in memory and are warm. SQLite maps its file (`mmap_size`) as BloodyKV and LMDB do. |
| Order | The engines take turns, round after round, and the table shows medians. Before each run, the disk gets time to finish what the last one left. |

What is not: LMDB and SQLite are C, and called through Rust (`heed` 0.22.1, `rusqlite` 0.44.0), which
costs them next to nothing. SQLite parses nothing during the measurements, but a prepared statement
does more than a function call. redb reads through a cache of its own, 1 GiB by default, where the
others read the mapped file.

[`bloodykv/small.blood`](bloodykv/small.blood) measures single operations without the disk. It is for
working on the engine, not for comparing it.

## Results

2027-01-01, on a laptop: Intel Core Ultra 5 125U, 30 GiB of memory, NVMe SSD with ext4, Linux 7.0.0,
Blood 0.0.30 with Clang 21.1.8. redb 5.0.1, LMDB 0.9.70 (the development version that `heed` brings),
SQLite 3.55.0. One million entries, 500 commits, the median of five rounds.

| ns per operation | bloodykv | lmdb | redb | sqlite |
|---|---:|---:|---:|---:|
| insert sequential, one transaction | 234 | 335 | 811 | 831 |
| insert random, one transaction | 595 | 970 | 1,900 | 2,644 |
| read random, 1 thread | 437 | 675 | 904 | 1,084 |
| read random, 2 threads | 219 | 334 | 558 | 562 |
| read random, 4 threads | 131 | 170 | 374 | 300 |
| read random, 8 threads | 70 | 105 | 222 | 240 |
| scan everything in order | 30 | 24 | 94 | 161 |
| range of 10 from a random key | 991 | 1,017 | 2,372 | 3,146 |
| update 1 per durable commit | 425 µs | 420 µs | 268 µs | 283 µs |
| update 1 per durable commit, single flush | 231 µs | - | - | - |
| update 100 per durable commit | 17,447 | 14,084 | 17,637 | 16,886 |
| update 100 per durable commit, single flush | 14,126 | - | - | - |
| remove half, one transaction | 933 | 1,365 | 2,742 | 4,153 |
| reopen | 737 µs | 230 µs | 1,157 µs | 292 µs |

| µs per commit, p50 / p95 / p99 | bloodykv | lmdb | redb | sqlite |
|---|---:|---:|---:|---:|
| update 1 per durable commit | 396 / 473 / 880 | 404 / 476 / 613 | 252 / 301 / 417 | 230 / 435 / 554 |
| update 1 per durable commit, single flush | 215 / 284 / 446 | - | - | - |
| update 100 per durable commit | 1,576 / 2,585 / 4,109 | 1,331 / 1,779 / 3,449 | 1,563 / 2,491 / 3,226 | 1,084 / 6,807 / 8,372 |
| update 100 per durable commit, single flush | 1,338 / 1,680 / 2,516 | - | - | - |

| bytes written per operation | bloodykv | lmdb | redb | sqlite |
|---|---:|---:|---:|---:|
| insert random, one transaction | 184 | 189 | 179 | 1,343 |
| update 1 per durable commit | 24,625 | 24,696 | 33,088 | 4,120 |
| update 1 per durable commit, single flush | 24,625 | - | - | - |
| update 100 per durable commit | 7,702 | 8,074 | 8,215 | 8,059 |
| update 100 per durable commit, single flush | 7,702 | - | - | - |

| at the end | bloodykv | lmdb | redb | sqlite |
|---|---:|---:|---:|---:|
| file, MiB | 428 | 487 | 544 | 269 |

## Reading them

- **Lookups** are where the node layout pays off: most steps of a search stay within a few neighbouring
  cache lines. They scale with the threads because readers share nothing they write to.
- **Large transactions** change pages in memory and give them their place only at the end. redb and LMDB
  write about as many bytes, so the difference lies in the work before that.
- **Scans** take a quarter more time than LMDB's, which has less to do for each entry: it returns keys as
  they are in the page, where BloodyKV has to put the shared prefix back in front.
- **A single update for each commit** is a contest in flushing. BloodyKV and LMDB flush twice and take
  about the same time. redb and SQLite flush once, and so does BloodyKV if asked to, which saves almost
  half of it. With a hundred updates to a commit flushing matters less. Among the engines that flush twice,
  LMDB is a fifth faster there.
- **Opening** reads the free-space log, and then
  [writes and flushes the newest record](../docs/decisions.md#11-opening-a-database-writes-to-it) to be sure
  that it is on the disk. LMDB only reads its two meta pages. redb was closed properly here; after a crash it
  has more to do. All databases were closed just before, which makes the flush slower than it would be later.
- **File size** is that after removing half of one table. Engines that write changed pages to new places
  need room for the copies. SQLite puts them back where they were, after writing them to its log.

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
