"""Breaks the engine and its C interface on purpose, one rule at a time, and checks that the tests notice.

Usage: python3 tests/mutants.py [NAME...]

Each mutant is a copy of the repository in a temporary directory with one piece of code replaced.
A mutant that passes its tests means the tests have a gap, and makes this script fail.
"""
import concurrent.futures
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent

# In place of a test's name: tests/c.py must notice.
C_TESTS = "the C tests"

# name: (file, code to replace, replacement, tests that must notice)
MUTANTS = {
    "no flush before the commit record": (
        "src/database/commit.blood",
        "let ordered = tx.inner.with { i => try file_barrier(i.file) }",
        "let ordered: Result<(), Error> = .Ok(())",
        "power loss",
    ),
    "no flush after the commit record": (
        "src/database/commit.blood",
        "            file_flush(i.file, i.traits)?\n",
        "",
        "power loss",
    ),
    "commit record checksum ignored": (
        "src/storage/meta.blood",
        "meta_sum(page, slot) != std.bytes.load_u64_le(page, META_AT_CHECKSUM)",
        "false",
        "power loss",
    ),
    "pages reused one commit too early": (
        "src/database/state.blood",
        "            needed.push(writer.settled)\n",
        "",
        "power loss",
    ),
    "pages reused under a reader": (
        "src/database/state.blood",
        "            for r in s.readings { needed.push(r.txn) }\n",
        "",
        "a reader keeps its snapshot",
    ),
    "pages of deferred commits reused under a reader": (
        "src/space/space.blood",
        "if kept >= YOUNG_LOOK || batch_is_needed(batch, needed) {",
        "if kept >= YOUNG_LOOK && batch_is_needed(batch, needed) {",
        "a reader keeps the snapshot of a deferred commit",
    ),
    "pages on disk taken for pages of deferred commits": (
        "src/tx/work.blood",
        "written_by > w.durable",
        "written_by > 0",
        "power loss",
    ),
    "single-flush commits trusted without looking": (
        "src/space/space.blood",
        "    let recent = recent_pages(file, m, replay)?\n",
        "    let recent: Vec<Outgoing> = []\n",
        "power loss",
    ),
    "pages of lost sessions taken for new ones": (
        "src/space/space.blood",
        "page_stamp(buf) != stamp ||",
        "page_txn(buf) != stamp.txn ||",
        "left over from a lost session",
    ),
    "single flush although a place was written twice": (
        "src/database/commit.blood",
        "tx.recorded && !tx.unclear &&",
        "tx.recorded &&",
        "wrote a place twice",
    ),
    "a given-up transaction forgotten by a sync": (
        "src/database/commit.blood",
        "    tx.unflushed_bytes = 0\n",
        "    tx.unflushed_bytes = 0\n    tx.unclear = false\n",
        "was given up does not pass",
    ),
    "unflushed blocks trusted after one check": (
        "src/storage/pages.blood",
        "    if p.len() <= MIN_PAGE_SIZE || page_txn(p) <= s.sure { ",
        "    if true { ",
        "the system dropped",
    ),
    "written blocks trusted without a check": (
        "src/storage/pages.blood",
        "if p.len() <= MIN_PAGE_SIZE { seen_mark(m, number) } else { seen_clear(m, number) }",
        "seen_mark(m, number)",
        "the system dropped",
    ),
    "single flush however much was written": (
        "src/database/commit.blood",
        " && tx.unflushed_bytes <= SINGLE_FLUSH_LIMIT",
        "",
        "wrote much flush twice",
    ),
    "pages expected that were cut off the file": (
        "src/space/space.blood",
        "if at >= m.page_count || pageset_has(r.free, at)",
        "if pageset_has(r.free, at)",
        "the allocator never",
    ),
    "pages of a single-flush commit not written again on opening": (
        "src/database/open.blood",
        "    recent.push(Outgoing { number: r.slot, buf: meta_encode(r.meta, r.slot) })\n",
        "    recent = [Outgoing { number: r.slot, buf: meta_encode(r.meta, r.slot) }]\n",
        "a new start",
    ),
    "record of a commit that was taken back left alone": (
        "src/database/open.blood",
        "    if r.settled == r.meta.txn {",
        "    if false {",
        "left over from a lost session",
    ),
    "checksum bits of references ignored": (
        "src/page/format.blood",
        "(page_checksum(p) >> REF_TAG_SHIFT) == (r >> REF_TAG_SHIFT)",
        "p.len() > 0 || r > 0",
        "a write the disk lost",
    ),
    "page checksums ignored": (
        "src/page/format.blood",
        "page_answers_to(covered, r) && page_sum(covered, ref_number(r)) == page_checksum(covered)",
        "page_answers_to(covered, r)",
        "a flipped bit anywhere",
    ),
    "newest commit not written again on opening": (
        "src/database/open.blood",
        "    write_runs(file, r.meta.page_size, recent)?\n",
        "",
        "a new start",
    ),
    "file cut shorter than the older record": (
        "src/database/database.blood",
        "std.num.max(w.durable_pages, w.settled_pages) * page_size",
        "w.durable_pages * page_size",
        "power loss",
    ),
    "cells borrowed without checking that they fit": (
        "src/page/reshape.blood",
        "while n > 0 && !joint_fits(joint_from_right(left, mid, right, n)) { n /= 2 }",
        "",
        "evening out nodes",
    ),
    "a half changed transaction used on": (
        "src/database/write_tx.blood",
        "{ if tx.broken is .Some(e) { fail e } }",
        "{ if tx.broken is .Some(e) && tx.id == 0 { fail e } }",
        "fails half way",
    ),
    "handles of ended transactions accepted": (
        "bindings/c/handles.blood",
        ".Open { tx: o } if o.number == tx.number => {",
        ".Open { tx: o } => {",
        C_TESTS,
    ),
    "ended handles taken for ones in use": (
        "bindings/c/handles.blood",
        "another is .InUse { number } && number == tx.number",
        "another is .InUse { .. }",
        C_TESTS,
    ),
    "transactions in use taken for ended ones": (
        "bindings/c/handles.blood",
        "std.hot.box_restore(move lease, .InUse { number: tx.number })",
        "std.hot.box_restore(move lease, .Empty)",
        C_TESTS,
    ),
    "a database closed under its write transaction": (
        "bindings/c/database.blood",
        "            std.hot.box_restore(move lease, move shared)\n",
        "            std.hot.box_retire(move lease)\n            db_leave(move shared)\n            if writing { return }\n",
        C_TESTS,
    ),
    "a thread left waiting for itself": (
        "bindings/c/handles.blood",
        "== std.perf.thread_id() {",
        "== 1 {",
        C_TESTS,
    ),
    "calls with one database refusing each other": (
        "bindings/c/handles.blood",
        ".Busy => if tries < EAGER_TRIES { tries += 1 } else { std.sys.Clock.sleep(std.time.nanos(50_000)) }",
        ".Busy => { let _ = tries; fail Refused { status: BUSY } }",
        C_TESTS,
    ),
    "places of transactions used only once": (
        "bindings/c/handles.blood",
        "let room = s.free.len() < SPARE_SEATS",
        "let room = s.free.len() > SPARE_SEATS",
        C_TESTS,
    ),
    "a cursor at work in another transaction": (
        "src/database/cursor.blood",
        "    if c.tx != tx.id { fail Error.StaleTable }\n    let .Some(cell)",
        "    let .Some(cell)",
        "a cursor is of no use",
    ),
    "a cursor that stays at the last entry": (
        "src/database/cursor.blood",
        "    let cell = steps_next(mut c.steps, tx)?\n    if cell is .Some(at) { steps_key(mut c.steps, tx, at) }\n    c.cell = cell\n",
        "    let cell = steps_next(mut c.steps, tx)?\n    if cell is .Some(at) { steps_key(mut c.steps, tx, at); c.cell = cell }\n",
        "a cursor goes wherever",
    ),
    "the prefix of another page kept for a key": (
        "src/database/range.blood",
        "    if s.key_leaf != leaf {\n",
        "    if s.key_leaf == NO_REF {\n",
        "a cursor goes wherever",
    ),
    "values cut to the size of a buffer": (
        "bindings/c/entries.blood",
        "if value.len() > buffer.len() {",
        "if false {",
        C_TESTS,
    ),
    "a range that goes past what did not fit": (
        "bindings/c/range.blood",
        "if key_len > key_buffer.len() || value_len > value_buffer.len() {",
        "if key_len > key_buffer.len() {",
        C_TESTS,
    ),
    "a failed flush told like any other failure": (
        "bindings/c/status.blood",
        "        .Io { op: .Sync, .. } => SYNC_FAILED\n",
        "",
        C_TESTS,
    ),
}


def check(name: str, scratch: pathlib.Path) -> tuple[str, bool, str]:
    file, old, new, tests = MUTANTS[name]
    copy = scratch / "".join(c if c.isalnum() else "-" for c in name)
    ignored = [".git", ".blood", "bench-out*", "target", "benchmarks", "tools", "examples"]
    members, command = '"."', ["blood", "test", "-k", tests]
    if tests == C_TESTS:
        members, command = '".", "bindings/c"', [sys.executable, "tests/c.py"]
    else:
        ignored.append("bindings")
    shutil.copytree(ROOT, copy, ignore=shutil.ignore_patterns(*ignored))
    workspace = copy / "workspace.blood"
    workspace.write_text(f'Workspace {{ members: [{members}], toolchain: "0.0.30" }}\n', encoding="utf-8")
    target = copy / file
    source = target.read_text(encoding="utf-8")
    if source.count(old) != 1:
        return name, False, f"expected one match in {file}, found {source.count(old)}"
    target.write_text(source.replace(old, new), encoding="utf-8")
    compiled = subprocess.run(["blood", "check"], cwd=copy, capture_output=True, text=True, check=False)
    if compiled.returncode != 0:
        return name, False, "the mutant does not compile:\n" + (compiled.stdout + compiled.stderr)[-2000:]
    run = subprocess.run(command, cwd=copy, capture_output=True, text=True, check=False)
    return name, run.returncode != 0, "not noticed by: " + tests


def main() -> int:
    names = sys.argv[1:] or list(MUTANTS)
    survivors = 0
    with tempfile.TemporaryDirectory(prefix="bloodykv-mutants-") as scratch:
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
            for name, caught, why in pool.map(lambda n: check(n, pathlib.Path(scratch)), names):
                print(f"{'caught  ' if caught else 'SURVIVED'}  {name}" + ("" if caught else f"\n          {why}"))
                survivors += not caught
    return 1 if survivors else 0


sys.exit(main())
