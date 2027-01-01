"""Reads databases the way FORMAT.md describes them, without any code of the engine.

Usage: python3 tests/format.py FILE     print what a database holds
       python3 tests/format.py          check that this reader and the engine agree

The check has the engine write databases with random histories and list what they hold. Each has to
pass every check the specification lets a reader make, and to hold the same entries here. Then pages
of the newest commit are damaged where it was made with a single flush, and both have to go back to
the same older commit.
"""
import concurrent.futures
import pathlib
import subprocess
import sys
import tempfile
from collections.abc import Iterator

ROOT = pathlib.Path(__file__).resolve().parent.parent
SAMPLES = 60
# What the samples have to have between them.
EVERYTHING = {"branches", "leaves", "long values", "log pages", "single-flush commits"}
EVERYTHING |= {f"pages of {size} bytes" for size in (4096, 8192, 65536)}

MASK = (1 << 64) - 1
P1, P2, P3, P4, P5 = (
    0x9E3779B185EBCA87, 0xC2B2AE3D27D4EB4F, 0x165667B19E3779F9, 0x85EBCA77C2B2AE63, 0x27D4EB2F165667C5,
)
HEADER = 40


class Bad(Exception):
    pass


def need(ok: bool, why: str) -> None:
    if not ok:
        raise Bad(why)


def rotl(x: int, r: int) -> int:
    return ((x << r) | (x >> (64 - r))) & MASK


def xxh64(data: bytes, seed: int) -> int:
    """See https://github.com/Cyan4973/xxHash/blob/dev/doc/xxhash_spec.md."""

    def round_(acc: int, lane: int) -> int:
        return rotl((acc + lane * P2) & MASK, 31) * P1 & MASK

    n, at = len(data), 0
    if n >= 32:
        v = [(seed + P1 + P2) & MASK, (seed + P2) & MASK, seed, (seed - P1) & MASK]
        while at + 32 <= n:
            for i in range(4):
                v[i] = round_(v[i], int.from_bytes(data[at + 8 * i : at + 8 * i + 8], "little"))
            at += 32
        h = (rotl(v[0], 1) + rotl(v[1], 7) + rotl(v[2], 12) + rotl(v[3], 18)) & MASK
        for x in v:
            h = ((h ^ round_(0, x)) * P1 + P4) & MASK
    else:
        h = (seed + P5) & MASK
    h = (h + n) & MASK
    while at + 8 <= n:
        h = (rotl(h ^ round_(0, int.from_bytes(data[at : at + 8], "little")), 27) * P1 + P4) & MASK
        at += 8
    if at + 4 <= n:
        h = (rotl(h ^ (int.from_bytes(data[at : at + 4], "little") * P1 & MASK), 23) * P2 + P3) & MASK
        at += 4
    for b in data[at:]:
        h = rotl(h ^ (b * P5 & MASK), 11) * P1 & MASK
    h = (h ^ (h >> 33)) * P2 & MASK
    h = (h ^ (h >> 29)) * P3 & MASK
    return h ^ (h >> 32)


def u(data: bytes, at: int, size: int) -> int:
    return int.from_bytes(data[at : at + size], "little")


class Slot:
    """A meta slot that is valid; see "Meta slots"."""

    def __init__(self, file: bytes, slot: int, page_size: int) -> None:
        p = file[slot * page_size : (slot + 1) * page_size]
        need(len(p) == page_size and p[:8] == b"BLOODYKV", "no meta slot")
        need(u(p, 20, 4) == page_size, "another page size")
        need(u(p, 8, 8) == xxh64(p[16:], slot), "checksum of the slot")
        self.version, self.features = u(p, 16, 4), u(p, 24, 4)
        self.slot, self.page_size = slot, page_size
        self.commit, self.page_count, self.catalog, self.tables = (u(p, at, 8) for at in (32, 40, 48, 56))
        self.log_head, self.log_pages, self.base_pages = (u(p, at, 8) for at in (64, 72, 80))
        tail, self.session, self.unflushed = u(p, 88, 4), u(p, 92, 4), u(p, 96, 8)
        need(tail <= page_size - 128, "length of the tail")
        need(self.unflushed <= self.commit, "unflushed commits after the newest")
        if self.version == 1:
            need(u(p, 28, 4) == 0 and not any(p[104:128]) and not any(p[128 + tail :]), "reserved bytes of a slot")
        self.tail = p[128 : 128 + tail]


class Reader:
    def __init__(self, file: bytes, slot: Slot) -> None:
        self.file, self.slot, self.size = file, slot, slot.page_size
        self.used: set[int] = set()
        self.kinds: set[int] = set()
        need(len(file) >= slot.page_count * self.size, "the file is shorter than its page count")

    def page(self, ref: int) -> bytes:
        """The page or the long value `ref` refers to, which nothing else may refer to."""
        number, bits = ref & ((1 << 40) - 1), ref >> 40
        need(2 <= number < self.slot.page_count, f"reference to page {number}")
        p = self.file[number * self.size : (number + 1) * self.size]
        need(u(p, 0, 8) >> 40 == bits, f"page {number} does not answer to its reference")
        covered, pages = self.size, 1
        if p[16] == 3:
            covered = HEADER + u(p, 32, 8)
            pages = (covered + self.size - 1) // self.size
            p = self.file[number * self.size : (number + pages) * self.size]
        need(u(p, 0, 8) == xxh64(p[8:covered], number), f"checksum of page {number}")
        need(u(p, 26, 2) == 0, f"reserved bytes of page {number}")
        need(u(p, 8, 8) <= self.slot.commit, f"page {number} is from a later commit")
        self.kinds.add(p[16])
        for n in range(number, number + pages):
            need(n < self.slot.page_count and n not in self.used, f"page {n} is used twice, or outside")
            self.used.add(n)
        return p

    def tree(
        self, ref: int, level: int | None = None, low: bytes | None = None, high: bytes | None = None
    ) -> Iterator[tuple[bytes, bytes, bool]]:
        """The entries below `ref` in order: key, value, and whether the value is a long one."""
        p = self.page(ref)
        need(p[16] == (2 if p[17] == 0 else 1) and level in (None, p[17]), "kind or level of a node")
        cells, prefix, heap, dead = u(p, 18, 2), u(p, 20, 2), u(p, 22, 2), u(p, 24, 2)
        head, last, live = p[HEADER : HEADER + prefix], None, 0
        need(HEADER + prefix + 8 * cells <= self.size - heap, "slots and cells overlap")
        entries = []
        for i in range(cells):
            s = HEADER + prefix + 8 * i
            at, suffix = u(p, s, 2), u(p, s + 2, 2)
            need(self.size - heap <= at, "cell outside the heap")
            key = head + p[at : at + suffix]
            need(u(p, s + 4, 4) == int.from_bytes(p[at : at + min(suffix, 4)].ljust(4, b"\0"), "big"), "head of a key")
            need(last is None or last < key, "keys out of order")
            need((low is None or low <= key) and (high is None or key < high), "key outside its branch")
            last, body = key, at + suffix
            if p[17] == 0:
                tag = u(p, body, 2)
                length = 2 + (16 if tag & 0x8000 else tag)
                entries.append((key, tag, p[body + 2 : body + length]))
            else:
                length = 8
                entries.append((key, None, u(p, body, 8)))
            need(body + length <= self.size, "cell outside the page")
            live += suffix + length
        need(live == heap - dead, "sizes of the cells")
        if p[17] == 0:
            need(u(p, 32, 8) == 0 and cells > 0, "link of a leaf, or no cells")
            for key, tag, value in entries:
                inline = len(key) + 2 + (u(value, 8, 8) if tag & 0x8000 else len(value)) <= (self.size - 40) // 4 - 8
                need(inline == (not tag & 0x8000), "value kept in the wrong place")
                if tag & 0x8000:
                    need(tag == 0x8010, "tag of a long value")
                    length = u(value, 8, 8)
                    q = self.page(u(value, 0, 8))
                    need(q[16] == 3 and u(q, 32, 8) == length, "length of a long value")
                    value = q[HEADER : HEADER + length]
                yield key, value, bool(tag & 0x8000)
        else:
            keys = [low] + [k for k, _, _ in entries] + [high]
            for i, child in enumerate([u(p, 32, 8)] + [c for _, _, c in entries]):
                yield from self.tree(child, p[17] - 1, keys[i], keys[i + 1])

    def log(self) -> tuple[set[int], dict[int, int]]:
        """Replays the free-space log: the unreferenced pages, and who took each page since `unflushed`."""
        pages, ref = [], self.slot.log_head
        while ref:
            p = self.page(ref)
            need(p[16] == 4, "kind of a log page")
            pages.append(p[HEADER : HEADER + u(p, 18, 2)])
            ref = u(p, 32, 8)
        need(len(pages) == self.slot.log_pages >= self.slot.base_pages, "number of log pages")
        stream, at = b"".join(reversed(pages)) + self.slot.tail, 0
        free: set[int] = set()
        taken: dict[int, int] = {}
        commit = count = None

        def leb(at: int) -> tuple[int, int]:
            value = shift = 0
            while True:
                need(at < len(stream), "log ends in the middle of an entry")
                value |= (stream[at] & 0x7F) << shift
                shift, at = shift + 7, at + 1
                if stream[at - 1] < 0x80:
                    need(shift == 7 or stream[at - 1] != 0, "number in the log is not in its shortest form")
                    return value, at

        while at < len(stream):
            op = stream[at]
            a, at = leb(at + 1)
            b, at = leb(at)
            need((op == 4) == (commit is None), "base entry")
            if op == 4:
                need(b >= 2 and not 0 < self.slot.unflushed <= a, "base")
                commit, count = a, b
            elif op == 1:
                need(a > commit and b >= 2, "commit entry")
                need(all(n in free for n in range(b, count)), "page in use taken off the end")
                free = {n for n in free if n < b} | set(range(count, b))
                taken = {n: c for n, c in taken.items() if n < b}
                commit, count = a, b
            else:
                need(op in (2, 3, 5) and a >= 2 and b > 0 and a + b <= count, "log entry")
                run = set(range(a, a + b))
                if op == 2:
                    need(run <= free, "page taken that is in use")
                    free -= run
                    if 0 < self.slot.unflushed <= commit:
                        taken.update(dict.fromkeys(run, commit))
                else:
                    need(not run & free, "page freed twice")
                    free |= run
                    for n in run:
                        taken.pop(n, None)
        need((commit, count) == (self.slot.commit, self.slot.page_count), "end of the log")
        return free, taken

    def unflushed_pages(self) -> list[int]:
        """Where the pages start that were flushed along with the slot. They have to be there."""
        _, taken = self.log()
        self.used.clear()
        found, end = [], 0
        for n in sorted(taken):
            if n < end:
                continue
            p = self.file[n * self.size : (n + 1) * self.size]
            covered = HEADER + u(p, 32, 8) if p[16] == 3 else self.size
            p = self.file[n * self.size : n * self.size + covered]
            need(u(p, 0, 8) == xxh64(p[8:], n), f"page {n} of an incomplete commit")
            need((u(p, 8, 8), u(p, 28, 4)) == (taken[n], self.slot.session), f"page {n} is from another write")
            found.append(n)
            end = n + (covered + self.size - 1) // self.size
        return found

    def tables(self) -> Iterator[tuple[str, list[tuple[bytes, bytes, bool]]]]:
        """Every table with its entries. Afterwards, checks that each page is in use once or free."""
        s, seen = self.slot, 0
        for name, record, _ in self.tree(s.catalog) if s.catalog else ():
            need(len(record) == 32 and u(record, 24, 8) == 0 and 1 <= len(name) <= 255, "record of a table")
            entries = list(self.tree(u(record, 0, 8))) if u(record, 0, 8) else []
            counts = (len(entries), sum(long for _, _, long in entries))
            need(counts == (u(record, 8, 8), u(record, 16, 8)), f"counts of table {name.decode()}")
            yield name.decode(), entries
            seen += 1
        need(seen == s.tables, "number of tables")
        free, _ = self.log()
        for n in range(2, s.page_count):
            need((n in free) != (n in self.used), f"page {n} is both free and in use, or neither")


def open_file(file: bytes) -> Reader:
    """A reader for the newest complete commit."""
    slots = []
    for number in (0, 1):
        for size in (1 << k for k in range(12, 17)):
            try:
                slots.append(Slot(file, number, size))
                break
            except Bad:
                pass
    need(bool(slots), "neither meta slot is valid")
    need(all(s.version == 1 and s.features == 0 for s in slots), "unknown version or feature")
    slots.sort(key=lambda s: s.commit, reverse=True)
    for s in slots:
        try:
            reader = Reader(file, s)
            if s.unflushed:
                reader.unflushed_pages()
            return reader
        except Bad:
            if not s.unflushed or s is slots[-1]:
                raise
    raise AssertionError


def listing(reader: Reader) -> str:
    lines = [f"{name}\t{k.hex()}\t{v.hex()}\n" for name, entries in reader.tables() for k, v, _ in entries]
    return "".join(lines)


def check(path: pathlib.Path, tool: pathlib.Path) -> set[str]:
    """Compares one sample with its list, and answers what was special about it."""
    file = path.read_bytes()
    reader = open_file(file)
    need(listing(reader) == path.with_suffix(".txt").read_text(encoding="utf-8"), "other entries than the engine found")
    s = reader.slot
    names = {1: "branches", 2: "leaves", 3: "long values", 4: "log pages"}
    special = {f"pages of {s.page_size} bytes"} | {names[kind] for kind in reader.kinds}
    if not s.unflushed:
        return special
    for n in Reader(file, s).unflushed_pages()[:3]:
        damaged = bytearray(file)
        damaged[n * s.page_size + 50] ^= 1
        older = open_file(bytes(damaged)).slot.commit
        need(older < s.commit, "a damaged commit was not taken back")
        copy = path.with_suffix(f".{n}")
        copy.write_bytes(damaged)
        said = subprocess.run([tool, "info", copy], capture_output=True, text=True, check=True).stdout
        need(said.split()[:2] == ["commit", str(older)], f"the engine opened another commit than {older}")
        after = [Slot(copy.read_bytes(), slot, s.page_size).commit for slot in (0, 1)]
        need(after == [older, older], "the engine left the record of a commit it took back")
    return special | {"single-flush commits"}


def main() -> None:
    if len(sys.argv) > 1:
        try:
            print(listing(open_file(pathlib.Path(sys.argv[1]).read_bytes())), end="")
        except Bad as why:
            sys.exit(f"{sys.argv[1]}: {why}")
        return
    with tempfile.TemporaryDirectory() as temp, concurrent.futures.ProcessPoolExecutor() as pool:
        work = pathlib.Path(temp)
        for entry, name in (("bloodykv_samples.main", "samples"), ("bloodykv_cli.main", "bloodykv")):
            subprocess.run(["blood", "build", entry, "-o", work / name], cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
        subprocess.run([work / "samples", work, str(SAMPLES)], check=True)
        runs = {pool.submit(check, work / f"{n}.bkv", work / "bloodykv"): n for n in range(SAMPLES)}
        special, failed = set(), False
        for run in concurrent.futures.as_completed(runs):
            try:
                special |= run.result()
            except Bad as why:
                print(f"sample {runs[run]}: {why}")
                failed = True
    if failed:
        sys.exit(1)
    if EVERYTHING - special:
        sys.exit(f"no sample has {', '.join(sorted(EVERYTHING - special))}")
    print(f"ok: {SAMPLES} databases, with {', '.join(sorted(special))}")


if __name__ == "__main__":
    main()
