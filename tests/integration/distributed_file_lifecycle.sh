#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 2 ]]; then
    echo "usage: distributed_file_lifecycle.sh <dfsnode-path> <dfsctl-path>" >&2
    exit 2
fi

NODE=$1
CLI=$2
ROOT=$(mktemp -d "${TMPDIR:-/tmp}/dfs-distributed-XXXXXX")
COORDINATOR_ROOT="$ROOT/coordinator"
NODE_A_ROOT="$ROOT/node-a"
NODE_B_ROOT="$ROOT/node-b"
NODE_C_ROOT="$ROOT/node-c"
LOG_A="$ROOT/node-a.log"
LOG_B="$ROOT/node-b.log"
LOG_C="$ROOT/node-c.log"
BASE_PORT=$((30000 + $$ % 24000))
PORT_A=$BASE_PORT
PORT_B=$((BASE_PORT + 1))
PORT_C=$((BASE_PORT + 2))
PID_A=
PID_B=
PID_C=

stop_node() {
    local pid=$1
    if [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null; then
        kill -TERM "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
}

cleanup() {
    stop_node "$PID_A"
    stop_node "$PID_B"
    stop_node "$PID_C"
    rm -rf -- "$ROOT"
}
trap cleanup EXIT

health_ok() {
    local port=$1 line
    (
        exec 3<>"/dev/tcp/127.0.0.1/$port"
        printf 'GET /healthz HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n' >&3
        IFS= read -r line <&3
        [[ "$line" == *"200 OK"* ]]
    ) 2>/dev/null
}

wait_health() {
    local port=$1
    for _ in $(seq 1 40); do
        if health_ok "$port"; then return 0; fi
        sleep 0.1
    done
    return 1
}

"$NODE" "$NODE_A_ROOT" "$PORT_A" >"$LOG_A" 2>&1 &
PID_A=$!
"$NODE" "$NODE_B_ROOT" "$PORT_B" >"$LOG_B" 2>&1 &
PID_B=$!
"$NODE" "$NODE_C_ROOT" "$PORT_C" >"$LOG_C" 2>&1 &
PID_C=$!
wait_health "$PORT_A" || { echo "node A did not become healthy" >&2; cat "$LOG_A" >&2; exit 1; }
wait_health "$PORT_B" || { echo "node B did not become healthy" >&2; cat "$LOG_B" >&2; exit 1; }
wait_health "$PORT_C" || { echo "node C did not become healthy" >&2; cat "$LOG_C" >&2; exit 1; }

SOURCE="$ROOT/source.bin"
RESTORED="$ROOT/restored.bin"
dd if=/dev/zero of="$SOURCE" bs=1M count=4 status=none
printf 'distributed-tail-data\n' >>"$SOURCE"

NODES=("node-a=127.0.0.1:$PORT_A" "node-b=127.0.0.1:$PORT_B")
ALL_NODES=("node-a=127.0.0.1:$PORT_A" "node-b=127.0.0.1:$PORT_B" "node-c=127.0.0.1:$PORT_C")
SINGLE_NODE=("node-a=127.0.0.1:$PORT_A")
FAILURE_SOURCE="$ROOT/failed-upload.bin"
printf 'partial-replica-write' >"$FAILURE_SOURCE"
stop_node "$PID_B"
wait "$PID_B" || true
PID_B=
if "$CLI" "$COORDINATOR_ROOT" remote-upload "$FAILURE_SOURCE" "failed-upload" 2 "${NODES[@]}" \
        >"$ROOT/upload.out" 2>"$ROOT/upload.err"; then
    echo "remote upload unexpectedly succeeded while node B was down" >&2
    exit 1
fi
[[ "$("$CLI" "$COORDINATOR_ROOT" remote-list)" == "no files" ]] || {
    echo "failed replica write published a file manifest" >&2
    exit 1
}
"$NODE" "$NODE_B_ROOT" "$PORT_B" >"$LOG_B" 2>&1 &
PID_B=$!
wait_health "$PORT_B" || { echo "restarted node B did not become healthy" >&2; cat "$LOG_B" >&2; exit 1; }

printf 'single-replica-repair-validation' >"$ROOT/single-replica.bin"
"$CLI" "$COORDINATOR_ROOT" remote-upload "$ROOT/single-replica.bin" "single-replica" 1 "${SINGLE_NODE[@]}"
"$CLI" "$COORDINATOR_ROOT" remote-repair "single-replica" 1 "${SINGLE_NODE[@]}" \
    | grep -q 'verified replica set for single-replica across 1 chunks'
"$CLI" "$COORDINATOR_ROOT" remote-delete "single-replica" 1 "${SINGLE_NODE[@]}"

"$CLI" "$COORDINATOR_ROOT" remote-upload "$SOURCE" "failover-file" 2 "${NODES[@]}"
"$CLI" "$COORDINATOR_ROOT" remote-list | grep -q 'failover-file'
"$CLI" "$COORDINATOR_ROOT" remote-download "failover-file" "$RESTORED" 2 "${NODES[@]}"
cmp "$SOURCE" "$RESTORED"

# This ID ranks node A first for chunk sequence zero; corruption must fall back
# to the intact copy on node B.
printf 'corrupt' >>"$NODE_A_ROOT/chunks/failover-file-0.chunk"
"$CLI" "$COORDINATOR_ROOT" remote-download "failover-file" "$RESTORED" 2 "${NODES[@]}"
cmp "$SOURCE" "$RESTORED"

# Repair verifies the surviving copy against the manifest and restores the
# corrupted selected replica. Prove the restored copy is readable alone.
"$CLI" "$COORDINATOR_ROOT" remote-repair "failover-file" 2 "${NODES[@]}"
stop_node "$PID_B"
wait "$PID_B" || true
PID_B=
"$CLI" "$COORDINATOR_ROOT" remote-download "failover-file" "$RESTORED" 2 "${NODES[@]}"
cmp "$SOURCE" "$RESTORED"
"$NODE" "$NODE_B_ROOT" "$PORT_B" >"$LOG_B" 2>&1 &
PID_B=$!
wait_health "$PORT_B" || { echo "node B did not become healthy after repair test" >&2; cat "$LOG_B" >&2; exit 1; }

# A missing selected node must not prevent reads while another replica survives.
stop_node "$PID_A"
wait "$PID_A" || true
PID_A=
"$CLI" "$COORDINATOR_ROOT" remote-download "failover-file" "$RESTORED" 2 "${NODES[@]}"
cmp "$SOURCE" "$RESTORED"

# Delete hides metadata first. A failed replica cleanup leaves a tombstone that
# a retry can finish after the unavailable node returns.
if "$CLI" "$COORDINATOR_ROOT" remote-delete "failover-file" 2 "${NODES[@]}" \
        >"$ROOT/delete.out" 2>"$ROOT/delete.err"; then
    echo "remote delete unexpectedly succeeded while node A was down" >&2
    exit 1
fi
[[ -f "$COORDINATOR_ROOT/manifests/failover-file.manifest.deleting" ]] || {
    echo "failed delete did not preserve a retry tombstone" >&2
    exit 1
}

"$NODE" "$NODE_A_ROOT" "$PORT_A" >"$LOG_A" 2>&1 &
PID_A=$!
wait_health "$PORT_A" || { echo "restarted node A did not become healthy" >&2; cat "$LOG_A" >&2; exit 1; }
"$CLI" "$COORDINATOR_ROOT" remote-delete "failover-file" 2 "${NODES[@]}"
[[ "$("$CLI" "$COORDINATOR_ROOT" remote-list)" == "no files" ]]

# Repair must not copy data when no replica satisfies the manifest checksum.
printf 'unrecoverable-payload' >"$ROOT/unrecoverable.bin"
"$CLI" "$COORDINATOR_ROOT" remote-upload "$ROOT/unrecoverable.bin" "unrecoverable" 2 "${NODES[@]}"
printf 'corrupt' >>"$NODE_A_ROOT/chunks/unrecoverable-0.chunk"
printf 'corrupt' >>"$NODE_B_ROOT/chunks/unrecoverable-0.chunk"
if "$CLI" "$COORDINATOR_ROOT" remote-repair "unrecoverable" 2 "${NODES[@]}" \
        >"$ROOT/unrecoverable-repair.out" 2>"$ROOT/unrecoverable-repair.err"; then
    echo "repair unexpectedly accepted data when no replica matched the manifest" >&2
    exit 1
fi
grep -q 'no replica matching the manifest size and checksum' "$ROOT/unrecoverable-repair.err" || {
    echo "repair failed for an unexpected reason" >&2
    cat "$ROOT/unrecoverable-repair.err" >&2
    exit 1
}
"$CLI" "$COORDINATOR_ROOT" remote-delete "unrecoverable" 2 "${NODES[@]}"

# Upload probes health and chooses the two live members, rather than failing on
# a down member that would have ranked inside the replication set.
stop_node "$PID_A"
wait "$PID_A" || true
PID_A=
printf 'health-aware placement' >"$ROOT/health-aware.bin"
"$CLI" "$COORDINATOR_ROOT" remote-upload "$ROOT/health-aware.bin" "health-aware" 2 "${ALL_NODES[@]}"
inspection=$("$CLI" "$COORDINATOR_ROOT" remote-inspect "health-aware")
[[ "$inspection" == *"replicas=node-b,node-c"* || "$inspection" == *"replicas=node-c,node-b"* ]] || {
    echo "replica placement did not use exactly the healthy nodes: $inspection" >&2
    exit 1
}

# With only one healthy member, replication factor two must fail and the file
# must remain unpublished.
stop_node "$PID_B"
wait "$PID_B" || true
PID_B=
if "$CLI" "$COORDINATOR_ROOT" remote-upload "$ROOT/health-aware.bin" "insufficient-health" 2 "${ALL_NODES[@]}" \
        >"$ROOT/health-fail.out" 2>"$ROOT/health-fail.err"; then
    echo "upload unexpectedly succeeded with fewer healthy nodes than the replication factor" >&2
    exit 1
fi
[[ "$("$CLI" "$COORDINATOR_ROOT" remote-list)" != *"insufficient-health"* ]] || {
    echo "insufficient-health upload published a manifest" >&2
    exit 1
}
"$NODE" "$NODE_B_ROOT" "$PORT_B" >"$LOG_B" 2>&1 &
PID_B=$!
wait_health "$PORT_B" || { echo "node B did not become healthy after restart" >&2; cat "$LOG_B" >&2; exit 1; }

# The committed manifest routes around the nodes that were not selected.
stop_node "$PID_B"
wait "$PID_B" || true
PID_B=
"$CLI" "$COORDINATOR_ROOT" remote-download "health-aware" "$ROOT/health-aware-restored.bin" 2 "${ALL_NODES[@]}"
cmp "$ROOT/health-aware.bin" "$ROOT/health-aware-restored.bin"

echo "three-node health-aware placement, explicit replica repair, failover, and resumable delete passed"
