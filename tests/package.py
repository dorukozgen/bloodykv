"""Adds the package to a new project, like somebody who wants to use it, and runs the first example there.

Usage: python3 tests/package.py github:OWNER/REPOSITORY@TAG_OR_COMMIT
"""
import pathlib
import subprocess
import sys
import tempfile

EXAMPLE = pathlib.Path(__file__).resolve().parent.parent / "examples" / "quickstart.blood"


def run(*command: str, where: pathlib.Path) -> str:
    done = subprocess.run(command, cwd=where, capture_output=True, text=True)
    if done.returncode:
        sys.exit(f"{' '.join(command)}\n{done.stdout}{done.stderr}")
    return done.stdout


def main() -> None:
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with tempfile.TemporaryDirectory() as temp:
        project = pathlib.Path(temp) / "trial"
        run("blood", "new", "trial", where=project.parent)
        run("blood", "pkg", "add", sys.argv[1], "--caps", "Fs", where=project)
        code = EXAMPLE.read_text(encoding="utf-8").replace("namespace bloodykv_examples.quickstart", "namespace trial")
        (project / "main.blood").write_text(code, encoding="utf-8")
        printed = run("blood", "run", where=project)
        if printed != "user:1 is Alice\nuser:2 is Bob\n":
            sys.exit(f"the example printed\n{printed}")
    print(f"ok: {sys.argv[1]}")


if __name__ == "__main__":
    main()
