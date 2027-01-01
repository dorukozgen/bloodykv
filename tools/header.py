"""Writes the C header, bindings/c/bloodykv.h, from the source of the C interface.

Usage: python3 tools/header.py            write it
       python3 tools/header.py --check    fail if the file is not what the source says

The declarations are those that `blood build --emit-header` writes, in the order they have in the source
and with the comments from there. It is an error if something public has no comment.
"""
import pathlib
import re
import subprocess
import sys
import tempfile
import textwrap

from api import ROOT, ask

SOURCE = ROOT / "bindings" / "c"
TARGET = SOURCE / "bloodykv.h"
TITLES = {
    "handles": "Handles",
    "database": "Databases",
    "transaction": "Transactions and tables",
    "entries": "Entries",
    "range": "Ranges",
    "status": "What the functions answer",
}
ABOUT = """\
/* The C interface of BloodyKV. docs/c.md explains it. Written by tools/header.py; do not edit it. */
"""


def generated() -> str:
    """The header as the compiler writes it."""
    with tempfile.TemporaryDirectory() as temp:
        header = pathlib.Path(temp) / TARGET.name
        command = ["blood", "build", "bloodykv_c", "--emit", "cdylib", "--rt-prefix", "bkv", "--emit-header", header]
        done = subprocess.run([*command, "-o", f"{temp}/library"], cwd=ROOT, capture_output=True, text=True)
        if done.returncode:
            sys.exit(done.stdout + done.stderr)
        return header.read_text(encoding="utf-8")


def comment(text: str, indent: str = "") -> str:
    lines = text.strip().split("\n")
    return f"{indent}/* " + "\n".join([lines[0], *(f"{indent}   {line}".rstrip() for line in lines[1:])]) + " */\n"


def commented(item: dict, declaration: str) -> str:
    """A declaration with what the source says about it and its fields."""
    for field in item["member_docs"]:
        if field["doc"]:
            pattern = rf"^( +)(?=\w+ {field['name']};$)"
            declaration = re.sub(pattern, lambda m: comment(field["doc"], m[1]) + m[1], declaration, flags=re.M)
    if declaration.startswith("extern"):
        # Breaks long lines, but only between parameters.
        joined = re.sub(r"(?<!,) ", "\0", declaration)
        lines = textwrap.fill(joined, 110, subsequent_indent=" " * (declaration.index("(") + 1))
        declaration = lines.replace("\0", " ") + "\n"
    return comment(item["doc"]) + declaration


def header() -> str:
    names = [s["name"] for s in ask("map", "bkv", "--sig")["sigs"] if s["visibility"] == "pub"]
    items = {i["name"].removeprefix("bkv."): i for i in ask("show", "--docs", *names)["items"]}
    missing = [name for name, item in items.items() if not item.get("doc")]
    if missing:
        sys.exit(f"no comment: {', '.join(missing)}")

    # Takes every declaration of an item out of the generated header.
    c_names = {("BKV_" if item["sig"].startswith("pub const") else "bkv_") + name: name for name, item in items.items()}
    found: dict[str, str] = {}

    def take(match: re.Match[str]) -> str:
        if match["name"] not in c_names:
            return match[0]
        found[c_names[match["name"]]] = match[0]
        return ""

    rest = generated()
    for pattern in (
        r"^#define (?P<name>\w+) .+\n",
        r"^typedef struct (?P<name>\w+) \{(.|\n)*?\n#endif\n",
        r"^extern .*?(?P<name>\w+)\(.*\);\n",
    ):
        rest = re.sub(pattern, take, rest, flags=re.M)
    if items.keys() - found.keys():
        sys.exit(f"not in the generated header: {', '.join(sorted(items.keys() - found.keys()))}")

    text = ""
    for file, title in TITLES.items():
        source = (SOURCE / f"{file}.blood").read_text(encoding="utf-8")
        text += f"\n/* ---- {title} ---- */\n"
        here = {name: re.search(rf"^.*\bpub \w+ {name}\b", source, re.M) for name, i in items.items() if i["file"].endswith(f"/{file}.blood")}
        for name in sorted(here, key=lambda n: here[n].start()):
            text += "\n" + commented(items[name], found.pop(name))
    if found:
        sys.exit(f"in no file of tools/header.py: {', '.join(sorted(found))}")

    opening = 'extern "C" {\n#endif\n'
    before, after = rest.split(opening)
    before = ABOUT + before.split("\n", 1)[1].rstrip("\n").removesuffix("#ifdef __cplusplus").rstrip("\n")
    return f"{before}\n\n#ifdef __cplusplus\n{opening}{text}\n{after.lstrip()}"


def main() -> None:
    text = header()
    if "--check" in sys.argv[1:]:
        if not TARGET.exists() or TARGET.read_text(encoding="utf-8") != text:
            sys.exit("bindings/c/bloodykv.h is out of date: run `python3 tools/header.py`")
        return
    TARGET.write_text(text, encoding="utf-8")


if __name__ == "__main__":
    main()
