# Local catalog and CLI

## Scope

`dfsctl` provides a local command-line interface over `FileCatalog` for upload, list, inspect, download, and delete against one data directory. Those commands use one local store; the separate `remote-*` commands and `dfsnode` process provide the same-host multi-process replication prototype described below. Files in a local catalog are stored under `<data-root>/chunks` and `<data-root>/manifests`.

The CLI returns exit code `0` for success, `1` for an operation error, and `2` for invalid command syntax. Errors are printed to standard error. The catalog persists each file manifest so a new `dfsctl` process can list and recover it.

## Commands

```text
dfsctl <data-root> upload <source-file> <file-id>
dfsctl <data-root> list
dfsctl <data-root> inspect <file-id>
dfsctl <data-root> download <file-id> <destination-file>
dfsctl <data-root> delete <file-id>
```

Examples:

```powershell
.\build\dfsctl.exe .\data upload .\samples\report.pdf report-2026
.\build\dfsctl.exe .\data list
.\build\dfsctl.exe .\data inspect report-2026
.\build\dfsctl.exe .\data download report-2026 .\restored\report.pdf
.\build\dfsctl.exe .\data delete report-2026
```

```bash
./build/dfsctl ./data upload ./samples/report.pdf report-2026
./build/dfsctl ./data list
./build/dfsctl ./data inspect report-2026
./build/dfsctl ./data download report-2026 ./restored/report.pdf
./build/dfsctl ./data delete report-2026
```

`list` prints `file-id`, byte size, and chunk count, sorted by file ID. `inspect` prints the whole-file digest and each ordered chunk reference. `upload` rejects an existing ID; delete it before uploading a replacement. File IDs are 1–100 ASCII letters, digits, hyphens, or underscores.

## Deletion and recovery

Delete first renames the manifest to `<file-id>.manifest.deleting`, which hides the file from list/inspect/download. It then removes each referenced chunk and removes the tombstone after cleanup succeeds. If the process stops mid-delete, retry `delete <file-id>` to resume from the tombstone. Deleting an absent ID succeeds. Catalog calls for one data root are serialized within the process; separate processes do not share that lock.

An upload that fails before manifest publication may leave chunks that no manifest references. Automatic orphan collection is not implemented yet. Manifest publication can report a post-rename directory-sync error even though the new manifest is visible; check `list` or `inspect` before retrying blindly.

## C++ API

`dfs::FileCatalog` exposes equivalent `upload`, `list`, `inspect`, `download`, and `remove_file` methods returning `Result<T>`. It holds no open database connection or process-wide service state. See [LLD.md](LLD.md) for lock order, storage layout, and failure boundaries.

## Node API (UNIX)

`dfsnode` is a separate, loopback-only process with a health route and a bounded chunk API. It is built on UNIX platforms; run it from the repository root after building:

```bash
./build/dfsnode ./node-data 8081
curl --fail http://127.0.0.1:8081/healthz
```

The port defaults to `8081`. `GET /healthz` returns HTTP 200 with `{"status":"ok"}` when catalog listing succeeds, or 503 when it fails. Chunk requests are:

```text
PUT    /v1/chunks/<chunk-id>     Content-Length: <0..4 MiB>, raw bytes
GET    /v1/chunks/<chunk-id>     raw bytes with verified chunk checksum
DELETE /v1/chunks/<chunk-id>     idempotent removal
```

PUT returns 201, GET returns 200 or 404, DELETE returns 200, invalid IDs return 400, oversized/malformed requests are rejected, and unknown routes return 404. Each connection handles one request and closes; the server is sequential, with an 8 KiB header limit and a two-second socket read timeout. Chunk bytes are verified by `ChunkStore` on GET. `GET /metrics` returns Prometheus counters. The endpoint binds only to `127.0.0.1`; it has no authentication or TLS and is suitable only for trusted local use. Press Ctrl+C or send SIGTERM for graceful shutdown.

## Replicated file commands (UNIX)

Start one node process for each distinct data root and port:

```bash
./build/dfsnode ./node-a 8081
./build/dfsnode ./node-b 8082
```

In another terminal, provide a stable node ID and endpoint for each node:

```bash
./build/dfsctl ./coordinator remote-upload ./sample.bin sample-1 2 \
  node-a=127.0.0.1:8081 node-b=127.0.0.1:8082
./build/dfsctl ./coordinator remote-list
./build/dfsctl ./coordinator remote-inspect sample-1
./build/dfsctl ./coordinator remote-download sample-1 ./restored.bin 2 \
  node-a=127.0.0.1:8081 node-b=127.0.0.1:8082
./build/dfsctl ./coordinator remote-delete sample-1 2 \
  node-a=127.0.0.1:8081 node-b=127.0.0.1:8082
./build/dfsctl ./coordinator remote-repair sample-1 2 \
  node-a=127.0.0.1:8081 node-b=127.0.0.1:8082
```

The coordinator stores manifests under `<coordinator-root>/manifests`; chunk bytes remain on the selected nodes. Placement uses deterministic rendezvous hashing over chunk ID and node ID. The CLI sends each chunk to every selected replica and publishes the file manifest only after all selected writes acknowledge. If a write fails partway, the file is not published but orphan chunks may remain. Download tries the selected replicas in deterministic order and verifies both chunk and whole-file checksums. Delete hides the manifest first, then removes all selected copies; if a node is unavailable, retry delete after it returns to finish from the tombstone.

Before each chunk write, the coordinator probes configured nodes through `/healthz` and selects replicas only from those reporting healthy. The write fails without publishing a manifest when fewer healthy nodes than the replication factor are available. Version 2 manifests persist each chunk's ordered replica node IDs, so later reads and deletes use the recorded assignment rather than recalculating it. Version 1 manifests remain readable and use current deterministic selection as a compatibility fallback. Configure endpoints for every referenced node ID when accessing a file. This is a local multi-process demonstration; `dfsnode` still binds to loopback, has no TLS/authentication, no cross-host deployment mode, and no background health monitoring or automatic repair. Do not expose it on an untrusted network.

`remote-repair` checks each selected chunk against the manifest size and SHA-256, then restores any missing or corrupt selected copy from a verified replica. It fails if no verified source exists or a target remains unavailable; retry after the node returns. Repair processes one chunk at a time and does not run in the background.

Each `dfsnode` also exposes `GET /metrics` in Prometheus text format. The endpoint reports process-local HTTP request/response/error counts and chunk PUT/GET/DELETE request totals. The example [Prometheus scrape configuration](../deploy/prometheus.yml) assumes Prometheus can reach the node loopback ports from the same host. For isolated containers, the node bind address and network policy must be deliberately changed together; the current default is loopback-only. Grafana dashboards are deferred because this prototype currently exposes only basic request counters.
