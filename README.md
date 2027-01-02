<br>

<p align="center">
    <a href="https://github.com/dorukozgen/bloodykv">
        <picture>
            <source media="(prefers-color-scheme: dark)" srcset="img/bloodykv-dark.svg">
            <img width="420" src="img/bloodykv-light.svg" alt="BloodyKV">
        </picture>
    </a>
</p>

<p align="center">An embedded, transactional key-value storage engine in one file.</p>

<br>

<p align="center">
    <a href="https://github.com/dorukozgen/bloodykv/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/dorukozgen/bloodykv/ci.yml?branch=main&style=flat-square&label=CI" alt="CI"></a>
    &nbsp;
    <a href="https://github.com/dorukozgen/bloodykv/releases"><img src="https://img.shields.io/github/v/release/dorukozgen/bloodykv?include_prereleases&style=flat-square&label=release&color=dc1f3a" alt="Release"></a>
    &nbsp;
    <a href="https://github.com/anomalyco/blood"><img src="https://img.shields.io/badge/Blood-0.0.30-444?style=flat-square" alt="Blood 0.0.30"></a>
    &nbsp;
    <a href="ROADMAP.md"><img src="https://img.shields.io/badge/status-pre--alpha-orange?style=flat-square" alt="Status: pre-alpha"></a>
    &nbsp;
    <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue?style=flat-square" alt="License: MIT"></a>
</p>

BloodyKV is an embedded key-value storage engine written in [Blood](https://github.com/anomalyco/blood). It keeps ordered keys and values in named tables, all in a single file, and changes them in ACID transactions. Underneath is a copy-on-write B+tree: readers work on snapshots and never wait, and a commit is there completely or not at all.

It is a library for programs that need a fast and safe place for their data, without a server beside them. There is no log to replay, so opening a database after a power loss takes as long as opening it after a clean exit.

> [!WARNING]
> **Pre-alpha.** The file format and the API still change, and so does Blood itself. The engine survives every crash its tests can think of, but it has not yet been through a power cut on real hardware. Do not store data you cannot recreate. The [roadmap](ROADMAP.md) says what is missing.

---

## Performance

Measured on a laptop (**Intel Core Ultra 5 125U, 30 GiB of memory, NVMe SSD, Linux 7.0.0**) with a million entries of 16 + 100 bytes that fit in memory. All engines do the same work on the same data, among them [kv](https://github.com/anomalyco/blood/tree/dev/pkg/kv), the key-value store that comes with Blood. Each figure is the fastest of four rounds, and <img width="11" align="absmiddle" src="img/mark.svg" alt="the drop"> marks the best of each column.

### Reads

Operations per second. A full scan counts the entries it passes.

| Engine | Point&nbsp;read, 1&nbsp;thread | Point&nbsp;read, 8&nbsp;threads | Range&nbsp;of&nbsp;10 | Full&nbsp;scan |
| :--- | ---: | ---: | ---: | ---: |
| **BloodyKV** | 2,360,000 | 17,200,000 | 1,020,000 | 32,200,000 |
| LMDB | 1,500,000 | 11,000,000 | <img width="11" align="absmiddle" src="img/mark.svg" alt="best">&nbsp;**1,070,000** | 42,100,000 |
| redb | 1,080,000 | 5,320,000 | 611,000 | 16,600,000 |
| SQLite | 897,000 | 5,840,000 | 435,000 | 10,100,000 |
| SurrealKV | 539,000 | 1,590,000 | 264,000 | 5,560,000 |
| kv (Blood) | <img width="11" align="absmiddle" src="img/mark.svg" alt="best">&nbsp;**2,700,000** | <img width="11" align="absmiddle" src="img/mark.svg" alt="best">&nbsp;**20,000,000** | 707,000 | <img width="11" align="absmiddle" src="img/mark.svg" alt="best">&nbsp;**109,000,000** |

### Writes

Entries per second for a load in random order, in one transaction. For the rest, commits per second with one update each, all of them safe from a power loss when they return.

| Engine | Load | Commits, 1&nbsp;thread | Commits, 8&nbsp;threads |
| :--- | ---: | ---: | ---: |
| **BloodyKV** | <img width="11" align="absmiddle" src="img/mark.svg" alt="best">&nbsp;**1,630,000** | <img width="11" align="absmiddle" src="img/mark.svg" alt="best">&nbsp;**4,000**&nbsp;\* | 4,040&nbsp;\* |
| LMDB | 983,000 | 2,490 | 2,230 |
| redb | 515,000 | 3,630 | 3,530 |
| SQLite | 375,000 | 3,650 | 2,470 |
| SurrealKV | 237,000 | 3,510 | <img width="11" align="absmiddle" src="img/mark.svg" alt="best">&nbsp;**20,000** |
| kv (Blood) | 1,320,000 | 2,640 | 2,660 |

\* With `Durability.SingleFlush`, which flushes once for a commit like redb, SQLite, SurrealKV and kv. The default flushes twice like LMDB, and makes 2,210 commits with one thread and 2,190 with eight.

- **Point reads**: kv is ahead, **1.1× as fast** as BloodyKV with one thread and **1.2×** with eight. BloodyKV makes **17.2 million** per second on eight threads, **1.6× as fast** as LMDB, **2.9×** as SQLite, **3.2×** as redb and **10.8×** as SurrealKV.
- **Ranges and scans**: kv is ahead for full scans, **3.4× as fast** as BloodyKV and **2.6×** as LMDB. For short ranges LMDB is, by a twentieth, and BloodyKV is **1.4× as fast** as kv.
- **Reads after writes**: kv is a merge tree, and read here right after the loads, when it has nothing in memory. With 25,500 updates there, its full scans take nine times as long, and its lookups on eight threads almost ten times. BloodyKV's get about a tenth slower.
- **Loads** in random order: **1.6 million** entries per second, **1.2× as fast** as kv, **1.7×** as LMDB, **3.2×** as redb, **4.3×** as SQLite and **6.9×** as SurrealKV.
- **Commits from one thread**: the disk decides. Most engines that flush once are within 15% of each other, and the same engine can differ by more from one run to the next. kv falls behind, because its log grows with every commit, which costs nearly as much as a second flush.
- **Commits from eight threads**: SurrealKV is **5.0× as fast** as BloodyKV. It takes them from all threads at once and flushes for several together, where the others have one writer at a time. Sharing a flush is on the [roadmap](ROADMAP.md#phase-6-performance).
- **Large commits and removals**, which are not in these tables: kv is ahead. With a hundred updates to a commit it is **3.2× as fast** as the next engine and **3.7×** as BloodyKV, and it removes half of a table in less than half of BloodyKV's time.

The [benchmark documentation](benchmarks/README.md) has all results, says how they were measured, and what they leave out, such as databases larger than memory. `benchmarks/run.sh` repeats them.

---

## Features

- **Ordered Keys and Values**: Any number of named tables, with binary keys in byte order and values of up to 4 GiB. Ranges and prefixes go from both ends.
- **ACID Transactions**: One writer and any number of readers at a time. Savepoints undo a part of a transaction, and transactions may be larger than their memory budget.
- **Snapshot Isolation**: A reader sees the newest commit as of when it began, for as long as it likes. Readers never wait and never hold the writer up.
- **Crash Safety without a Log**: A commit writes to free pages and then replaces one record. There is nothing to replay or repair after a crash.
- **Durability by Choice**: For each commit: two flushes, a single one in half of the time, or none for now. See [Durability](#durability).
- **Reads without Copying**: Keys and values come back as slices of the file. The compiler rejects programs that hold on to them for too long.
- **Data Integrity**: Every page has a checksum, and every reference carries a part of it, so that even a write the disk silently lost is found. `verify` checks a whole database.
- **No Foreign Code**: Only Blood and its standard library: no C, no FFI and no `unsafe`. Programs in C can use it all the same, see [C Interface](#c-interface).
- **Tested against Crashes**: Power is cut after every single disk operation of random histories, every operation fails once, and a model of the commit protocol goes through every state it can reach. An engine that is broken on purpose has to be noticed. See [how it is tested](docs/testing.md).

---

## Quick Start

Add the package to yours:

```sh
blood pkg add github:dorukozgen/bloodykv@v0.1.0 --caps Fs
```

### Basic Usage

```rust
namespace app

fn greet(path: str) -> str needs { std.sys.Fs } fails { bloodykv.Error } {
    // Open or create a database
    let db = bloodykv.Database.open(path)?
    defer { let _ = try bloodykv.Database.close(move db) }

    // Write transaction: everything in the block is stored, or nothing is
    db.write { mut tx =>
        let users = tx.ensure_table("users")?
        let _ = tx.insert(users, b"user:1", b"Alice")?
        let _ = tx.insert(users, b"user:2", b"Bob")?
    }?

    // Read transaction: a snapshot that nobody can change
    db.read { mut tx =>
        let users = tx.open_table("users")?
        match tx.get(users, b"user:1")? {
            .Some(name) => "Hello, ${std.text.from_utf8_lossy(name)}!\n"
            .None => "Nobody is there.\n"
        }
    }?
}

pub fn main() -> u8 needs { std.sys.Fs, std.sys.Stdio } {
    match (try greet("app.bkv")) {
        .Ok(text) => if (try std.sys.Stdio.write_out(text)).is_ok() { 0 } else { 1 }
        .Err(e) => { std.sys.Stdio.eprintln("app: $e"); 1 }
    }
}
```

```text
Hello, Alice!
```

The [guide](docs/guide.md) covers the rest: explicit transactions, savepoints, errors and what to watch out for. The [API reference](docs/api.md) lists every function and type, and [`examples/`](examples/) has more programs.

---

## Ranges and Prefixes

A range walks over a part of a table in the order of its keys, from either end:

```rust
db.read { mut tx =>
    let orders = tx.open_table("orders")?

    // Every order of January, the oldest first
    let january = tx.prefix(orders, b"2027-01-")?
    while january.next()? is .Some(order) { show(order.key, order.value) }

    // The newest order before February
    let before = tx.range(orders, .Unbounded, .Excluded { key: b"2027-02-" })?
    if before.next_back()? is .Some(order) { show(order.key, order.value) }
}?
```

`next` and `next_back` can be mixed, and meet in the middle. Keys and values are slices of the file, and good until the next step.

---

## Durability

Each commit says how safe it has to be when it returns:

```rust
let tx = db.begin_write()?
// ...
let _ = tx.commit_with(.SingleFlush)?
```

| | Flushes | After a power loss |
| :--- | ---: | :--- |
| `.Immediate`, the default | 2 | The commit is there. |
| `.SingleFlush` | 1 | The commit is there. If the power fails while it is being flushed, opening the database checks all of its pages, and takes it back if one is missing. |
| `.Deferred` | 0 | The database is as it was after an earlier commit, and never in between. The next commit of another kind, `db.sync()` or closing the database makes everything durable. |

The [guide](docs/guide.md#durability) says when to take which, and [ARCHITECTURE.md](ARCHITECTURE.md) why it works.

---

## C Interface

Programs in C, and in every language that can call C, use a small library with opaque handles, explicit ownership and a generated header:

```sh
blood build bloodykv_c --emit staticlib --rt-prefix bkv -o libbloodykv.a
cc -I bindings/c -o example example.c libbloodykv.a -pthread
```

[docs/c.md](docs/c.md) has a complete program, and says what belongs to whom and what may be called when.

---

## Command-Line Tool

`bloodykv` looks into a database, checks it, and makes a compact copy of it:

```sh
# Build it
blood build bloodykv_cli.main -o bloodykv

# How a database uses its file, and its tables
./bloodykv info app.bkv

# Read and check every page
./bloodykv verify app.bkv

# Print a value, and all entries whose key begins with a prefix
./bloodykv get app.bkv users user:1
./bloodykv scan app.bkv users user:

# Write a compact copy
./bloodykv compact app.bkv smaller.bkv
```

---

## Platform Support

| Operating System | Architecture | Tested in CI |
| :--- | :--- | :--- |
| **Linux** | `x86_64` | The whole test suite, also under sanitizers and with an optimized build |
| **Linux** | `aarch64` | The whole test suite |
| **macOS** | `aarch64` (Apple Silicon) | The whole test suite |

Others have not been tried. WebAssembly is on the [roadmap](ROADMAP.md#phase-7-ecosystem).

---

## Repository

```text
bloodykv/
├── src/             the engine
├── bindings/c/      the C interface
├── tools/cli/       the command-line tool
├── examples/        programs to start from
├── benchmarks/      the same work on six engines
├── tests/           crashes, failing disks, threads, damaged files and more
└── docs/            everything below
```

| Document | |
| :--- | :--- |
| [Guide](docs/guide.md) | How to use it, step by step |
| [API reference](docs/api.md) | Every function and type |
| [C interface](docs/c.md) | The same for programs in C |
| [Architecture](ARCHITECTURE.md) | How it works, and why it is safe |
| [File format](FORMAT.md) | Every byte of the file |
| [Decisions](docs/decisions.md) | What was decided, and instead of what |
| [Testing](docs/testing.md) | How it is tested, and what is not covered |
| [Blood](docs/blood.md) | What the language offers, and where it limits us |
| [Releases](docs/releases.md) | What versions promise, and how releases are made |
| [Roadmap](ROADMAP.md) | What is done, what is next, and what it takes |

### Working on It

Blood 0.0.30 is pinned in `workspace.blood`, and needs Clang 16 or newer.

```sh
blood test
blood lint
python3 tests/mutants.py             # are broken engines noticed?
python3 tests/format.py              # does a reader that shares no code agree?
python3 tests/kill.py                # do databases survive programs that are killed?
python3 tests/golden.py              # can databases of earlier releases be read?
python3 tests/c.py                   # the C interface
python3 tools/api.py                 # after changing something public
python3 tools/header.py              # after changing the C interface
```

---

## License

Licensed under the MIT License. See [LICENSE](LICENSE) for details.
