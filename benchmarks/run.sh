#!/usr/bin/env bash
# Builds and runs the benchmark programs and prints their results side by side.
#
#   benchmarks/run.sh [ENTRIES] [COMMITS] [ROUNDS] [ENGINE...]
#
# Databases are made in a new directory below BENCH_DIR (default: bench-out in this repository) and
# removed afterwards. Put it on the disk you want to measure: on a RAM disk, flushing costs nothing
# and the results for durable commits mean nothing. What each run measured stays there, in results.jsonl.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
entries=${1:-1000000}
commits=${2:-500}
rounds=${3:-3}
shift $(($# < 3 ? $# : 3))
engines=("$@")
[ ${#engines[@]} -gt 0 ] || engines=(bloodykv lmdb redb sqlite surrealkv kv)

out=${BENCH_DIR:-$root/bench-out}
mkdir -p "$out"
work=$(mktemp -d "$out/run.XXXXXX")
trap 'rm -rf "$work"' EXIT

(cd "$root" && blood build bloodykv_bench.main -o "$work/bloodykv_bench" >&2)
# Not a part of the workspace, and fetched only if it is asked for.
if [[ " ${engines[*]} " == *" kv "* ]]; then
  (cd "$root/benchmarks/kv" && blood build kv_bench.main -o "$work/kv_bench" >&2)
fi
cargo build --release --quiet --manifest-path "$root/benchmarks/rivals/Cargo.toml" \
  --target-dir "$out/target" >&2

# One round after the other, and every other one backwards, so that whatever else the machine does, or the run
# before has left to do, hits every engine alike.
count=${#engines[@]}
for ((round = 1; round <= rounds; round++)); do
  for ((i = 0; i < count; i++)); do
    engine=${engines[round % 2 ? i : count - 1 - i]}
    dir=$work/$engine-$round
    mkdir "$dir"
    # What the last run wrote and removed must not slow this one down.
    sync -f "$out"
    sleep 3
    echo "round $round: $engine" >&2
    if [ "$engine" = bloodykv ] || [ "$engine" = kv ]; then
      "$work/${engine}_bench" "$dir" "$entries" "$commits" >>"$work/$engine.jsonl"
    else
      "$out/target/release/rivals" "$engine" "$dir" "$entries" "$commits" >>"$work/$engine.jsonl"
    fi
    rm -rf "$dir"
  done
done

for engine in "${engines[@]}"; do cat "$work/$engine.jsonl"; done >"$out/results.jsonl"
echo "$entries entries, $commits commits, the fastest of $rounds rounds"
python3 "$root/benchmarks/table.py" "$out/results.jsonl"
