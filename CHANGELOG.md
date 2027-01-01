# Changelog

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/). Before 1.0, any
version may change the API or the file format.

## Unreleased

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

### Fixed

- A power loss could destroy a database that had been opened again after a failed flush. Opening now
  makes sure that the commit it finds is on the disk, which takes a flush.
- On a failing disk, long values and large pages of deferred commits could be read with wrong bytes in
  them. That now fails with `Corrupt`.
- Closing a handle that has stopped writing says so if deferred commits are lost.
- A transaction could still be used after one of its changes had failed half way, as on a full disk. It then
  reported damage that was not there, or stopped the program. Now everything but ending it fails with the error
  of that change.
