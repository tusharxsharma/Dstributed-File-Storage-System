#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "usage: node_api_lifecycle.sh <dfsnode-path>" >&2
    exit 2
fi

NODE=$1
DATA_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/dfs-node-api-XXXXXX")
LOG_FILE="${DATA_ROOT}.log"
PORT=$((20000 + $$ % 40000))
NODE_PID=

cleanup() {
    if [[ -n "$NODE_PID" ]] && kill -0 "$NODE_PID" 2>/dev/null; then
        kill -TERM "$NODE_PID" 2>/dev/null || true
        wait "$NODE_PID" 2>/dev/null || true
    fi
    rm -rf -- "$DATA_ROOT"
    rm -f -- "$LOG_FILE"
}
trap cleanup EXIT

"$NODE" "$DATA_ROOT" "$PORT" >"$LOG_FILE" 2>&1 &
NODE_PID=$!

request() {
    local method=$1 target=$2 body=${3-} length
    length=${#body}
    {
        exec 3<>"/dev/tcp/127.0.0.1/$PORT"
        printf '%s %s HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n' "$method" "$target" >&3
        if [[ "$method" == "PUT" ]]; then
            printf 'Content-Length: %s\r\n' "$length" >&3
        fi
        printf '\r\n%s' "$body" >&3
        cat <&3 2>/dev/null || true
        exec 3>&-
    } 2>/dev/null
}

health=
for _ in $(seq 1 30); do
    health=$(request GET /healthz || true)
    if [[ "$health" == *"200 OK"* ]]; then break; fi
    sleep 0.1
done
[[ "$health" == *"200 OK"* && "$health" == *'"status":"ok"'* ]] || {
    echo "node health check failed: $health" >&2
    cat "$LOG_FILE" >&2
    exit 1
}

put=$(request PUT /v1/chunks/lifecycle-1 $'hello world\n')
[[ "$put" == *"201 Created"* ]] || { echo "chunk PUT failed: $put" >&2; exit 1; }

get=$(request GET /v1/chunks/lifecycle-1)
[[ "$get" == *"200 OK"* && "$get" == *"hello world"* ]] || {
    echo "chunk GET failed: $get" >&2
    exit 1
}

missing=$(request GET /v1/chunks/missing-1)
[[ "$missing" == *"404 Not Found"* ]] || { echo "missing chunk status unexpected: $missing" >&2; exit 1; }

invalid=$(request GET '/v1/chunks/../escape')
[[ "$invalid" == *"400 Bad Request"* ]] || { echo "unsafe chunk ID status unexpected: $invalid" >&2; exit 1; }

delete=$(request DELETE /v1/chunks/lifecycle-1)
[[ "$delete" == *"200 OK"* ]] || { echo "chunk DELETE failed: $delete" >&2; exit 1; }

metrics=$(request GET /metrics)
[[ "$metrics" == *"200 OK"* && "$metrics" == *"dfs_node_chunk_put_requests_total 1"* && \
   "$metrics" == *"dfs_node_chunk_get_requests_total 3"* && \
   "$metrics" == *"dfs_node_chunk_delete_requests_total 1"* && \
   "$metrics" == *"dfs_node_http_errors_total 2"* ]] || {
    echo "node metrics counters were unexpected: $metrics" >&2
    exit 1
}

kill -TERM "$NODE_PID"
wait "$NODE_PID"
NODE_PID=
grep -q 'node stopped' "$LOG_FILE" || { echo "node did not log graceful shutdown" >&2; exit 1; }

echo "node API, Prometheus metrics and lifecycle passed"
