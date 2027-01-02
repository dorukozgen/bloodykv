# What Blood offers a storage engine

BloodyKV is pinned to Blood 0.0.30 (`c28f0905`, released 2026-12-31) in
[`workspace.blood`](../workspace.blood). Blood is pre-alpha and changes without
backward compatibility, so nothing here was assumed from other languages: every
row was tried with a small program or is exercised by this repository's tests, on
Linux 7.0 x86-64 with Clang 21.

## What works

| Need | In Blood 0.0.30 | Used for |
|---|---|---|
| Memory | `Vec`, `Box` and `Bytes` with one owner each; no garbage collector and no hidden reference counts | page buffers, kept and reused between transactions |
| Ownership | moves, borrows and `linear` types, checked at compile time; a slice carries where it came from | reads that return slices of the file; transactions that cannot be forgotten |
| Atomics | `std.sync.Atomic` for integers, with the usual orderings | the bitmap of checked pages |
| Threads | `std.tasks` with `PoolTasks`; `Mutex`, `Semaphore`, `Shared` | concurrent readers, the queue of writers |
| Positional file I/O | `Fs.read_at`, `Fs.write_at` | all writes |
| Flushing | `Fs.sync` with `Ordered` (`fdatasync` on Linux, `F_BARRIERFSYNC` on macOS) and `Stable` (`fsync`, `F_FULLFSYNC`); `Fs.sync_dir_os` | the commit protocol, durable creation |
| Locking | `Fs.lock`, an advisory lock on the whole file | one handle at a time |
| Mapping | `Fs.mmap_ro_fd`, read-only, of the whole file as it is | all reads |
| Errors | typed, listed in a function's signature, and checked | `Error` |
| Traits and generics | compiled separately for each use | one tree for all sources of pages |
| Hashing | `std.hash.xxh64`: 10 GB/s here, 400 ns for 4 KiB | page checksums |
| Testing | tests with seeds, in-memory file systems, layers that wrap a service | replacing the disk underneath the engine |
| Model checking | the `verify` package | the commit protocol and the rule for reusing pages |
| C ABI | `@export` with `--emit cdylib` and `staticlib`, and a generated header | the [C interface](c.md) |
| Handles for C | `std.hot` keeps values behind numbers, and notices numbers that are stale, made up or of another type | the same |

## What does not, and what follows from it

**A mapping cannot be larger than the file, and is private.** `Fs.mmap_ro_fd` maps
the file's current length with `MAP_PRIVATE`. Reserving address space for a file to
grow into, as LMDB does, is not possible. Transactions therefore own their
mappings and take a new one when the file has outgrown them. Whether a private
mapping shows later writes is unspecified in POSIX. It does on Linux, which the
test "a reader keeps its snapshot while writers go on: on the host" depends on; on
every other system the engine makes a mapping at least as new as the snapshot.

**No slices over foreign memory.** Code outside the standard library cannot turn an
address into a slice, so even a mapping made through foreign calls could not be read
without copying. This is the main reason there are no foreign calls.

**Slices cannot leave `Shared.with`.** What a reference-counted value holds can only be
used inside a callback. A transaction can thus not lend out a mapping that several
transactions share, which is the other half of the reason why each has its own.

**A linear value can be lent to threads, but not moved into them.** `par_map` and `fork` may
borrow a `Database` or a `ReadTx` from around them, if the value outlives them. A thread that
needs a handle of its own gets it from `db.share()`.

**A deferred close and a live range do not mix.** In

```blood
let tx = db.begin_read()?
defer ReadTx.close(move tx)
let all = tx.iter(table)?
while all.next()? is .Some(e) { }
```

the `?` in the loop would close the transaction while `all` still refers to it, and the
compiler refuses it. Code inside `db.read { mut tx => .. }`, or in a function that takes the
transaction as a parameter, is not affected.

**Traits cannot do I/O.** Trait methods may not use services such as `Fs`. Reading pages
from a mapping is not a service call, so `PageSource` can be a trait; with positional reads
it could not.

**What borrows cannot wait for the next call from C.** `std.hot` only keeps values that own all they consist
of. Transactions do, ranges do not.

**Numbers for handles run out.** There are 65,535 places for values behind numbers, and each of them serves
1,048,575 values and no more. Together that is enough for 68 thousand million, which a server with 100,000
transactions a second reaches in eight days. So the C interface uses the places of its transactions again and
tells them apart by a number of its own.

**A trap in a function for C answers 0**, or whatever 0 stands for. It ends the call and not the program, but
skips every `defer`. What the call had taken out of `std.hot` is lost.

**The address sanitizer does not work with a static library**, because constants are registered twice. It does
with a shared one.

**The profiler needs performance events.** `blood profile` cannot sample where
`kernel.perf_event_paranoid` is above 2, and counts instructions only.

## Platforms

| | State |
|---|---|
| Linux x86-64 | developed and measured here; CI runs every check there |
| Linux arm64, macOS arm64 | CI runs the whole test suite there. Never measured, and not in real use. |
| Windows | not tested; Blood itself calls its support experimental |
| WebAssembly | not possible yet: files cannot be mapped. It needs a source of pages that reads them, behind the same `PageSource` trait. |

Use local file systems only. Network file systems may not keep mappings and writes in step,
may ignore locks, and differ in what a flush promises.

## Changing the version

The version is pinned in `workspace.blood`, and once more in `benchmarks/kv/package.blood`, which
is not part of the workspace. `package.lock` pins the `verify` package to the same release. To
move, run `blood toolchain use X.Y.Z`, `blood pkg update` and the whole test suite, and read the
release's upgrade notes for changes to the calls in the first table.
