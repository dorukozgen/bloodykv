# Guide

- [Opening and closing](#opening-and-closing)
- [Transactions](#transactions)
- [Tables and entries](#tables-and-entries)
- [Ranges](#ranges)
- [Savepoints](#savepoints)
- [Durability](#durability)
- [Errors](#errors)
- [Good to know](#good-to-know)

Function names below leave out the `bloodykv.` prefix. Everything that may touch the file needs
`std.sys.Fs`, and everything that can fail fails with `Error`. The [API reference](api.md) lists all
functions and types.

## Opening and closing

| | |
|---|---|
| `Database.open(path)` | opens a database, or creates it |
| `Database.create(path, options)` | creates one where no file stands yet, or fails `Exists` |
| `Database.open_with(path, options)` | opens with other [options](../src/database/options.blood) |
| `db.share()` | another handle to the same database |
| `Database.close(move db)` | makes deferred commits durable and lets go of the handle |

One handle has the file open, and everyone in the process shares it: pass `db` by reference to other
tasks, or give them a `db.share()`. Opening the same file again, here or in another process, fails
`Locked`.

Handles and transactions have to be closed. The compiler refuses code that does not, so use `defer`:

```blood
let db = Database.open("app.bkv")?
defer { let _ = try Database.close(move db) }
```

Closing can fail, because it may still have to make deferred commits durable. If you make any, close
where you can handle the error. It waits for a running write transaction to end, so end your own first.
Read transactions may go on after the handle they came from is closed.

## Transactions

The short form commits when the block returns and rolls back when it fails:

```blood
let total = db.write { mut tx =>
    let t = tx.open_table("orders")?
    let _ = tx.insert(t, key, value)?
    tx.len(t)?
}?
```

`db.read { mut tx => .. }` does the same for reading. Blocks can return values, but not slices of
the file, which are gone when the transaction is: copy those with `.to_vec()`.

The long form is for transactions that do not fit one block:

```blood
let tx = db.begin_write()?
if (try fill(mut tx)) is .Err(e) {
    tx.rollback()
    fail e
}
let version = tx.commit()?
```

- `begin_read` never waits. The transaction sees the newest commit as of that moment until it is
  closed.
- `begin_write` waits for the running write transaction to end. `try_begin_write` fails
  `WriterActive` instead. Beginning a second one while holding the first waits forever.
- `commit` answers the number of the commit. `tx.version()` tells a reader which one it is on.

## Tables and entries

```blood
let t = tx.create_table("users")?   // fails TableExists
let t = tx.open_table("users")?     // fails TableNotFound
let t = tx.ensure_table("users")?   // either way
tx.drop_table("users")?
tx.clear_table(t)?
```

A `Table` belongs to the transaction that opened it. Using it with another one fails `StaleTable`.

| | |
|---|---|
| `tx.get(t, key)` | the value as a slice, or `.None` |
| `tx.contains(t, key)`, `tx.len(t)` | `len` is stored, not counted |
| `tx.insert(t, key, value)` | sets the value; answers whether the key is new |
| `tx.insert_new(t, key, value)` | fails `KeyExists` and changes nothing if there is a value |
| `tx.update(t, key, value)` | only replaces; answers whether there was a value |
| `tx.remove(t, key)` | answers whether there was a value |

Keys are up to 988 bytes with 4 KiB pages (`max_key_len`), and may be empty. They are ordered byte by
byte, so store numbers in big-endian order. Values are up to 4 GiB. Those longer than about 1000 bytes
get pages of their own and do not slow down the search for their neighbours.

## Ranges

```blood
let r = tx.range(t, .Included { key: b"a" }, .Excluded { key: b"m" })?
let r = tx.prefix(t, b"order/2027/")?
let r = tx.iter(t)?

while r.next()? is .Some(e) { use(e.key, e.value) }
while r.next_back()? is .Some(e) { use(e.key, e.value) }
```

`next` and `next_back` can be mixed; they meet in the middle. An entry is valid until the range moves.
A write transaction cannot change while one of its ranges is in use, which the compiler checks. To
change what a range finds, collect the keys first.

A range borrows its transaction, so it cannot be kept in a struct next to other things that change. In a
read transaction, a cursor can. It is given the transaction at every step:

```blood
let c = tx.cursor(t, .Included { key: b"a" }, .Unbounded)?
while c.next(tx)? { if c.entry(tx)? is .Some(e) { use(e.key, e.value) } }
```

## Savepoints

```blood
let before = tx.savepoint()?
if (try load(mut tx, t)).is_err() { tx.restore(before)? }
```

Going back undoes everything since, table handles included, and can be done more than once. A savepoint
writes the changes made so far to the file, so set them around steps and not around every entry.

## Durability

`tx.commit()` returns when the data is safe from a power loss. That takes two flushes, which is most
of the time a small transaction takes.

`tx.commit_with(.SingleFlush)` makes the same promise with one, in about half the time. If the power
fails before that flush returns, opening the database finds out whether all pages of the commit are there,
and takes it back if not. This trusts the checksum to tell a torn page from a whole one, which is a bad
idea only where somebody else chooses both the data and the moment of the power failure. Where one flush
is not enough, such as after writing more than 1 MiB, the commit uses two.

`tx.commit_with(.Deferred)` skips both. The commit is atomic and visible like any other, but a crash,
of the program or of the system, takes the database back to the last durable commit, and never to a
state in between. The next commit of another kind, `db.sync()` or closing the database makes it durable.

To store much data fast, put many changes in one transaction. In the benchmarks, a durable
transaction with a hundred changes takes about four times as long as one with a single change.

## Errors

`Error` lists [every failure](../src/error.blood). Those that matter for what to do next:

| | |
|---|---|
| `DiskFull`, `Io` on a write | The transaction is rolled back. Make room and try again. If it was a change that failed like this and not the commit, roll the transaction back yourself: everything else fails with the same error. |
| `Io` on a flush, then `Poisoned` | The transaction is not stored, and the handle only reads. Deferred commits are lost, and reading them may fail with `Corrupt`. Reopen the database. |
| `CommitUnknown` | The commit may or may not be stored. Reopen the database and look: what it shows then is stored. |
| `Corrupt` | The file is damaged. `db.verify()` reads all of it; other tables may still be fine. |
| `Locked` | Someone else has the database open. |

## Good to know

- **A reader that stays open holds pages back.** The file grows under write load until it is closed.
  `db.stats()` tells how many readers there are and how old the oldest snapshot is.
- **The file shrinks when it is closed**, and only at its end. `db.compact_into(path)` writes a copy
  without any free space.
- **Opening writes.** The newest commit record is written and flushed once more, to be sure that it is on
  the disk. So even a program that only reads needs permission to write, and changes the file's
  modification time.
- **Only local file systems.** Network file systems may not keep mappings and writes in step.
- **Do not change the file from outside** while it is open. Other programs are kept out by an advisory
  lock, which they may ignore; a program that cuts the file short while it is mapped crashes this one.
- **A page is checked once.** Damage that happens while the database is open can go unnoticed until it is
  opened again. `Options { verify_reads: .Always }` checks every time, and makes reads several times
  slower.
