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
and what to watch out for. [`examples/`](examples/) has complete programs.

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
```

- [ARCHITECTURE.md](ARCHITECTURE.md): how it works and why it is safe
- [FORMAT.md](FORMAT.md): every byte of the file
- [ROADMAP.md](ROADMAP.md): what is done, what is next, and what it takes
- [docs/decisions.md](docs/decisions.md): what was decided, and instead of what
- [docs/testing.md](docs/testing.md): how it is tested, and what is not covered
- [docs/blood.md](docs/blood.md): what the language offers and where it limits us

## License

[MIT](LICENSE)
