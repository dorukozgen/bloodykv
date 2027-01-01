"""Kills a program that writes, again and again, and looks at what it leaves behind.

Usage: python3 tests/kill.py [SECONDS]

The program (`tools/writer`) commits without a pause and says so after every commit that is durable. It
is killed after a fraction of a second. Its file then has to pass a full verification, to be at the last
commit the program spoke of or a later one, and to hold what that commit wrote. The next program goes
on with the same file. Several files are treated like this at a time, for SECONDS (20).
"""
import concurrent.futures
import pathlib
import random
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
FILES = 4


def wear_out(writer: pathlib.Path, tool: pathlib.Path, file: pathlib.Path, seed: int, end: float) -> tuple[int, int]:
    """Treats one file, and answers how many programs were killed and how many commits they had made."""

    def ask(*args: str) -> str:
        done = subprocess.run([tool, args[0], file, *args[1:]], capture_output=True, text=True)
        if done.returncode:
            sys.exit(f"{file.name}: {args[0]} after commit {promised}: {done.stderr.strip()}")
        return done.stdout.strip()

    rng = random.Random(seed)
    promised = kills = commits = 0
    while time.monotonic() < end:
        program = subprocess.Popen([writer, file, str(rng.getrandbits(30))], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        time.sleep(rng.choice((0.001, 0.005, 0.02, 0.05, 0.15)) * rng.random())
        program.kill()
        said, trouble = program.communicate()
        if trouble:
            sys.exit(f"{file.name}: {trouble.decode().strip()}")
        kills += 1
        # The last line may have been cut short.
        durable = [int(line) for line in said.split(b"\n")[:-1]]
        if not durable and promised == 0:
            # Killed before it had created the database. The next one will.
            continue
        if durable:
            if durable[0] < promised:
                sys.exit(f"{file.name}: opened at commit {durable[0]}, although {promised} was durable")
            promised, commits = durable[-1], commits + len(durable) - 1
        # "ok: commit 12, 1 tables, ..."
        version = int(ask("verify").split()[2].rstrip(","))
        if version < promised:
            sys.exit(f"{file.name}: at commit {version}, although {promised} was durable")
        # A new database is at commit 1 and has no table.
        if version > 1 and ask("get", "t", "newest") != str(version):
            sys.exit(f"{file.name}: commit {version} does not hold what it wrote")
        promised = version
    return kills, commits


def main() -> None:
    seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 20
    # Not in the system's directory for such things, which may be in memory.
    with tempfile.TemporaryDirectory(dir=ROOT, prefix=".kill-") as temp:
        work = pathlib.Path(temp)
        for entry, name in (("bloodykv_writer.main", "writer"), ("bloodykv_cli.main", "bloodykv")):
            subprocess.run(["blood", "build", entry, "-o", work / name], cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
        end = time.monotonic() + seconds
        with concurrent.futures.ThreadPoolExecutor(FILES) as pool:
            files = [work / f"{n}.bkv" for n in range(FILES)]
            runs = [pool.submit(wear_out, work / "writer", work / "bloodykv", f, n, end) for n, f in enumerate(files)]
            kills, commits = (sum(x) for x in zip(*(run.result() for run in runs)))
    print(f"ok: killed {kills} programs that had made {commits} durable commits")


if __name__ == "__main__":
    main()
