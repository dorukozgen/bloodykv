"""Writes the API reference, docs/api.md, from the comments in the source.

Usage: python3 tools/api.py            write it
       python3 tools/api.py --check    fail if the file is not what the source says

It is an error if something public has no comment, if a comment refers to something that is not
public, or if a public type is in none of the sections below.
"""
import json
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TARGET = ROOT / "docs" / "api.md"
PACKAGE = "bloodykv"

# What goes where. Functions follow the type they belong to, constants and the rest come last.
SECTIONS = [
    ("Opening a database", ["Database", "Options", "VerifyReads"]),
    ("Reading", ["ReadTx", "Table", "Range", "Cursor", "Entry", "Bound"]),
    ("Writing", ["WriteTx", "Savepoint", "Durability"]),
    ("Looking inside", ["Stats", "TableStats", "Report"]),
    ("Errors", ["Error", "Damage", "IoOp"]),
]
REST = "Versions and limits"

INTRO = """\
# API reference

Written by `python3 tools/api.py` from the comments in the source; do not edit it. The
[guide](guide.md) shows how the parts are used together. `needs { std.sys.Fs }` means that a function
may touch files, and `fails { Error }` that it can fail with an [`Error`](#error).
"""


def ask(*args: str) -> dict:
    done = subprocess.run(["blood", *args, "--json"], cwd=ROOT, capture_output=True, text=True)
    if done.returncode:
        sys.exit(done.stdout + done.stderr)
    return json.loads(done.stdout)


def anchor(name: str) -> str:
    """The anchor GitHub gives to a heading with this name."""
    return re.sub(r"[^a-z0-9_-]", "", name.lower())


def declaration(name: str) -> str:
    """A type without its comment and its private parts, or a constant with its value."""
    lines = ask("show", f"{PACKAGE}.{name}")["text"].splitlines()
    start = next(i for i, line in enumerate(lines) if line.startswith("pub "))
    kept: list[str] = []
    comment: list[str] = []
    for line in lines[start:]:
        text = line.strip()
        if text.startswith("///"):
            comment.append(line)
        elif text.startswith("priv "):
            comment.clear()
        else:
            kept += [*comment, line]
            comment.clear()
    return re.sub(r" \{\s*(priv [^}]*)?\}$", "", "\n".join(kept))


class Reference:
    def __init__(self) -> None:
        listed = [s["name"] for s in ask("map", PACKAGE, "--sig")["sigs"] if s["visibility"] == "pub" and s["kind"] != "impl"]
        prefix = PACKAGE + "."
        self.items = {i["name"].removeprefix(prefix): i for i in ask("show", "--docs", *listed)["items"]}
        self.problems: list[str] = []

    def prose(self, name: str, text: str) -> str:
        """A comment as Markdown, with its references turned into links."""

        def link(match: re.Match[str]) -> str:
            # A variant or a field is described with its type.
            owner, _, member = match[1].partition(".")
            within = any(m["name"] == member for m in self.items.get(owner, {}).get("member_docs", []))
            target = owner if within else match[1]
            if target not in self.items:
                self.problems.append(f"{name}: [[{match[1]}]] is not public")
            return f"[`{match[1]}`](#{anchor(target)})"

        return re.sub(r"\[\[([^\]]+)\]\]", link, text)

    def entry(self, name: str, level: str) -> str:
        item = self.items[name]
        if not item.get("doc"):
            self.problems.append(f"{name} has no comment")
        signature = item["sig"].replace(PACKAGE + ".", "")
        if re.match(r"pub (const|(linear )?(struct|enum))\b", signature):
            signature = re.sub(r"\[\[([^\]]+)\]\]", r"`\1`", declaration(name))
        doc = self.prose(name, item.get("doc", ""))
        return f"{level} {name}\n\n{doc}\n\n```blood\n{signature}\n```\n"

    def write(self) -> str:
        types = [name for _, names in SECTIONS for name in names]
        rest = [name for name in self.items if name.split(".")[0] not in types]
        for name in rest:
            if re.match(r"pub (linear )?(struct|enum)", self.items[name]["sig"]):
                self.problems.append(f"{name} is in no section of tools/api.py")
        parts = [INTRO]
        for title, names in [*SECTIONS, (REST, [])]:
            inside = ", ".join(f"[{n}](#{anchor(n)})" for n in names or sorted(rest))
            parts.append(f"- [{title}](#{anchor(title.replace(' ', '-'))}): {inside}\n")
        text = parts[0] + "\n" + "".join(parts[1:])
        for title, names in SECTIONS:
            text += f"\n## {title}\n"
            for name in names:
                text += "\n" + self.entry(name, "###")
                for member in sorted(self.items, key=self.position):
                    if member.startswith(name + "."):
                        text += "\n" + self.entry(member, "####")
        text += f"\n## {REST}\n"
        for name in sorted(rest):
            text += "\n" + self.entry(name, "###")
        return text

    def position(self, name: str) -> tuple[bool, str, int]:
        """Functions in the order of the source, those in the file of their type first."""
        file, owner = self.items[name]["file"], self.items.get(name.split(".")[0])
        source = (ROOT / file).read_text(encoding="utf-8")
        found = re.search(rf"^pub fn {re.escape(name)}\b", source, re.MULTILINE)
        return owner is None or owner["file"] != file, file, found.start() if found else 0


def main() -> None:
    reference = Reference()
    text = reference.write()
    if reference.problems:
        sys.exit("\n".join(reference.problems))
    if "--check" in sys.argv[1:]:
        if not TARGET.exists() or TARGET.read_text(encoding="utf-8") != text:
            sys.exit("docs/api.md is out of date: run `python3 tools/api.py`")
        return
    TARGET.write_text(text, encoding="utf-8")


if __name__ == "__main__":
    main()
