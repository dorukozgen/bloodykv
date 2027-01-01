# Roadmap

Each phase has to meet its criteria before the next one counts as begun. A known failure that could
lose or damage data stops everything else.

| Phase | State |
|---|---|
| [0. Research and feasibility](#phase-0-research-and-feasibility) | done |
| [1. Storage foundation](#phase-1-storage-foundation) | done |
| [2. B+Tree](#phase-2-btree) | done |
| [3. Transactions and durability](#phase-3-transactions-and-durability) | done |
| [4. Snapshots and concurrency](#phase-4-snapshots-and-concurrency) | done |
| [5. Developer experience](#phase-5-developer-experience) | in progress |
| [6. Performance](#phase-6-performance) | in progress |
| [7. Ecosystem](#phase-7-ecosystem) | in progress |
| [Production readiness](#production-readiness) | planned |

## Phase 0: research and feasibility

- [x] The compiler version is pinned and every capability the design needs was tried:
      [docs/blood.md](docs/blood.md).
- [x] Decisions are recorded with their alternatives: [docs/decisions.md](docs/decisions.md).

## Phase 1: storage foundation

- [x] The format is specified down to the byte: [FORMAT.md](FORMAT.md). A reader written from it, in
      another language and without the engine's code, finds the same entries in every database.
- [x] No corrupted byte in a page, a meta slot or the free-space log goes unnoticed or causes a trap.
- [x] The allocator never hands out a page twice, never frees one twice, and its log replays to the
      same state, over random histories.

## Phase 2: B+Tree

- [x] Random edits agree with a sorted list for short, long, prefixed and arbitrary keys.
- [x] Every tree invariant holds after every round of edits.
- [x] Keys added in order fill their pages to more than 90 percent.

## Phase 3: transactions and durability

- [x] A power loss after any disk operation leaves a database that opens, verifies and holds a
      committed state no older than the last one promised.
- [x] Every disk operation can fail, and the error says truthfully what became of the transaction.
- [x] Savepoints and transactions larger than their memory budget agree with the reference.
- [x] What a database shows when it is opened after a failed flush is on the disk.

## Phase 4: snapshots and concurrency

- [x] Readers on several threads see only whole transactions while a writer runs.
- [x] Pages an old reader needs are kept, and reused once it is gone.
- [x] The commit protocol and the rule for reusing pages hold in every state of a model, also when
      a flush fails.

## Phase 5: developer experience

- [x] Named tables, ranges from both ends, prefixes, savepoints, statistics, verification.
- [x] A command-line tool to inspect, check and compact a database.
- [x] A guide and examples whose code is compiled and run by the tests.
- [x] A reference for the whole API, generated from the source: [docs/api.md](docs/api.md).
- [ ] Compacting a database in place. Today it is copied into a new file.

## Phase 6: performance

- [x] A benchmark suite that runs the same workloads on other engines:
      [benchmarks/README.md](benchmarks/README.md).
- [x] Commits with a single flush, as an option. They pass the same tests as the others, and take
      about half the time if they are small.
- [ ] Commits from several threads that share a flush. Today they wait for each other, and each flushes for
      itself.
- [ ] Loading sorted data straight into full pages.
- [ ] Results for databases several times larger than memory, and with cold caches.
- [ ] Results on a machine with nothing else to do, with confidence intervals.

## Phase 7: ecosystem

- [x] A C interface with opaque handles and explicit ownership: [docs/c.md](docs/c.md). A C program
      calls every function, rightly and wrongly, on several threads and under sanitizers.
- [ ] Ranges for C that are as fast as the engine's. Each step looks for its place again today, and takes
      about seven times as long.
- [ ] Bindings for other languages on top of it.
- [x] Continuous tests on arm64 and on macOS.
- [x] Versions that promise something, and releases that CI builds and tries before it publishes them:
      [docs/releases.md](docs/releases.md).
- [ ] A page source for WebAssembly, where files cannot be mapped.

## Production readiness

Not a phase but a judgement that needs evidence nobody can produce in a few weeks:

- power cut on real hardware, many times, on several file systems;
- long runs under load, and the same with memory and disk nearly full;
- use by real applications, and what they find;
- a review of how damaged and hostile files are handled, by someone who did not write it;
- a stable version of Blood to build on.

## Later, perhaps

Online backup, encryption, compression, replication, several processes on one file, and higher-level
engines for documents or graphs. None of them may complicate the core before the core is done.
