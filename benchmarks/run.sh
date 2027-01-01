#!/usr/bin/env bash
# Builds and runs the benchmark programs and prints their results side by side.
#
#   benchmarks/run.sh [ENTRIES] [COMMITS] [ROUNDS] [ENGINE...]
#
# Databases are made in a new directory below BENCH_DIR (default: bench-out in this repository) and
# removed afterwards. Put it on the disk you want to measure: on a RAM disk, flushing costs nothing
# and the results for durable commits mean nothing.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
entries=${1:-1000000}
commits=${2:-500}
rounds=${3:-3}
shift $(($# < 3 ? $# : 3))
engines=("$@")
[ ${#engines[@]} -gt 0 ] || engines=(bloodykv lmdb redb sqlite surrealkv)

out=${BENCH_DIR:-$root/bench-out}
mkdir -p "$out"
work=$(mktemp -d "$out/run.XXXXXX")
trap 'rm -rf "$work"' EXIT

(cd "$root" && blood build bloodykv_bench.main -o "$work/bloodykv_bench" >&2)
cargo build --release --quiet --manifest-path "$root/benchmarks/rivals/Cargo.toml" \
  --target-dir "$out/target" >&2

# One round after the other, so that whatever else the machine does hits every engine alike.
for ((round = 1; round <= rounds; round++)); do
  for engine in "${engines[@]}"; do
    dir=$work/$engine-$round
    mkdir "$dir"
    # What the last run wrote and removed must not slow this one down.
    sync -f "$out"
    sleep 3
    echo "round $round: $engine" >&2
    if [ "$engine" = bloodykv ]; then
      "$work/bloodykv_bench" "$dir" "$entries" "$commits" >>"$work/$engine.jsonl"
    else
      "$out/target/release/rivals" "$engine" "$dir" "$entries" "$commits" >>"$work/$engine.jsonl"
    fi
    rm -rf "$dir"
  done
done

files=()
for engine in "${engines[@]}"; do files+=("$work/$engine.jsonl"); done
echo "$entries entries, $commits commits, median of $rounds rounds"
python3 "$root/benchmarks/table.py" "${files[@]}"
