# API reference

Written by `python3 tools/api.py` from the comments in the source; do not edit it. The
[guide](guide.md) shows how the parts are used together. `needs { std.sys.Fs }` means that a function
may touch files, and `fails { Error }` that it can fail with an [`Error`](#error).

- [Opening a database](#opening-a-database): [Database](#database), [Options](#options), [VerifyReads](#verifyreads)
- [Reading](#reading): [ReadTx](#readtx), [Table](#table), [Range](#range), [Cursor](#cursor), [Entry](#entry), [Bound](#bound)
- [Writing](#writing): [WriteTx](#writetx), [Savepoint](#savepoint), [Durability](#durability)
- [Looking inside](#looking-inside): [Stats](#stats), [TableStats](#tablestats), [Report](#report)
- [Errors](#errors): [Error](#error), [Damage](#damage), [IoOp](#ioop)
- [Versions and limits](#versions-and-limits): [DEFAULT_PAGE_SIZE](#default_page_size), [FORMAT_VERSION](#format_version), [MAX_PAGE_SIZE](#max_page_size), [MAX_TABLE_NAME](#max_table_name), [MAX_VALUE_LEN](#max_value_len), [MIN_PAGE_SIZE](#min_page_size), [VERSION](#version), [max_key_len](#max_key_len)

## Opening a database

### Database

A handle to an open database. Handles may be shared with other tasks by reference or with
[`Database.share`](#databaseshare). Transactions keep the database open on their own, so a read transaction may
outlive the handle it came from; a write transaction should end first, see [`Database.close`](#databaseclose).
Forgetting to close one does not compile.

```blood
pub struct Database
```

#### Database.open

Opens the database at `path`, creating it if there is none.

```blood
pub fn Database.open(path: str) -> Database needs { std.sys.Fs } fails { Error }
```

#### Database.create

Creates a database at `path`, where nothing may stand yet.

```blood
pub fn Database.create(path: str, options: Options) -> Database needs { std.sys.Fs } fails { Error }
```

#### Database.open_with

Opens the database at `path` as `options` say. Fails `NotFound` if there is none and it may not be
created.

```blood
pub fn Database.open_with(path: str, options: Options) -> Database needs { std.sys.Fs } fails { Error }
```

#### Database.share

Another handle to the same database.

```blood
pub fn Database.share(db: Database) -> Database
```

#### Database.close

Makes deferred commits durable and lets go of this handle, even if it fails. The file itself
closes when the last handle and the last transaction are gone. Fails `Poisoned` if an earlier
failure has made it impossible to keep the deferred commits.

Waits for a running write transaction to end. A task that closes the database while it holds one
waits for itself: forever.

```blood
pub fn Database.close(move db: Database) needs { std.sys.Fs } fails { Error }
```

#### Database.begin_read

Begins a read transaction on the newest commit. It never waits for a writer, and sees the
same data until it is closed, whatever is committed meanwhile.

```blood
pub fn Database.begin_read(db: Database) -> ReadTx needs { std.sys.Fs } fails { Error }
```

#### Database.begin_write

Begins the write transaction, waiting for a running one to end. A task that begins a second
one while holding the first waits for itself: forever.

```blood
pub fn Database.begin_write(db: Database) -> WriteTx needs { std.sys.Fs } fails { Error }
```

#### Database.try_begin_write

Begins the write transaction, or fails `WriterActive` if one is running.

```blood
pub fn Database.try_begin_write(db: Database) -> WriteTx needs { std.sys.Fs } fails { Error }
```

#### Database.read

Runs `body` in a read transaction and closes it afterwards, whatever happens.

```blood
pub fn Database.read<R>(db: Database, body: (mut ReadTx) -> R from { body } fails E) -> R needs { std.sys.Fs } fails { Error, E }
```

#### Database.write

Runs `body` in a write transaction, commits it if `body` returns and rolls it back if `body`
fails.

```blood
pub fn Database.write<R>(db: Database, body: (mut WriteTx) -> R from { body } fails E) -> R needs { std.sys.Fs } fails { Error, E }
```

#### Database.sync

Makes every deferred commit durable. Waits for a running write transaction to end, even for one of
the same task, which then waits forever.

```blood
pub fn Database.sync(db: Database) needs { std.sys.Fs } fails { Error }
```

#### Database.compact_into

Copies the newest commit into a new database at `path`, where nothing may stand yet. The copy
has no free pages and its leaves are full, so it is as small as this data gets. Readers and
writers of this database go on meanwhile; what they commit after the copy began is not in it.

```blood
pub fn Database.compact_into(db: Database, path: str) needs { std.sys.Fs } fails { Error }
```

#### Database.stats

How the database uses its file as of the newest commit. Takes no transaction and reads no pages.

```blood
pub fn Database.stats(db: Database) -> Stats needs { std.sys.Fs } fails { Error }
```

#### Database.verify

Reads every page the newest commit refers to and checks all there is to check: each page's
checksum and layout, the order of keys within and across pages, the entry counts, and that
every page of the file is used exactly once or known to be unused. Fails `Corrupt` at the first
thing that is wrong.

Readers go on meanwhile; writers wait.

```blood
pub fn Database.verify(db: Database) -> Report needs { std.sys.Fs } fails { Error }
```

### Options

How to open a database.

```blood
pub struct Options {
    /// Create the database when there is no file at the path.
    pub create: bool = true
    /// The page size for a database being created: a power of two from `MIN_PAGE_SIZE` to
    /// `MAX_PAGE_SIZE`. An existing database keeps the one it has.
    pub page_size: u64 = DEFAULT_PAGE_SIZE
    /// How often the checksum of a page is checked when it is read.
    pub verify_reads: VerifyReads = .FirstUse
    /// How many bytes of changed pages a write transaction keeps in memory before it starts
    /// writing them to the file ahead of its commit.
    pub max_dirty_bytes: u64 = 268_435_456
}
```

### VerifyReads

How often a page read from the file is checked against its checksum.

```blood
pub enum VerifyReads {
    /// The first time it is read after opening, and never again while the database stays open.
    FirstUse
    /// Every time. Slower, and notices damage that happens to the file while it is open.
    Always
}
```

## Reading

### ReadTx

A read transaction: an unchanging view of the database as of its newest commit when the
transaction began. Keys and values it returns are slices of the file's own pages, valid until
the transaction is closed; the compiler sees to it that they are not used longer.

An open read transaction keeps the pages of its snapshot from being reused, so a file under
write load grows while one stays open for long.

```blood
pub linear struct ReadTx
```

#### ReadTx.close

Ends the transaction.

```blood
pub fn ReadTx.close(move tx: ReadTx) needs { std.sys.Fs }
```

#### ReadTx.version

The number of the commit this transaction reads. Every commit has a higher one than the last.

```blood
pub fn ReadTx.version(tx: ReadTx) -> u64
```

#### ReadTx.open_table

The table called `name`, or `TableNotFound`. Ranges and values of this transaction can be in use
meanwhile.

```blood
pub fn ReadTx.open_table(tx: ReadTx, name: str) -> Table fails { Error }
```

#### ReadTx.has_table

Whether there is a table called `name`.

```blood
pub fn ReadTx.has_table(tx: ReadTx, name: str) -> bool fails { Error }
```

#### ReadTx.table_names

The names of all tables, in byte order.

```blood
pub fn ReadTx.table_names(tx: ReadTx) -> Vec<str> fails { Error }
```

#### ReadTx.get

The value of `key`, or `.None`.

```blood
pub fn ReadTx.get(tx: ReadTx, table: Table, key: [u8]) -> Option<[u8]> from { tx } fails { Error }
```

#### ReadTx.contains

Whether the table has an entry for `key`.

```blood
pub fn ReadTx.contains(tx: ReadTx, table: Table, key: [u8]) -> bool fails { Error }
```

#### ReadTx.len

How many entries the table has. This is a stored count, not a scan.

```blood
pub fn ReadTx.len(tx: ReadTx, table: Table) -> u64 fails { Error }
```

#### ReadTx.range

The entries between two bounds, in key order.

```blood
pub fn ReadTx.range(tx: view ReadTx, table: Table, from: Bound, to: Bound) -> Range from { tx } fails { Error }
```

#### ReadTx.cursor

The same entries as [`ReadTx.range`](#readtxrange), for a cursor, which borrows nothing.

```blood
pub fn ReadTx.cursor(tx: ReadTx, table: Table, from: Bound, to: Bound) -> Cursor fails { Error }
```

#### ReadTx.iter

All entries, in key order.

```blood
pub fn ReadTx.iter(tx: view ReadTx, table: Table) -> Range from { tx } fails { Error }
```

#### ReadTx.prefix

The entries whose key starts with `prefix`, in key order.

```blood
pub fn ReadTx.prefix(tx: view ReadTx, table: Table, prefix: [u8]) -> Range from { tx } fails { Error }
```

#### ReadTx.table_stats

Counts a table's pages by walking all of them.

```blood
pub fn ReadTx.table_stats(tx: ReadTx, table: Table) -> TableStats fails { Error }
```

### Table

A table as one transaction knows it. Using it with any other transaction fails `StaleTable`.

```blood
pub struct Table
```

### Range

The entries of a range that have not been returned yet. `next` takes from the front and
`next_back` from the back, until they meet.

```blood
let orders = tx.prefix(table, b"order/")?
while orders.next()? is .Some(e) { total += e.value.len() }
```

```blood
pub struct Range
```

#### Range.next

The next entry from the front, or `.None` when the range is used up.

```blood
pub fn Range.next(mut r: Range) -> Option<Entry> from { r } fails { Error }
```

#### Range.next_back

The next entry from the back, or `.None` when the range is used up.

```blood
pub fn Range.next_back(mut r: Range) -> Option<Entry> from { r } fails { Error }
```

### Cursor

A place in the entries between two bounds, which [`ReadTx.cursor`](#readtxcursor) makes.

It goes over them as a [`Range`](#range) does. But a range borrows its transaction, and a cursor is given
it at every step. So a cursor can be kept wherever a plain value can: in a struct, next to others,
or together with things that change while it is in use. Moving and looking are separate. With any
other transaction, both fail `StaleTable`.

```blood
let orders = tx.cursor(table, .Unbounded, .Unbounded)?
while orders.next(tx)? { if orders.entry(tx)? is .Some(e) { total += e.value.len() } }
```

```blood
pub struct Cursor
```

#### Cursor.next

Goes to the next entry from the front. Answers whether there was one.

```blood
pub fn Cursor.next(mut c: Cursor, tx: ReadTx) -> bool fails { Error }
```

#### Cursor.next_back

Goes to the next entry from the back. Answers whether there was one. Steps from both ends can be
mixed, and meet in the middle.

```blood
pub fn Cursor.next_back(mut c: Cursor, tx: ReadTx) -> bool fails { Error }
```

#### Cursor.entry

The entry it is at, or `.None` before the first step, and after one that has found nothing.

```blood
pub fn Cursor.entry(c: Cursor, tx: ReadTx) -> Option<Entry> from { c, tx } fails { Error }
```

### Entry

A key and its value, valid until the range or the cursor they came from moves on.

```blood
pub struct Entry { pub key: [u8], pub value: [u8] }
```

### Bound

One end of a range of keys.

```blood
pub enum Bound {
    /// Every key from, or up to, the end of the table.
    Unbounded
    /// This key and those on the near side of it.
    Included { key: [u8] }
    /// Only the keys on the near side of this one.
    Excluded { key: [u8] }
}
```

## Writing

### WriteTx

The write transaction. It sees its own changes at once; nobody else sees any of them until it
commits, and then sees all of them. It must be ended with [`WriteTx.commit`](#writetxcommit) or
[`WriteTx.rollback`](#writetxrollback): a program that forgets does not compile.

A change that fails for another reason than a mistake in the call, such as a full disk, leaves the
transaction half changed. From then on everything fails with the same error, a commit included, and
all that is left to do is to end it.

```blood
pub linear struct WriteTx
```

#### WriteTx.rollback

Discards every change.

```blood
pub fn WriteTx.rollback(move tx: WriteTx) needs { std.sys.Fs }
```

#### WriteTx.version

The number of the commit this transaction builds on.

```blood
pub fn WriteTx.version(tx: WriteTx) -> u64
```

#### WriteTx.open_table

The table called `name`, or `TableNotFound`.

```blood
pub fn WriteTx.open_table(mut tx: WriteTx, name: str) -> Table fails { Error }
```

#### WriteTx.create_table

Creates a table, or fails `TableExists`.

```blood
pub fn WriteTx.create_table(mut tx: WriteTx, name: str) -> Table needs { std.sys.Fs } fails { Error }
```

#### WriteTx.ensure_table

The table called `name`, created if there is none.

```blood
pub fn WriteTx.ensure_table(mut tx: WriteTx, name: str) -> Table needs { std.sys.Fs } fails { Error }
```

#### WriteTx.drop_table

Removes a table with everything in it. Handles to it stop working.

```blood
pub fn WriteTx.drop_table(mut tx: WriteTx, name: str) fails { Error }
```

#### WriteTx.has_table

Whether there is a table called `name`.

```blood
pub fn WriteTx.has_table(tx: WriteTx, name: str) -> bool fails { Error }
```

#### WriteTx.table_names

The names of all tables, in byte order.

```blood
pub fn WriteTx.table_names(tx: WriteTx) -> Vec<str> fails { Error }
```

#### WriteTx.insert

Sets `key` to `value`, replacing any value it had. Answers whether the key is new.

```blood
pub fn WriteTx.insert(mut tx: WriteTx, table: Table, key: [u8], value: [u8]) -> bool needs { std.sys.Fs } fails { Error }
```

#### WriteTx.insert_new

Adds an entry, or fails `KeyExists` and changes nothing if the key has a value.

```blood
pub fn WriteTx.insert_new(mut tx: WriteTx, table: Table, key: [u8], value: [u8]) needs { std.sys.Fs } fails { Error }
```

#### WriteTx.update

Replaces the value of a key that has one. Answers false and changes nothing if it has none.

```blood
pub fn WriteTx.update(mut tx: WriteTx, table: Table, key: [u8], value: [u8]) -> bool needs { std.sys.Fs } fails { Error }
```

#### WriteTx.remove

Removes `key`. Answers whether it was there.

```blood
pub fn WriteTx.remove(mut tx: WriteTx, table: Table, key: [u8]) -> bool needs { std.sys.Fs } fails { Error }
```

#### WriteTx.clear_table

Removes every entry of a table, which is much faster than removing them one by one.

```blood
pub fn WriteTx.clear_table(mut tx: WriteTx, table: Table) fails { Error }
```

#### WriteTx.get

The value of `key`, with this transaction's own changes, or `.None`.

```blood
pub fn WriteTx.get(tx: WriteTx, table: Table, key: [u8]) -> Option<[u8]> from { tx } fails { Error }
```

#### WriteTx.contains

Whether the table has an entry for `key`, with the changes of this transaction.

```blood
pub fn WriteTx.contains(tx: WriteTx, table: Table, key: [u8]) -> bool fails { Error }
```

#### WriteTx.len

How many entries the table has.

```blood
pub fn WriteTx.len(tx: WriteTx, table: Table) -> u64 fails { Error }
```

#### WriteTx.range

The entries between two bounds, in key order. The transaction cannot change while the range
is in use, so nothing is skipped or seen twice.

```blood
pub fn WriteTx.range(tx: view WriteTx, table: Table, from: Bound, to: Bound) -> Range from { tx } fails { Error }
```

#### WriteTx.iter

All entries, in key order.

```blood
pub fn WriteTx.iter(tx: view WriteTx, table: Table) -> Range from { tx } fails { Error }
```

#### WriteTx.prefix

The entries whose key starts with `prefix`, in key order.

```blood
pub fn WriteTx.prefix(tx: view WriteTx, table: Table, prefix: [u8]) -> Range from { tx } fails { Error }
```

#### WriteTx.savepoint

Marks this point of the transaction, for [`WriteTx.restore`](#writetxrestore) to go back to. Changes made so
far are written to the file, though not yet committed, so a savepoint is not free.

```blood
pub fn WriteTx.savepoint(mut tx: WriteTx) -> Savepoint needs { std.sys.Fs } fails { Error }
```

#### WriteTx.restore

Undoes every change made since `to`. The savepoint can be used again; later ones cannot, and
neither can handles to tables opened after it.

```blood
pub fn WriteTx.restore(mut tx: WriteTx, to: Savepoint) fails { Error }
```

#### WriteTx.commit

Makes the transaction's changes durable and visible, all at once. Answers the number of the
commit, or that of the commit it built on if there was nothing to store.

```blood
pub fn WriteTx.commit(move tx: WriteTx) -> u64 needs { std.sys.Fs } fails { Error }
```

#### WriteTx.commit_with

[`WriteTx.commit`](#writetxcommit) with a choice of when the changes have to be durable.

```blood
pub fn WriteTx.commit_with(move tx: WriteTx, how: Durability) -> u64 needs { std.sys.Fs } fails { Error }
```

### Savepoint

A point within a write transaction to go back to; see [`WriteTx.savepoint`](#writetxsavepoint).

```blood
pub struct Savepoint
```

### Durability

What a commit promises when it returns.

```blood
pub enum Durability {
    /// The transaction survives a crash or a power loss.
    Immediate
    /// The same promise for one flush instead of two, in about half the time if the commit is small.
    /// If the power fails before the flush returns, opening the database reads the pages of the
    /// commit, and takes it back unless all of them are there. That trusts the checksum: somebody who
    /// chooses the data and the moment of the failure could make half a commit look whole. Damage to
    /// those pages later on also takes the commit back instead of being reported, until the next one
    /// is durable. Where one flush is not enough, such as for more than 1 MiB, this uses two.
    SingleFlush
    /// The transaction is visible to everyone who begins after it, but a crash of the program or
    /// of the system takes the database back to its last durable commit. The next commit of another
    /// kind, `Database.sync` or `Database.close` makes it durable.
    Deferred
}
```

## Looking inside

### Stats

How a database uses its file, as of its newest commit.

```blood
pub struct Stats {
    /// The number of the newest commit.
    pub version: u64
    pub tables: u64
    pub page_size: u64
    /// Pages in the file, in use or free.
    pub pages: u64
    /// Pages the next write transaction may use.
    pub free_pages: u64
    /// Pages that hold data only older snapshots can reach, and become free once nobody needs
    /// those snapshots.
    pub pending_pages: u64
    /// Pages of the free-space log.
    pub log_pages: u64
    /// Open read transactions.
    pub readers: u64
    /// The commit the oldest of them reads. Pages retired since then cannot be reused.
    pub oldest_reader: Option<u64>
    /// The length of the file, which grows in steps ahead of need while it is open.
    pub file_bytes: u64
}
```

### TableStats

What one table is made of.

```blood
pub struct TableStats {
    pub entries: u64
    /// Levels from the root to the leaves; 0 for an empty table.
    pub height: u64
    pub branch_pages: u64
    pub leaf_pages: u64
    /// Values too long for a leaf, and the pages they take.
    pub long_values: u64
    pub value_pages: u64
    /// Bytes in use in the branch and leaf pages.
    pub used_bytes: u64
}
```

### Report

What [`Database.verify`](#databaseverify) went through.

```blood
pub struct Report {
    pub version: u64
    pub tables: u64
    pub entries: u64
    pub pages: u64
    pub branch_pages: u64
    pub leaf_pages: u64
    pub value_pages: u64
    pub log_pages: u64
    /// Free and pending pages together.
    pub unused_pages: u64
}
```

## Errors

### Error

Why an operation failed.

```blood
pub enum Error {
    /// The page size is not a power of two within the supported range.
    InvalidPageSize { found: u64 }
    /// A key is longer than `max_key_len` for this database.
    KeyTooLarge { len: u64, max: u64 }
    /// A value is longer than `MAX_VALUE_LEN`.
    ValueTooLarge { len: u64, max: u64 }
    /// A table name is empty or longer than `MAX_TABLE_NAME`.
    InvalidTableName
    /// No table has this name.
    TableNotFound
    /// A table with this name already exists.
    TableExists
    /// The key already has a value, and the call promised not to replace one.
    KeyExists
    /// A table handle was used outside the transaction that opened it.
    StaleTable
    /// A savepoint was used outside its transaction or after one older than it was restored.
    StaleSavepoint
    /// Another write transaction is active and the call promised not to wait.
    WriterActive
    /// Another process, or another handle in this one, has the database open.
    Locked
    /// There is no database at the path and the call did not ask to create one.
    NotFound
    /// A file already stands where a new database was to be created.
    Exists
    /// The file is not a BloodyKV database.
    NotADatabase
    /// The file was written by a format this build does not read.
    UnsupportedFormat { version: u32, features: u32 }
    /// The file is damaged. `page` is the page that failed, or 0 for the file as a whole.
    Corrupt { page: u64, damage: Damage }
    /// The disk or the quota is full. Nothing of the transaction is stored, and the handle is as good
    /// as before.
    DiskFull
    /// The operating system refused a file operation. Nothing was stored. After a failed `Sync`
    /// the handle only reads until the database is reopened.
    Io { op: IoOp, code: i32 }
    /// The platform cannot do what the engine needs, such as mapping a file.
    Unsupported { op: IoOp }
    /// The commit record may or may not have reached the disk. Reopen the database to find out: what
    /// it shows then is on the disk.
    CommitUnknown
    /// An earlier write failure left the file in doubt; the handle only reads until reopened.
    Poisoned
}
```

### Damage

What was wrong with bytes read from the database file.

```blood
pub enum Damage {
    /// Neither meta slot holds a commit that checks out.
    Meta
    /// A page's bytes do not match the checksum recorded with the reference to it.
    Checksum
    /// A page is not the kind, or not at the level, its parent says it is.
    Kind
    /// A reference points outside the file or into the meta slots.
    Reference
    /// A page's cells overrun it, overlap its slots or are out of order.
    Layout
    /// The free-space log does not replay to a consistent state.
    Space
    /// A table holds a different number of entries than its record says.
    Count
    /// The file is shorter than its newest commit says.
    Truncated
}
```

### IoOp

The file operation an [`Error.Io`](#error) came from.

```blood
pub enum IoOp { Open, Lock, Stat, Read, Write, Sync, Map, Resize }
```

## Versions and limits

### DEFAULT_PAGE_SIZE

The page size `Options` asks for unless told otherwise.

```blood
pub const DEFAULT_PAGE_SIZE: u64 = 4096
```

### FORMAT_VERSION

The on-disk format this build writes, and the only one it reads.

```blood
pub const FORMAT_VERSION: u32 = 1
```

### MAX_PAGE_SIZE

The largest page size a database can be created with.

```blood
pub const MAX_PAGE_SIZE: u64 = 65536
```

### MAX_TABLE_NAME

The longest table name, in bytes.

```blood
pub const MAX_TABLE_NAME: u64 = 255
```

### MAX_VALUE_LEN

The longest value, in bytes.

```blood
pub const MAX_VALUE_LEN: u64 = 0xffff_ffff
```

### MIN_PAGE_SIZE

The smallest page size a database can be created with.

```blood
pub const MIN_PAGE_SIZE: u64 = 4096
```

### VERSION

The version of BloodyKV, such as "0.1.0". What it promises is in docs/releases.md.

```blood
pub const VERSION: str = "0.1.0"
```

### max_key_len

The longest key a database with this page size accepts.

```blood
pub fn max_key_len(page_size: u64) -> u64
```
