"""Builds the archive of a release for this machine, and tries it out.

Usage: python3 tools/archive.py DIR

Writes `bloodykv-VERSION-PLATFORM.tar.gz` to DIR, with the command-line tool and the C library. Then it
unpacks the archive somewhere else and uses it like somebody who has downloaded it: the tool has to say
its version, store something and find it again, and the example of docs/c.md has to work with both kinds
of library.
"""
import gzip
import io
import os
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
PLATFORMS = {
    ("Linux", "x86_64"): "linux-x64",
    ("Linux", "aarch64"): "linux-arm64",
    ("Darwin", "arm64"): "macos-arm64",
}
SHARED = "libbloodykv.dylib" if sys.platform == "darwin" else "libbloodykv.so"
# The newest glibc that a program may need, as docs/releases.md says.
GLIBC = (2, 34)


def run(*command: object, **options: object) -> str:
    done = subprocess.run([str(c) for c in command], capture_output=True, text=True, **options)
    if done.returncode:
        sys.exit(f"{' '.join(str(c) for c in command)}\n{done.stdout}{done.stderr}")
    return done.stdout


def version() -> str:
    return re.search(r'^    version: "(.+)"$', (ROOT / "package.blood").read_text(encoding="utf-8"), re.M)[1]


def fill(tree: pathlib.Path) -> None:
    """Puts everything into `tree` that belongs into the archive."""
    for name in ("bin", "lib", "include"):
        (tree / name).mkdir(parents=True)
    options = {"cwd": ROOT, "env": dict(os.environ)}
    if sys.platform == "linux":
        # Otherwise only processors with AVX2 could run it. The oldest Mac with Apple silicon is the default there.
        options["env"]["BLOOD_CPU"] = "generic"
    run("blood", "build", "bloodykv_cli.main", "--release", "-o", tree / "bin" / "bloodykv", **options)
    for kind, name in (("staticlib", "libbloodykv.a"), ("cdylib", SHARED)):
        run("blood", "build", "bloodykv_c", "--release", "--emit", kind, "--rt-prefix", "bkv", "-o", tree / "lib" / name, **options)
    if sys.platform == "darwin":
        # Otherwise programs would look for the library where it was built.
        run("install_name_tool", "-id", f"@rpath/{SHARED}", tree / "lib" / SHARED)
    shutil.copy(ROOT / "bindings" / "c" / "bloodykv.h", tree / "include")
    shutil.copy(ROOT / "LICENSE", tree)
    # The programs have parts of Blood's standard library in them.
    toolchain = pathlib.Path(shutil.which("blood")).resolve().parent
    (tree / "licenses" / "blood").mkdir(parents=True)
    for name in ("LICENSE", "THIRD-PARTY-NOTICES.md", "UNICODE-LICENSE.txt"):
        shutil.copy(toolchain / name, tree / "licenses" / "blood")


def pack(tree: pathlib.Path, target: pathlib.Path) -> None:
    """An archive that depends on nothing but its contents and the time of the commit."""
    when = int(run("git", "log", "-1", "--format=%ct", cwd=ROOT))
    plain = io.BytesIO()
    with tarfile.open(fileobj=plain, mode="w") as tar:
        for path in [tree, *sorted(tree.rglob("*"))]:
            entry = tar.gettarinfo(path, str(path.relative_to(tree.parent)))
            entry.uid = entry.gid = 0
            entry.uname = entry.gname = ""
            entry.mtime = when
            entry.mode = 0o755 if path.is_dir() or path.parent.name == "bin" else 0o644
            if path.is_file():
                with path.open("rb") as content:
                    tar.addfile(entry, content)
            else:
                tar.addfile(entry)
    target.write_bytes(gzip.compress(plain.getvalue(), 9, mtime=when))


def try_out(archive: pathlib.Path, name: str) -> None:
    with tempfile.TemporaryDirectory() as temp:
        work = pathlib.Path(temp)
        with tarfile.open(archive) as tar:
            tar.extractall(work, filter="data")
        tree = work / name
        tool = tree / "bin" / "bloodykv"
        said = run(tool, "--version")
        if said.split()[:2] != ["bloodykv", version()]:
            sys.exit(f"the tool says it is {said!r}")
        file = work / "app.bkv"
        run(tool, "put", file, "users", "user:1", "Alice")
        if run(tool, "get", file, "users", "user:1") != "Alice\n" or not run(tool, "verify", file).startswith("ok:"):
            sys.exit("the tool did not find what it had stored")

        text = (ROOT / "docs" / "c.md").read_text(encoding="utf-8")
        program = next(code for code in re.findall(r"^```c\n(.*?)^```$", text, re.M | re.S) if "int main(" in code)
        output = re.search(r"^```text\n(.*?)^```$", text[text.index(program) :], re.M | re.S)[1]
        (work / "example.c").write_text(program, encoding="utf-8")
        lib = tree / "lib"
        for kind, linking in {"static": [lib / "libbloodykv.a"], "shared": ["-L", lib, "-lbloodykv", f"-Wl,-rpath,{lib}"]}.items():
            (work / kind).mkdir()
            run("cc", "-I", tree / "include", "-o", work / kind / "example", work / "example.c", *linking, "-pthread")
            if run(work / kind / "example", cwd=work / kind) != output:
                sys.exit(f"the example of docs/c.md does not work with the {kind} library")

        if sys.platform == "linux":
            for path in (tool, tree / "lib" / SHARED):
                needed = max(tuple(int(n) for n in v.split(".")) for v in re.findall(r"GLIBC_(\d+\.\d+)", run("objdump", "-T", path)))
                if needed > GLIBC:
                    sys.exit(f"{path.name} needs glibc {needed[0]}.{needed[1]}, which is newer than docs/releases.md says")


def main() -> None:
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    where = PLATFORMS.get((platform.system(), platform.machine())) or sys.exit("there are no archives for this kind of machine")
    target = pathlib.Path(sys.argv[1])
    target.mkdir(parents=True, exist_ok=True)
    name = f"bloodykv-{version()}-{where}"
    with tempfile.TemporaryDirectory() as temp:
        fill(pathlib.Path(temp) / name)
        pack(pathlib.Path(temp) / name, target / f"{name}.tar.gz")
    try_out(target / f"{name}.tar.gz", name)
    print(f"ok: {name}.tar.gz, {(target / f'{name}.tar.gz').stat().st_size / 1024:,.0f} KiB")


if __name__ == "__main__":
    main()
