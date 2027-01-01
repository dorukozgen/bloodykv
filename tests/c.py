"""Puts the C interface through a C program, and compiles and runs the example of its documentation.

Usage: python3 tests/c.py [--asan | --tsan]

The program is bindings/c/test.c, and has to call every function of the header. It runs with the static
and with the shared library. With a sanitizer it runs with the shared one only: in the static one, Blood
0.0.30 registers constants twice, which the address sanitizer does not survive.
"""
import concurrent.futures
import os
import pathlib
import platform
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
BINDING = ROOT / "bindings" / "c"
WARNINGS = ["-Wall", "-Wextra", "-Wpedantic", "-Werror"]
# The names of each sanitizer for Clang and for the file with its runtime.
SANITIZERS = {"--asan": ("address,undefined", "asan"), "--tsan": ("thread", "tsan")}


def run(*command: object, **options: object) -> str:
    try:
        done = subprocess.run([str(c) for c in command], capture_output=True, text=True, **options)
    except subprocess.TimeoutExpired:
        sys.exit(f"{command[0]} hangs")
    if done.returncode:
        sys.exit(f"{' '.join(str(c) for c in command)}\n{done.stdout}{done.stderr}")
    return done.stdout


def version() -> str:
    """The version of the engine, which the library has to have as well."""
    found = [re.search(r'^    version: "(.+)"$', p.read_text(), re.M)[1] for p in (ROOT / "package.blood", BINDING / "package.blood")]
    if found[0] != found[1]:
        sys.exit(f"the engine has version {found[0]}, and the C interface {found[1]}")
    return found[0]


def check_header() -> None:
    """The header has to be good C and C++, and the program has to call every function of it."""
    header = BINDING / "bloodykv.h"
    for compiler, language in (("cc", "c99"), ("cc", "c11"), ("c++", "c++11"), ("c++", "c++20")):
        run(compiler, f"-std={language}", *WARNINGS, "-x", "c++" if "+" in language else "c", "-fsyntax-only", "-include", header, os.devnull)
    program = (BINDING / "test.c").read_text(encoding="utf-8")
    declared = re.findall(r"^extern .*?(\w+)\(", header.read_text(encoding="utf-8"), re.M)
    unused = [name for name in declared if not re.search(rf"\b{name}\(", program)]
    if unused:
        sys.exit(f"bindings/c/test.c does not call {', '.join(unused)}")


def example() -> tuple[str, str]:
    """The program in docs/c.md, and what it says it prints."""
    text = (ROOT / "docs" / "c.md").read_text(encoding="utf-8")
    program = next(code for code in re.findall(r"^```c\n(.*?)^```$", text, re.M | re.S) if "int main(" in code)
    return program, re.search(r"^```text\n(.*?)^```$", text[text.index(program) :], re.M | re.S)[1]


def check(work: pathlib.Path, kind: str, sanitizer: str | None) -> str:
    """Builds one kind of library, and both programs with it."""
    library = work / kind / ("libbloodykv" + (".a" if kind == "staticlib" else ".dylib" if sys.platform == "darwin" else ".so"))
    (library.parent / "files").mkdir(parents=True)
    options = [sanitizer] if sanitizer else []
    run("blood", "build", "bloodykv_c", "--emit", kind, *options, "--rt-prefix", "bkv", "-o", library, cwd=ROOT)
    compiler = ["cc", *WARNINGS, "-I", BINDING, "-O1", "-g"]
    linking = [library, "-pthread", f"-Wl,-rpath,{library.parent}"]
    if sanitizer:
        # The library expects the program to bring Clang's shared runtime along.
        compiler[0] = "clang"
        checks, name = SANITIZERS[sanitizer]
        runtime = run("clang", f"-print-file-name=libclang_rt.{name}-{platform.machine()}.so").strip()
        linking += ["-DSANITIZED", f"-fsanitize={checks}", "-shared-libsan", f"-Wl,-rpath,{pathlib.Path(runtime).parent}"]

    code, output = example()
    (library.parent / "example.c").write_text(code, encoding="utf-8")
    run(*compiler, "-std=c11", "-o", library.parent / "example", library.parent / "example.c", *linking)
    printed = run(library.parent / "example", cwd=library.parent)
    if printed != output:
        sys.exit(f"the example in docs/c.md does not print what it says, but:\n{printed}")

    run(*compiler, "-std=gnu11", "-o", library.parent / "test", BINDING / "test.c", *linking)
    # It takes a few seconds, unless a call waits for something that never happens.
    return run(library.parent / "test", library.parent / "files", version(), timeout=60)


def main() -> None:
    sanitizer = sys.argv[1] if len(sys.argv) > 1 else None
    if sanitizer not in (None, *SANITIZERS):
        sys.exit(__doc__)
    check_header()
    with tempfile.TemporaryDirectory() as temp, concurrent.futures.ThreadPoolExecutor() as pool:
        kinds = ["cdylib"] if sanitizer else ["staticlib", "cdylib"]
        for said in pool.map(lambda kind: check(pathlib.Path(temp), kind, sanitizer), kinds):
            print(said, end="")


if __name__ == "__main__":
    main()
