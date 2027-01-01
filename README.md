# BloodyKV

An embedded, transactional key-value storage engine written in
[Blood](https://github.com/anomalyco/blood).

BloodyKV keeps ordered binary keys and values in one file. It is built around a
copy-on-write B+Tree: readers work on immutable snapshots without blocking the
writer, and a commit becomes visible atomically or not at all.

> **Status: pre-alpha.** The file format and the API still change. Do not store
> data you cannot recreate.

## Documents

- [ARCHITECTURE.md](ARCHITECTURE.md): how it works and why it is safe
- [FORMAT.md](FORMAT.md): every byte of the file
- [ROADMAP.md](ROADMAP.md): what is done, what is next, and what it takes
- [docs/decisions.md](docs/decisions.md): what was decided, and instead of what
- [docs/testing.md](docs/testing.md): how it is tested, and what is not covered
- [docs/blood.md](docs/blood.md): what the language offers and where it limits us

## License

[MIT](LICENSE)
