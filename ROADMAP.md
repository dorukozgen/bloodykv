# Roadmap

Each phase has to meet its criteria before the next one counts as begun. A known failure that could
lose or damage data stops everything else.

| Phase | State |
|---|---|
| [0. Research and feasibility](#phase-0-research-and-feasibility) | done |
| [1. Storage foundation](#phase-1-storage-foundation) | planned |
| [2. B+Tree](#phase-2-btree) | planned |
| [3. Transactions and durability](#phase-3-transactions-and-durability) | planned |
| [4. Snapshots and concurrency](#phase-4-snapshots-and-concurrency) | planned |
| [5. Developer experience](#phase-5-developer-experience) | planned |
| [6. Performance](#phase-6-performance) | planned |
| [7. Ecosystem](#phase-7-ecosystem) | planned |
| [Production readiness](#production-readiness) | planned |

## Phase 0: research and feasibility

- [x] The compiler version is pinned and every capability the design needs was tried:
      [docs/blood.md](docs/blood.md).
- [x] Decisions are recorded with their alternatives: [docs/decisions.md](docs/decisions.md).

## Phase 1: storage foundation

- [ ] The format is specified down to the byte: [FORMAT.md](FORMAT.md).
- [ ] No corrupted byte in a page, a meta slot or the free-space log goes unnoticed or causes a trap.
- [ ] The allocator never hands out a page twice, never frees one twice, and its log replays to the
      same state, over random histories.

## Phase 2: B+Tree

- [ ] Random edits agree with a sorted list for short, long, prefixed and arbitrary keys.
- [ ] Every tree invariant holds after every round of edits.
- [ ] Keys added in order fill their pages to more than 90 percent.

## Phase 3: transactions and durability

- [ ] A power loss after any disk operation leaves a database that opens, verifies and holds a
      committed state no older than the last one promised.
- [ ] Every disk operation can fail, and the error says truthfully what became of the transaction.
- [ ] Savepoints and transactions larger than their memory budget agree with the reference.

## Phase 4: snapshots and concurrency

- [ ] Readers on several threads see only whole transactions while a writer runs.
- [ ] Pages an old reader needs are kept, and reused once it is gone.
- [ ] The commit protocol and the rule for reusing pages hold in every state of a model.

## Phase 5: developer experience

- [ ] Named tables, ranges from both ends, prefixes, savepoints, statistics, verification.
- [ ] A command-line tool to inspect, check and compact a database.
- [ ] Examples that are compiled and run by the tests.
- [ ] A reference for the whole API, and a guide to using it well.
- [ ] Compacting a database in place. Today it is copied into a new file.

## Phase 6: performance

- [ ] A benchmark suite that runs the same workloads on other engines:
      [benchmarks/README.md](benchmarks/README.md).
- [ ] Commits with a single flush, as an option. Recovery would check the pages the newest commit
      wrote, which the free-space log lists.
- [ ] Loading sorted data straight into full pages.
- [ ] Results for databases several times larger than memory, and with cold caches.
- [ ] Results on a machine with nothing else to do, with confidence intervals.

## Phase 7: ecosystem

- [ ] A C interface with opaque handles and explicit ownership, and bindings on top of it.
- [ ] Continuous tests on arm64 and on macOS.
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
