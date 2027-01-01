"""Opens databases that released versions have written, with the version at hand.

Usage: python3 tests/golden.py                   try each of them
       python3 tests/golden.py --write VERSION   add some of this version, as tools/release.py does

`tests/golden/VERSION` has databases of that release, packed, and a list of what each holds. Every later
version has to find the same in them, and to be able to go on with them. If a release changes the file
format and no longer reads an older one, this is where it shows.
"""
import gzip
import pathlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import format as reader  # noqa: E402  (tests/format.py, which reads the file format without the engine)

ROOT = pathlib.Path(__file__).resolve().parent.parent
GOLDEN = ROOT / "tests" / "golden"
# How many databases to choose from.
SAMPLES = 150


def build(entry: str, target: pathlib.Path) -> pathlib.Path:
    subprocess.run(["blood", "build", entry, "-o", target], cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
    return target


def write(version: str) -> None:
    """Keeps a few samples, the smaller the better, that have everything between them that a file can have."""
    with tempfile.TemporaryDirectory() as temp:
        work = pathlib.Path(temp)
        tool = build("bloodykv_cli.main", work / "bloodykv")
        subprocess.run([build("bloodykv_samples.main", work / "samples"), work, str(SAMPLES)], check=True)
        missing, kept = set(reader.EVERYTHING), []
        for path in sorted(work.glob("*.bkv"), key=lambda p: p.stat().st_size):
            found = reader.check(path, tool) & missing
            if found:
                missing -= found
                kept.append(path)
            if not missing:
                break
        if missing:
            sys.exit(f"no sample has {', '.join(sorted(missing))}")
        target = GOLDEN / version
        target.mkdir(parents=True)
        for path in kept:
            for file in (path, path.with_suffix(".txt")):
                (target / f"{file.name}.gz").write_bytes(gzip.compress(file.read_bytes(), 9, mtime=0))
    size = sum(file.stat().st_size for file in target.iterdir())
    print(f"tests/golden/{version}: {len(kept)} databases, {size / 1024:,.0f} KiB")


def ask(tool: pathlib.Path, *args: object) -> str:
    done = subprocess.run([str(a) for a in (tool, *args)], capture_output=True, check=False)
    if done.returncode:
        sys.exit(f"{' '.join(str(a) for a in args[:3])}: {done.stderr.decode().strip()}")
    return done.stdout.decode()


def unescape(text: str) -> str:
    """What the tool printed, in hexadecimal like in the lists."""
    parts = re.findall(r"\\x([0-9a-f]{2})|\\(\\)|([^\\])", text)
    return "".join(hexa or (backslash or plain).encode().hex() for hexa, backslash, plain in parts)


def try_one(tool: pathlib.Path, packed: pathlib.Path, work: pathlib.Path) -> None:
    file = work / f"{packed.parent.name}-{packed.stem}"
    file.write_bytes(gzip.decompress(packed.read_bytes()))
    lines = gzip.decompress(packed.with_name(packed.name.replace(".bkv.", ".txt.")).read_bytes()).decode().splitlines()
    expected: dict[str, list[str]] = {}
    for line in lines:
        table, entry = line.split("\t", 1)
        expected.setdefault(table, []).append(entry)
    if f" {len(lines)} entries," not in ask(tool, "verify", file):
        sys.exit(f"{packed.relative_to(GOLDEN)}: has another number of entries than when it was written")
    for table, entries in expected.items():
        found = ["\t".join(unescape(part) for part in line.split("\t")) for line in ask(tool, "scan", file, table).splitlines()]
        if found != entries:
            sys.exit(f"{packed.relative_to(GOLDEN)}: table {table} has other entries than when it was written")
    ask(tool, "put", file, "added later", "key", "value")
    ask(tool, "verify", file)
    if ask(tool, "get", file, "added later", "key") != "value\n":
        sys.exit(f"{packed.relative_to(GOLDEN)}: cannot be written to any more")


def main() -> None:
    if sys.argv[1:2] == ["--write"] and len(sys.argv) == 3:
        write(sys.argv[2])
        return
    files = sorted(GOLDEN.glob("*/*.bkv.gz"))
    with tempfile.TemporaryDirectory() as temp:
        work = pathlib.Path(temp)
        tool = build("bloodykv_cli.main", work / "bloodykv")
        for packed in files:
            try_one(tool, packed, work)
    print(f"ok: {len(files)} databases of {len({f.parent for f in files})} releases")


if __name__ == "__main__":
    main()
