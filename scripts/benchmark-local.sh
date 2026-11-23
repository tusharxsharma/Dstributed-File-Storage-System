#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 1 || $# -gt 3 ]]; then
    echo "usage: benchmark-local.sh <dfsctl-path> [size-mib=64] [runs=3]" >&2
    exit 2
fi

CLI=$1
SIZE_MIB=${2:-64}
RUNS=${3:-3}
if ! [[ "$SIZE_MIB" =~ ^[1-9][0-9]*$ && "$RUNS" =~ ^[1-9][0-9]*$ ]]; then
    echo "size-mib and runs must be positive integers" >&2
    exit 2
fi

ROOT=$(mktemp -d "${TMPDIR:-/tmp}/dfs-benchmark-XXXXXX")
trap 'rm -rf -- "$ROOT"' EXIT
SOURCE="$ROOT/source.bin"
dd if=/dev/zero of="$SOURCE" bs=1M count="$SIZE_MIB" status=none

echo "workload: local single-node upload + download, file=${SIZE_MIB}MiB, runs=${RUNS}, payload=zeros"
for ((run = 1; run <= RUNS; ++run)); do
    file_id="benchmark-$run"
    destination="$ROOT/restored-$run.bin"
    start_ns=$(date +%s%N)
    "$CLI" "$ROOT/catalog" upload "$SOURCE" "$file_id" >/dev/null
    "$CLI" "$ROOT/catalog" download "$file_id" "$destination" >/dev/null
    end_ns=$(date +%s%N)
    cmp --silent "$SOURCE" "$destination"
    elapsed_ns=$((end_ns - start_ns))
    elapsed_ms=$((elapsed_ns / 1000000))
    throughput=$(awk -v size="$SIZE_MIB" -v ns="$elapsed_ns" \
        'BEGIN { printf "%.2f", size * 2 * 1000000000 / ns }')
    printf 'run=%d elapsed_ms=%d combined_transfer_MiB_per_s=%s verified=byte-identical\n' \
        "$run" "$elapsed_ms" "$throughput"
    "$CLI" "$ROOT/catalog" delete "$file_id" >/dev/null
done
