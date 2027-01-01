# Benchmarks

```sh
benchmarks/run.sh                            # a million entries, 500 commits, 3 rounds, all engines
benchmarks/run.sh 1000000 500 5              # the same with 5 rounds, as for the results below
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
| Order | The engines take turns, round after round, and every other round goes the other way. Before each run, the disk gets time to finish what the last one left. That is not always enough: this disk has times, often longer than a minute, in which every flush takes five times as long, and whoever runs then is not to blame. So of all rounds the fastest counts, for each line of the table by itself. |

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

2027-01-02, on a laptop on mains power: Intel Core Ultra 5 125U, 30 GiB of memory, NVMe SSD with ext4, Linux
7.0.0, Blood 0.0.30 with Clang 21.1.8. redb 5.0.1, LMDB 0.9.70 (the development version that `heed` brings),
SQLite 3.55.0, SurrealKV 1.4.0. One million entries, 500 commits, the fastest of five rounds.

| ns per operation | bloodykv | lmdb | redb | sqlite | surrealkv |
|---|---:|---:|---:|---:|---:|
| insert sequential, one transaction | 263 | 310 | 777 | 782 | 1,474 |
| insert random, one transaction | 627 | 979 | 1,844 | 2,593 | 3,756 |
| read random, 1 thread | 423 | 667 | 898 | 1,072 | 1,706 |
| read random, 2 threads | 209 | 330 | 599 | 553 | 878 |
| read random, 4 threads | 114 | 168 | 340 | 281 | 649 |
| read random, 8 threads | 56 | 95 | 172 | 180 | 586 |
| scan everything in order | 30 | 23 | 60 | 95 | 161 |
| range of 10 from a random key | 968 | 918 | 1,565 | 2,128 | 3,441 |
| update 1 per durable commit | 409 µs | 391 µs | 236 µs | 263 µs | 262 µs |
| update 1 per durable commit, single flush | 211 µs | - | - | - | - |
| update 100 per durable commit | 16,404 | 13,767 | 13,150 | 14,126 | 14,534 |
| update 100 per durable commit, single flush | 13,882 | - | - | - | - |
| update 1 per durable commit, 8 threads | 450 µs | 443 µs | 263 µs | 400 µs | 46 µs |
| update 1 per durable commit, 8 threads, single flush | 258 µs | - | - | - | - |
| remove half, one transaction | 966 | 1,291 | 2,353 | 3,855 | 2,793 |
| reopen | 762 µs | 216 µs | 312 µs | 176 µs | 2,011 µs |

| µs per commit, p50 / p95 / p99 | bloodykv | lmdb | redb | sqlite | surrealkv |
|---|---:|---:|---:|---:|---:|
| update 1 per durable commit | 394 / 420 / 926 | 379 / 414 / 446 | 233 / 241 / 556 | 206 / 423 / 616 | 203 / 243 / 306 |
| update 1 per durable commit, single flush | 211 / 223 / 265 | - | - | - | - |
| update 100 per durable commit | 1,560 / 2,157 / 2,297 | 1,280 / 1,722 / 3,269 | 1,251 / 1,439 / 1,853 | 930 / 5,606 / 7,012 | 708 / 1,261 / 5,231 |
| update 100 per durable commit, single flush | 1,338 / 1,559 / 2,254 | - | - | - | - |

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
  in memory and in several files for the newest version of a key. It takes four times as long, and ten times with
  eight threads.
- **Large transactions** change pages in memory and give them their place only at the end. redb and LMDB
  write about as many bytes, so the difference lies in the work before that. SurrealKV writes everything at
  least twice, to its log and to its files.
- **Scans** take a third more time than LMDB's, which has less to do for each entry: it returns keys as
  they are in the page, where BloodyKV has to put the shared prefix back in front.
- **A single update for each commit** is a contest in flushing. BloodyKV and LMDB flush twice. The others flush
  once, and so does BloodyKV if asked to, which saves half of the time. With a hundred updates to a commit
  flushing matters less, and no engine is far ahead.
- **Updates from eight threads** get no faster than those from one where there is one writer at a time, as in
  the first four engines. SurrealKV takes commits from all threads, writes them to its log together and flushes
  once for several of them. That makes it more than five times as fast as any other engine here.
- **Opening** reads the free-space log, and then
  [writes and flushes the newest record](../docs/decisions.md#11-opening-a-database-writes-to-it) to be sure
  that it is on the disk. LMDB only reads its two meta pages. redb was closed properly here; after a crash it
  has more to do. SurrealKV reads its log and the list of its files. All databases were closed just before, which
  makes the flush slower than it would be later.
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
