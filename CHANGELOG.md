# Changelog

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).
[Releases](docs/releases.md) says what the versions promise.

## Unreleased

### Added

- `ReadTx.cursor` and `Cursor`, which go over entries as a range does, but borrow nothing: a cursor can be kept next to
  things that change, and is given its transaction at every step.

### Changed

- `ReadTx.open_table` only reads the transaction, so tables can be opened while a range or a value of it is in use.
- The repository moved to [bloodydb/bloodykv](https://github.com/bloodydb/bloodykv). The former address leads there,
  for browsers as well as for packages that depend on `github:dorukozgen/bloodykv`.

### Fixed

- If the free space turns out to be inconsistent right after a commit has reached the disk, the answer is
  `CommitUnknown`, and no longer `Corrupt`, which means that nothing was stored.

## 0.1.0 - 2027-01-02

### Added

- Named tables of ordered binary keys and values in one file.
- Read transactions on snapshots, and one write transaction at a time.
- Immediate, single-flush and deferred commits, savepoints, and transactions larger than their memory
  budget.
- Ranges and prefixes from both ends.
- Verification, statistics and compact copies.
- A command-line tool, a guide and examples.
- A C interface, as a static or a shared library with a generated header.
- A benchmark suite that runs the same workloads on LMDB, redb, SQLite and SurrealKV.
- File format version 1.
