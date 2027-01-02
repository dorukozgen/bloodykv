# Releases

- [What a version promises](#what-a-version-promises)
- [Which versions go together](#which-versions-go-together)
- [What is in a release](#what-is-in-a-release)
- [Making a release](#making-a-release)

## What a version promises

Versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html). Until 1.0, that means:

- **A patch release** (0.1.0 to 0.1.1) has fixes. It does not change the API, the C interface or the file format.
- **A minor release** (0.1.1 to 0.2.0) may add, change and remove things. The [changelog](../CHANGELOG.md) lists
  them, and says what there is to do about those that programs or databases have to follow.

From 1.0 on, only a major release may change or remove something.

This goes for what the [API reference](api.md) and [`bloodykv.h`](../bindings/c/bloodykv.h) declare, for the
commands of the command-line tool, their exit status and what they print when they succeed, and for the file
format. It does not go for the text of error messages, for speed, and for what is in `tests/` and `tools/`.

Only the newest release gets fixes.

### The file format

The format has a number of its own, which is [in every file](../FORMAT.md#meta-slots). Versions of the engine
with the same number open each other's databases. With any other number, opening fails with
`UnsupportedFormat` and leaves the file as it is. A release that changes the format says in the changelog how
databases get across.

[`tests/golden/`](../tests/golden/) has databases written by each release. Every later version is tested with
them.

## Which versions go together

| BloodyKV | File format | Blood |
|---|---|---|
| 0.1.0 | 1 | 0.0.30 |

Blood changes from version to version too. Others than the one in the table may work, but are not tested.

Programs can ask for the first two: they are `bloodykv.VERSION` and `bloodykv.FORMAT_VERSION`, `bkv_version` in
C, and what `bloodykv --version` prints. Between releases, `main` has the number of the last one.

## What is in a release

A release is the tag `vX.Y.Z`, which is all that Blood needs:

```sh
blood pkg add github:bloodydb/bloodykv@vX.Y.Z --caps Fs
```

Its page has archives with the command-line tool and the [C library](c.md), for those who do not use Blood:

| Archive | Runs on |
|---|---|
| `linux-x64` | every x86-64 processor, glibc 2.34 or newer |
| `linux-arm64` | arm64, glibc 2.34 or newer |
| `macos-arm64` | Apple silicon, macOS 15 or newer |

`blood build` makes programs for processors with AVX2 unless told otherwise. Those in the archives do without, so
what you build yourself may be faster. Apple has not checked the programs for macOS, which therefore does not run
them if a browser has downloaded them. `gh release download vX.Y.Z --repo bloodydb/bloodykv` gets them as well.

`SHA256SUMS` shows whether a download is complete. That an archive was built by the workflow of this repository,
and from which commit, can be checked with the [GitHub CLI](https://cli.github.com):

```sh
sha256sum --check --ignore-missing SHA256SUMS
gh attestation verify bloodykv-X.Y.Z-linux-x64.tar.gz --repo bloodydb/bloodykv
```

0.1.0 is from before the repository moved here, and GitHub still has its signature under the former owner. To check
it, replace `--repo bloodydb/bloodykv` with
`--owner dorukozgen --signer-workflow dorukozgen/bloodykv/.github/workflows/release.yml`.

## Making a release

1. Whoever changes something that users can notice adds it to `Unreleased` in the changelog, in the same pull
   request.
2. `python3 tools/release.py minor` or `patch`, on `main`, makes the branch `release/X.Y.Z` with one commit. It has
   the new version everywhere, a heading and the date in the changelog, a row in the table above, and databases for
   `tests/golden/`. It refuses to make a patch release if the last release had another file format or another
   version of Blood, or if the commits since then have a feature or a breaking change.
3. Open a pull request for the branch. There, the archives are built and tried out as well, and the package is
   added to a new project.
4. Merge it. As soon as CI has passed on `main`, the [release workflow](../.github/workflows/release.yml) does the
   same again, and publishes the archives together with the tag.

To have somebody confirm the last step, add reviewers to the environment `release` in the settings of the
repository.

A release never changes after that. If something is wrong with it, the next one fixes it. If the workflow fails
before there is a tag, delete the draft it may have left, and run it again.
