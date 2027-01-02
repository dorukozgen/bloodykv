"""Makes the commit for a release, and checks that everything agrees on the version. See docs/releases.md.

Usage: python3 tools/release.py WHICH       commit a release on a branch of its own; WHICH is minor, patch or
                                            a version such as 1.0.0
       python3 tools/release.py --check     fail if the files of the repository do not agree
       python3 tools/release.py --status    for the workflow: the version, and whether it is to be published
       python3 tools/release.py --notes     for the workflow: what the page of the release says
"""
import datetime
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
REPOSITORY = "bloodydb/bloodykv"
VERSION = r"\d+\.\d+\.\d+"
# The files with the version, and the line it is in.
PLACES = {
    "package.blood": '    version: "{}"\n',
    "src/version.blood": 'pub const VERSION: str = "{}"\n',
    "bindings/c/status.blood": 'pub fn version() -> std.ffi.CStr {{ c"{}" }}\n',
}
TABLE = "| BloodyKV | File format | Blood |\n|---|---|---|\n"
# What the README says until there is a release, and then.
UNRELEASED = ("Add the package to yours. There are no releases yet, so pin a commit:", "Add the package to yours:")


def read(name: str) -> str:
    return (ROOT / name).read_text(encoding="utf-8")


def replace(name: str, old: str, new: str) -> None:
    """Replaces the first `old` in a file."""
    text = read(name)
    if old not in text:
        sys.exit(f"{name} does not have {old.strip()!r}")
    (ROOT / name).write_text(text.replace(old, new, 1), encoding="utf-8")


def find(pattern: str, name: str) -> str:
    found = re.search(pattern, read(name), re.M)
    return found[1] if found else sys.exit(f"{name} does not have {pattern!r}")


def run(*command: str) -> str:
    done = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
    if done.returncode:
        sys.exit(f"{' '.join(command)}\n{done.stdout}{done.stderr}")
    return done.stdout.strip()


def current() -> str:
    return find(rf'^    version: "({VERSION})"$', "package.blood")


def row(version: str) -> str:
    """What docs/releases.md says about this version."""
    file_format = find(r"^pub const FORMAT_VERSION: u32 = (\d+)$", "src/storage/meta.blood")
    return f"| {version} | {file_format} | {find(r'toolchain: "(.+)"', 'workspace.blood')} |\n"


def sections() -> list[tuple[str, str]]:
    """The headings of the changelog and what is below them, the newest first."""
    return [(s.partition("\n")[0], s.partition("\n")[2].strip()) for s in re.split(r"^## ", read("CHANGELOG.md"), flags=re.M)[1:]]


def released() -> list[str]:
    """Every version in the changelog, the newest first."""
    return [heading.split(" - ")[0] for heading, _ in sections()[1:]]


def order(version: str) -> tuple[int, ...]:
    return tuple(int(n) for n in version.split("."))


def check() -> None:
    version, wrong = current(), []
    for name, line in PLACES.items():
        if line.format(version) not in read(name):
            wrong.append(f"{name} does not have {line.format(version).strip()!r}")
    headings = [heading for heading, _ in sections()]
    if headings[:1] != ["Unreleased"] or not all(re.fullmatch(rf"{VERSION} - \d{{4}}-\d\d-\d\d", h) for h in headings[1:]):
        sys.exit("the headings in CHANGELOG.md have to be `Unreleased`, and then `X.Y.Z - YYYY-MM-DD`")
    versions = released()
    if versions != sorted(set(versions), key=order, reverse=True):
        wrong.append("the versions in CHANGELOG.md are out of order")
    if versions:
        if versions[0] != version:
            wrong.append(f"package.blood has version {version}, and CHANGELOG.md {versions[0]}")
        if f"bloodykv@v{version} " not in read("README.md"):
            wrong.append(f"README.md does not say how to get {version}")
        if TABLE + f"| {version} | " not in read("docs/releases.md"):
            wrong.append(f"docs/releases.md does not have {version} on top of its table")
    if wrong:
        sys.exit("\n".join(wrong))


def prepare(which: str) -> None:
    check()
    old, versions = current(), released()
    major, minor, patch = order(old)
    new = {"minor": f"{major}.{minor + 1}.0", "patch": f"{major}.{minor}.{patch + 1}"}.get(which, which)
    if not re.fullmatch(VERSION, new):
        sys.exit(__doc__)
    if run("git", "status", "--porcelain"):
        sys.exit("there are changes that are not committed")
    run("git", "fetch", "--tags", "origin", "main")
    if run("git", "rev-parse", "HEAD") != run("git", "rev-parse", "origin/main"):
        sys.exit("this is not the newest commit of `main` on GitHub")
    if not sections()[0][1]:
        sys.exit("CHANGELOG.md has nothing under `Unreleased`")
    if not versions and which != new:
        sys.exit(f"there is no release yet, so say a version, such as {old}")
    if versions:
        if order(new) <= order(old):
            sys.exit(f"{new} is not newer than {old}")
        if order(new)[:2] == (major, minor):
            commits = run("git", "log", "--format=%s", f"v{old}..HEAD").splitlines()
            more = [c for c in commits if re.match(r"feat\b|\w+(\(.+?\))?!:", c)]
            if row(old) not in read("docs/releases.md"):
                more.append("another file format, or another version of Blood")
            if more:
                sys.exit("\n  ".join(["this is more than a patch release may have:", *more]))

    run("git", "switch", "--create", f"release/{new}")
    for name, line in PLACES.items():
        replace(name, line.format(old), line.format(new))
    replace("CHANGELOG.md", "## Unreleased\n", f"## Unreleased\n\n## {new} - {datetime.date.today()}\n")
    replace("docs/releases.md", TABLE, TABLE + row(new))
    if versions:
        replace("README.md", f"bloodykv@v{old} ", f"bloodykv@v{new} ")
    else:
        replace("README.md", "bloodykv@COMMIT ", f"bloodykv@v{new} ")
        replace("README.md", *UNRELEASED)
    run(sys.executable, "tools/api.py")
    run(sys.executable, "tests/golden.py", "--write", new)
    check()
    run("git", "add", "--all")
    run("git", "commit", "--message", f"chore(release): {new}")
    print(f"The branch release/{new} has the commit. Once it is merged and CI has passed, {new} is published.")


def status() -> None:
    check()
    version = current()
    publish = version in released() and not run("git", "ls-remote", "--tags", "origin", f"refs/tags/v{version}")
    if publish and sections()[0][1]:
        sys.exit(f"{version} is not published yet, and CHANGELOG.md has changes that are not part of it")
    print(f"version={version}\npublish={str(publish).lower()}")


def notes() -> None:
    version = current()
    text = next((text for heading, text in sections() if heading.startswith(f"{version} ")), None)
    if not text:
        sys.exit(f"CHANGELOG.md says nothing about {version}")
    # On the page, a line would end wherever it does in the file.
    text = re.sub(r"(?<=\S)\n *(?!\s|[-#|>]|```)", " ", text)
    about = f"https://github.com/{REPOSITORY}/blob/v{version}/docs/releases.md"
    print(f"""{text}

### Installation

```sh
blood pkg add github:{REPOSITORY}@v{version} --caps Fs
```

The archives have the command-line tool and the C library. [Releases]({about}) says what they run on, how to check \
them, and what the version promises.""")


def main() -> None:
    options = {"--check": check, "--status": status, "--notes": notes}
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    if sys.argv[1] in options:
        options[sys.argv[1]]()
    else:
        prepare(sys.argv[1])


if __name__ == "__main__":
    main()
