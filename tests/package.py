"""Adds the package to a new project, like somebody who wants to use it, and runs the program in README.md there.

Usage: python3 tests/package.py github:OWNER/REPOSITORY@TAG_OR_COMMIT
"""
import pathlib
import re
import subprocess
import sys
import tempfile

README = pathlib.Path(__file__).resolve().parent.parent / "README.md"


def run(*command: str, where: pathlib.Path) -> str:
    done = subprocess.run(command, cwd=where, capture_output=True, text=True)
    if done.returncode:
        sys.exit(f"{' '.join(command)}\n{done.stdout}{done.stderr}")
    return done.stdout


def main() -> None:
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    # The program, and below it what it prints. GitHub does not know Blood, so it is marked as Rust to get colors.
    program, output = re.search(r"^```rust\n(namespace app\n.*?)^```\n\n```text\n(.*?)^```$", README.read_text(encoding="utf-8"), re.M | re.S).groups()
    with tempfile.TemporaryDirectory() as temp:
        project = pathlib.Path(temp) / "app"
        run("blood", "new", "app", where=project.parent)
        run("blood", "pkg", "add", sys.argv[1], "--caps", "Fs", where=project)
        (project / "main.blood").write_text(program, encoding="utf-8")
        printed = run("blood", "run", where=project)
        if printed != output:
            sys.exit(f"the program in README.md does not print what it says there, but\n{printed}")
    print(f"ok: {sys.argv[1]}")


if __name__ == "__main__":
    main()
