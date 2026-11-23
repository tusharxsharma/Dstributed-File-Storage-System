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
LOG_A="$ROOT/node-a.log"
LOG_B="$ROOT/node-b.log"
BASE_PORT=$((30000 + $$ % 24000))
PORT_A=$BASE_PORT
PORT_B=$((BASE_PORT + 1))
PID_A=
PID_B=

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
wait_health "$PORT_A" || { echo "node A did not become healthy" >&2; cat "$LOG_A" >&2; exit 1; }
wait_health "$PORT_B" || { echo "node B did not become healthy" >&2; cat "$LOG_B" >&2; exit 1; }

SOURCE="$ROOT/source.bin"
RESTORED="$ROOT/restored.bin"
dd if=/dev/zero of="$SOURCE" bs=1M count=4 status=none
printf 'distributed-tail-data\n' >>"$SOURCE"

NODES=("node-a=127.0.0.1:$PORT_A" "node-b=127.0.0.1:$PORT_B")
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

"$CLI" "$COORDINATOR_ROOT" remote-upload "$SOURCE" "failover-file" 2 "${NODES[@]}"
"$CLI" "$COORDINATOR_ROOT" remote-list | grep -q 'failover-file'
"$CLI" "$COORDINATOR_ROOT" remote-download "failover-file" "$RESTORED" 2 "${NODES[@]}"
cmp "$SOURCE" "$RESTORED"

# This ID ranks node A first for chunk sequence zero; corruption must fall back
# to the intact copy on node B.
printf 'corrupt' >>"$NODE_A_ROOT/chunks/failover-file-0.chunk"
"$CLI" "$COORDINATOR_ROOT" remote-download "failover-file" "$RESTORED" 2 "${NODES[@]}"
cmp "$SOURCE" "$RESTORED"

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

echo "two-node strict upload, corruption/node failover, and resumable delete passed"
