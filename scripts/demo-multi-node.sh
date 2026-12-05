#!/usr/bin/env bash
set -euo pipefail

ROOT="${1:-demo-run}"
BUILD="${2:-build}"
BIN="$BUILD"
if [[ ! -x "$BIN/dfs_rpc_node" || ! -x "$BIN/dfs_cluster_cli" ]]; then
  echo "Build executables first (see README)." >&2; exit 2
fi
mkdir -p "$ROOT"
ROOT="$(cd "$ROOT" && pwd)"
TMP="$ROOT/.demo-tmp"
mkdir -p "$TMP"
PIDS=(); FIFOS=(); FDS=()
cleanup() {
  for fd in "${FDS[@]:-}"; do eval "exec $fd>&-" || true; done
  for pid in "${PIDS[@]:-}"; do kill "$pid" 2>/dev/null || true; done
  for pid in "${PIDS[@]:-}"; do wait "$pid" 2>/dev/null || true; done
  rm -f "${FIFOS[@]:-}"
}
trap cleanup EXIT INT TERM

PORTS=(7411 7412 7413)
IDS=(node-a node-b node-c)
for i in 0 1 2; do
  fifo="$TMP/${IDS[$i]}.fifo"; rm -f "$fifo"; mkfifo "$fifo"; FIFOS+=("$fifo")
  # Open read/write to keep the node's stdin pipe alive until cleanup.
  exec {fd}<>"$fifo"; FDS+=("$fd")
  (eval "exec $fd>&-"; "$BIN/dfs_rpc_node" "${IDS[$i]}" "$ROOT/${IDS[$i]}" 127.0.0.1 "${PORTS[$i]}" <"$fifo" >"$TMP/${IDS[$i]}.log" 2>&1) &
  PIDS+=("$!")
done

CONFIG="$TMP/cluster.conf"
cat >"$CONFIG" <<CONF
metadata $ROOT/metadata
replication_factor 2
node node-a 127.0.0.1 ${PORTS[0]}
node node-b 127.0.0.1 ${PORTS[1]}
node node-c 127.0.0.1 ${PORTS[2]}
CONF
CLI=("$BIN/dfs_cluster_cli" "$CONFIG")

payload="$TMP/source.bin"; restored="$TMP/restored.bin"
# 10 MiB of random data: three chunks (4 + 4 + 2 MiB).
head -c $((10 * 1024 * 1024)) /dev/urandom >"$payload"
# Give the processes a moment to bind their listeners; fail fast if a node exits.
sleep 1
for pid in "${PIDS[@]}"; do kill -0 "$pid" || { echo "A node failed to start; logs: $TMP" >&2; exit 1; }; done

echo "== 1. Upload a multi-chunk file with replication factor 2"
"${CLI[@]}" upload demo-file "$payload"
"${CLI[@]}" inspect demo-file
"${CLI[@]}" download demo-file "$restored"
cmp "$payload" "$restored"
echo "PASS: upload, download and byte-for-byte comparison"

echo "== 2. Delete one replica of the first chunk, then audit and repair"
first_chunk="$("${CLI[@]}" inspect demo-file | awk '$1 == "0" { print $2 }')"
victim=""
for id in "${IDS[@]}"; do
  if [[ -f "$ROOT/$id/chunks/$first_chunk.chunk" ]]; then victim="$id"; break; fi
done
rm "$ROOT/$victim/chunks/$first_chunk.chunk"
echo "removed chunk ${first_chunk:0:12}... from $victim"
if "${CLI[@]}" audit demo-file; then echo "FAIL: audit should report under-replication" >&2; exit 1; fi
"${CLI[@]}" repair demo-file
"${CLI[@]}" audit demo-file
echo "PASS: audit detected the lost replica and repair restored it"

echo "== 3. Stop a node and download again (read fallback)"
echo quit >&"${FDS[1]}"
wait "${PIDS[1]}" || true
rm -f "$restored"
"${CLI[@]}" download demo-file "$restored"
cmp "$payload" "$restored"
echo "PASS: download succeeded with node-b stopped"
echo "Node logs: $TMP"
