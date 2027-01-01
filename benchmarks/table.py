"""Turns the JSON lines of the benchmark programs into a Markdown table, one column per engine.

Usage: python3 table.py FILE...
Of several runs, the fastest counts, for each workload by itself: whatever else a machine and its disk do can
only make an engine slower. Sizes are medians.
"""
import json
import statistics
import sys


def main() -> None:
    runs: dict[str, dict[str, list[dict]]] = {}
    engines: list[str] = []
    for path in sys.argv[1:]:
        with open(path, encoding="utf-8") as lines:
            for line in lines:
                if not line.startswith("{"):
                    continue
                r = json.loads(line)
                if r.get("check") == 0:
                    sys.exit(f"{r['engine']}: {r['workload']} returned wrong data")
                runs.setdefault(r["workload"], {}).setdefault(r["engine"], []).append(r)
                if r["engine"] not in engines:
                    engines.append(r["engine"])

    def median(rows: list[dict], key: str) -> float | None:
        values = [r[key] for r in rows if key in r]
        return statistics.median(values) if values else None

    def table(title: str, cell, workloads) -> None:
        print(f"\n| {title} | " + " | ".join(engines) + " |")
        print("|---|" + "---:|" * len(engines))
        for w in workloads:
            print(f"| {w} | " + " | ".join(cell(runs[w].get(e, [])) for e in engines) + " |")

    def fastest(rows: list[dict]) -> dict:
        return min(rows, key=lambda r: r["ns"] / max(r["ops"], 1))

    def ns_per_op(rows: list[dict]) -> float:
        return fastest(rows)["ns"] / max(fastest(rows)["ops"], 1)

    def per_op(rows: list[dict]) -> str:
        if not rows:
            return "-"
        # The slowest engine decides the unit for the whole row.
        in_us = max(ns_per_op(other) for other in runs[rows[0]["workload"]].values()) >= 100_000
        return f"{ns_per_op(rows) / 1000:,.0f} µs" if in_us else f"{ns_per_op(rows):,.0f}"

    def latency(rows: list[dict]) -> str:
        if not rows:
            return "-"
        return " / ".join(f"{fastest(rows)[k] / 1000:,.0f}" for k in ("p50_ns", "p95_ns", "p99_ns"))

    def written(rows: list[dict]) -> str:
        values = [r["bytes_written"] / r["ops"] for r in rows if "bytes_written" in r]
        return f"{statistics.median(values):,.0f}" if values else "-"

    table("ns per operation", per_op, runs)
    table("µs per commit, p50 / p95 / p99", latency, [w for w in runs if any("p50_ns" in r for rs in runs[w].values() for r in rs)])
    table("bytes written per operation", written, [w for w in runs if any("bytes_written" in r for rs in runs[w].values() for r in rs)])
    print("\n| at the end, MiB | " + " | ".join(engines) + " |\n|---|" + "---:|" * len(engines))
    for name, key in (("files", "file_bytes"), ("written in all", "bytes_in_all")):
        sizes = [median(runs.get("reopen", {}).get(e, []), key) for e in engines]
        print(f"| {name} | " + " | ".join("-" if s is None else f"{s / 2**20:,.0f}" for s in sizes) + " |")


main()
