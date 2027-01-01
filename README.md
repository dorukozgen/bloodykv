# BloodyKV

An embedded, transactional key-value storage engine written in
[Blood](https://github.com/anomalyco/blood).

BloodyKV keeps ordered binary keys and values in one file. It is built around a
copy-on-write B+Tree: readers work on immutable snapshots without blocking the
writer, and a commit becomes visible atomically or not at all.

> **Status: pre-alpha.** The file format and the API still change. Do not store
> data you cannot recreate.

Development happens in pull requests against `main`. The architecture, the file
format and the roadmap land with the first one.

## License

[MIT](LICENSE)
