#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "usage: node_invalid_port.sh <dfsnode-path>" >&2
    exit 2
fi

DFS_NODE=$1
ROOT=$(mktemp -d "${TMPDIR:-/tmp}/dfs-invalid-port-XXXXXX")
trap 'rm -rf -- "$ROOT"' EXIT

# 2^32 + 8081 previously wrapped to port 8081 in the unsigned parser.
set +e
timeout 3s "$DFS_NODE" "$ROOT/node-data" 4294975377 >"$ROOT/output" 2>&1
status=$?
set -e

if [[ $status -ne 2 ]] || ! grep -q '^Usage: dfsnode' "$ROOT/output"; then
    cat "$ROOT/output" >&2
    echo "dfsnode did not reject an overflowing port argument (exit $status)" >&2
    exit 1
fi
