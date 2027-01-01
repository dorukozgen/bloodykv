# Benchmarks

```sh
benchmarks/run.sh                            # a million entries, 500 commits, 3 rounds, all engines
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
| Durability | Every commit survives a power loss. That takes two flushes in BloodyKV and LMDB and one in redb (its default, which checks more when it recovers) and in SQLite (`journal_mode=WAL`, `synchronous=FULL`). |
| Arithmetic | Blood checks for overflow in optimized builds, so the Rust code does as well. |
| Caches | All databases fit in memory and are warm. SQLite maps its file (`mmap_size`) as BloodyKV and LMDB do. |
| Order | The engines take turns, round after round, and the table shows medians. |

What is not: LMDB and SQLite are C, and called through Rust (`heed` 0.22.1, `rusqlite` 0.44.0), which
costs them next to nothing. SQLite parses nothing during the measurements, but a prepared statement
does more than a function call. redb reads through a cache of its own, 1 GiB by default, where the
others read the mapped file.

[`bloodykv/small.blood`](bloodykv/small.blood) measures single operations without the disk. It is for
working on the engine, not for comparing it.

## Results

2027-01-01, on a laptop: Intel Core Ultra 5 125U, 30 GiB of memory, NVMe SSD with ext4, Linux 7.0.0,
Blood 0.0.30 with Clang 21.1.8. redb 5.0.1, LMDB 0.9.70 (the development version that `heed` brings),
SQLite 3.55.0. One million entries, 500 commits, the median of three rounds.

| ns per operation | bloodykv | lmdb | redb | sqlite |
|---|---:|---:|---:|---:|
| insert sequential, one transaction | 268 | 1,743 | 1,805 | 908 |
| insert random, one transaction | 839 | 1,424 | 2,314 | 2,923 |
| read random, 1 thread | 481 | 703 | 953 | 1,326 |
| read random, 2 threads | 238 | 355 | 643 | 691 |
| read random, 4 threads | 138 | 206 | 407 | 516 |
| read random, 8 threads | 80 | 119 | 271 | 319 |
| scan everything in order | 37 | 35 | 94 | 159 |
| range of 10 from a random key | 1,180 | 1,249 | 2,623 | 3,425 |
| update 1 per durable commit | 478 µs | 465 µs | 284 µs | 306 µs |
| update 100 per durable commit | 18,613 | 20,088 | 17,395 | 19,987 |
| remove half, one transaction | 1,186 | 2,519 | 2,898 | 5,581 |
| reopen | 426 µs | 291 µs | 1,138 µs | 277 µs |

| µs per commit, p50 / p95 / p99 | bloodykv | lmdb | redb | sqlite |
|---|---:|---:|---:|---:|
| update 1 per durable commit | 437 / 651 / 836 | 432 / 561 / 1,005 | 257 / 355 / 575 | 237 / 468 / 689 |
| update 100 per durable commit | 1,753 / 2,709 / 3,442 | 1,878 / 2,700 / 6,540 | 1,572 / 2,319 / 3,950 | 1,141 / 7,649 / 10,269 |

| bytes written per operation | bloodykv | lmdb | redb | sqlite |
|---|---:|---:|---:|---:|
| insert random, one transaction | 184 | 189 | 179 | 1,343 |
| update 1 per durable commit | 24,625 | 24,696 | 33,088 | 4,120 |
| update 100 per durable commit | 7,702 | 8,074 | 8,215 | 8,059 |

| at the end | bloodykv | lmdb | redb | sqlite |
|---|---:|---:|---:|---:|
| file, MiB | 428 | 487 | 544 | 269 |

## Reading them

- **Lookups** are where the node layout pays off: most steps of a search stay within a few neighbouring
  cache lines. They scale with the threads because readers share nothing they write to.
- **Large transactions** change pages in memory and give them their place only at the end. redb and LMDB
  write about as many bytes, so the difference lies in the work before that.
- **Scans** are as fast as LMDB's, which has less to do for each entry: it returns keys as they are in
  the page, where BloodyKV has to put the shared prefix back in front.
- **A single update for each commit** is a contest in flushing. BloodyKV and LMDB flush twice and take
  about the same time. redb and SQLite flush once and are faster by almost that one flush. With a hundred
  updates to a commit the difference is mostly gone.
- **Opening** reads the free-space log, where LMDB only reads its two meta pages. redb was closed properly
  here; after a crash it has more to do. The number for BloodyKV is from before opening began to
  [write and flush the newest record](../docs/decisions.md#11-opening-a-database-writes-to-it), which adds
  about 0.4 ms.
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
