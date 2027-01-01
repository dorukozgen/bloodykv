"""Turns the JSON lines of the benchmark programs into a Markdown table, one column per engine.

Usage: python3 table.py FILE...
Lines of repeated runs are combined by taking the median.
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

    def per_op(rows: list[dict]) -> str:
        if not rows:
            return "-"
        ns = statistics.median(r["ns"] / max(r["ops"], 1) for r in rows)
        return f"{ns:,.0f}" if ns < 100_000 else f"{ns / 1000:,.0f} µs"

    def latency(rows: list[dict]) -> str:
        p = [median(rows, k) for k in ("p50_ns", "p95_ns", "p99_ns")]
        return "-" if p[0] is None else " / ".join(f"{v / 1000:,.0f}" for v in p if v is not None)

    def written(rows: list[dict]) -> str:
        values = [r["bytes_written"] / r["ops"] for r in rows if "bytes_written" in r]
        return f"{statistics.median(values):,.0f}" if values else "-"

    table("ns per operation", per_op, runs)
    table("µs per commit, p50 / p95 / p99", latency, [w for w in runs if any("p50_ns" in r for rs in runs[w].values() for r in rs)])
    table("bytes written per operation", written, [w for w in runs if any("bytes_written" in r for rs in runs[w].values() for r in rs)])
    sizes = {e: median(runs.get("reopen", {}).get(e, []), "file_bytes") for e in engines}
    print("\n| at the end | " + " | ".join(engines) + " |\n|---|" + "---:|" * len(engines))
    print("| file, MiB | " + " | ".join("-" if sizes[e] is None else f"{sizes[e] / 2**20:,.0f}" for e in engines) + " |")


main()
