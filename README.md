# BloodyKV

An embedded, transactional key-value storage engine in one file, written in
[Blood](https://github.com/anomalyco/blood).

- **Ordered binary keys and values** in any number of named tables, with ranges and prefixes
  from both ends.
- **Transactions.** One writer and any number of readers at a time. Readers work on snapshots,
  never wait and never hold the writer up.
- **Crash safety without a log to replay.** A commit is there completely or not at all. Opening a
  database after a power loss takes as long as opening it after a clean exit.
- **Reads without copying.** Keys and values come back as slices of the file. The compiler
  rejects programs that hold on to them for too long.
- **Damage is noticed.** Every page has a checksum and every reference carries part of it, so that
  even a write the disk silently lost is found.
- **No foreign code.** Only Blood and its standard library.

> **Status: pre-alpha.** The file format and the API still change, and so does Blood itself. The
> engine survives every crash its tests can think of, but it has not yet been through a power cut
> on real hardware. Do not store data you cannot recreate. The [roadmap](ROADMAP.md) says what is
> missing.

## Using it

Add the package to yours. There are no releases yet, so pin a commit:

```sh
blood pkg add github:dorukozgen/bloodykv@COMMIT --caps Fs
```

```blood
let db = bloodykv.Database.open("app.bkv")?
defer { let _ = try bloodykv.Database.close(move db) }

// Everything in the block is stored, or nothing is.
db.write { mut tx =>
    let users = tx.ensure_table("users")?
    let _ = tx.insert(users, b"user:1", b"Alice")?
    let _ = tx.insert(users, b"user:2", b"Bob")?
}?

// A snapshot: nobody can change what it sees.
db.read { mut tx =>
    let users = tx.open_table("users")?
    if tx.get(users, b"user:1")? is .Some(name) {
        // `name` is a slice of the file.
    }

    let all = tx.prefix(users, b"user:")?
    while all.next()? is .Some(entry) {
        // `entry.key` and `entry.value` are good until the next step.
    }
}?
```

The [guide](docs/guide.md) covers the rest: explicit transactions, savepoints, durability, errors
and what to watch out for. The [API reference](docs/api.md) lists every function and type, and
[`examples/`](examples/) has complete programs.

Programs in C, and in other languages that can call C, use a small library with
[an interface of its own](docs/c.md).

## How fast it is

Nanoseconds for each operation, with a million entries of 16 + 100 bytes that fit in memory; the fastest
of five rounds on a laptop.

| | BloodyKV | LMDB | redb | SQLite | SurrealKV |
|---|---:|---:|---:|---:|---:|
| random lookup, 1 thread | 423 | 667 | 898 | 1,072 | 1,706 |
| random lookup, 8 threads | 56 | 95 | 172 | 180 | 586 |
| entry of a full scan | 30 | 23 | 60 | 95 | 161 |
| random insert, all in one transaction | 627 | 979 | 1,844 | 2,593 | 3,756 |
| one update for each durable commit, two flushes | 409,000 | 391,000 | - | - | - |
| one update for each durable commit, one flush | 211,000 | - | 236,000 | 263,000 | 262,000 |
| the same from 8 threads, two flushes | 450,000 | 443,000 | - | - | - |
| the same from 8 threads, one flush | 258,000 | - | 263,000 | 400,000 | 46,000 |

SurrealKV is the only one of these that lets several threads write at the same time, and share a flush.

[The whole table](benchmarks/README.md) comes with the programs to repeat it, what the numbers mean and
what they leave out, such as databases larger than memory.

## Looking into a file

```sh
blood build bloodykv_cli.main -o bloodykv
./bloodykv info app.bkv
./bloodykv scan app.bkv users user:
./bloodykv verify app.bkv
./bloodykv compact app.bkv smaller.bkv
```

## Working on it

Blood 0.0.30 is pinned in `workspace.blood`, and needs Clang 16 or newer.

```sh
blood test
blood lint
python3 tests/mutants.py
python3 tests/format.py
python3 tests/kill.py
python3 tests/c.py
python3 tests/golden.py
python3 tools/api.py                 # after changing something public
python3 tools/header.py              # after changing the C interface
```

- [ARCHITECTURE.md](ARCHITECTURE.md): how it works and why it is safe
- [FORMAT.md](FORMAT.md): every byte of the file
- [ROADMAP.md](ROADMAP.md): what is done, what is next, and what it takes
- [docs/decisions.md](docs/decisions.md): what was decided, and instead of what
- [docs/testing.md](docs/testing.md): how it is tested, and what is not covered
- [docs/blood.md](docs/blood.md): what the language offers and where it limits us
- [docs/releases.md](docs/releases.md): what versions promise, and how releases are made

## License

[MIT](LICENSE)
