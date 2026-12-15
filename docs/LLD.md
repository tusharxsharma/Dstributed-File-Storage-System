# Low-Level Design

## Status convention

**Implemented** describes code present in the current worktree or repository history. **Planned** describes the target distributed system and is not an available feature yet. Repository Days 7–9 and delivery days 8–10 are locally verified; remote CI for the current local commits is pending.

## Current modules

| Module | Responsibility | Main source |
|---|---|---|
| `Checksum` | SHA-256 helper for bounded buffers | `src/common/checksum.cpp` |
| `ChunkStore` | Validate chunk IDs, publish one chunk, read and verify it | `src/core/chunk_store.cpp` |
| `ChunkStorage` | Transfer-facing put/get/delete contract implemented by local or replicated storage | `include/dfs/storage/chunk_storage.hpp` |
| `FileTransfer` | Stream source files into chunks and reconstruct verified output through `ChunkStorage` | `src/core/file_transfer.cpp` |
| `ManifestStore` | Encode, validate, durably publish and load file manifests | `src/core/manifest_store.cpp` |
| `FileCatalog` | Persistent upload/list/inspect/download/delete workflow with injectable local or replicated chunk storage | `src/core/file_catalog.cpp` |
| `dfsctl` | CLI front-end for local and static-membership replicated catalog operations, including explicit repair | `src/cli/main.cpp` |
| `dfsnode` | POSIX loopback HTTP process; health, Prometheus text counters, bounded chunk PUT/GET/DELETE | `src/node/main.cpp` |
| `PlacementPolicy` | Deterministic rendezvous-hash candidate selection over a supplied node snapshot | `src/core/placement_policy.cpp` |
| `ReplicatedChunkStorage` | Probe health for writes, persist selected replicas, fail over reads, repair corrupt/missing selected copies, and remove all selected copies | `src/core/replicated_chunk_storage.cpp` (UNIX) |
| Path mutex helper | Provide fixed-size process-wide path stripes | `include/dfs/storage/detail/path_mutex.hpp` (Day 7, locally verified) |
| `Result<T>` | Return success values or explicit error strings | `include/dfs/common/result.hpp` |

## File and chunk identifiers

- File IDs contain 1–100 ASCII letters, digits, hyphens, or underscores.
- Chunk IDs are `<file-id>-<zero-based-sequence>` and must fit the chunk store's 128-character safe-ID limit.
- The maximum chunk payload is 4 MiB. IDs are validated before being used to construct paths, preventing traversal characters from entering the filename.
- Chunk records contain the 7-byte `DFSCHN1` marker, 64 lowercase hexadecimal SHA-256 characters, then payload bytes.

## Manifest format

Versions 1 and 2 are bounded binary encodings with little-endian integers:

1. 8-byte magic `DFSMAN01`.
2. 16-bit version and 16-bit reserved field.
3. 64-bit total file size and 32-bit chunk count.
4. 16-bit file-ID length, file ID, and 64 ASCII digest bytes.
5. For each ordered chunk: 64-bit sequence, 16-bit ID length, chunk ID, 64-bit size, and 64 ASCII digest bytes. Version 2 appends a 16-bit replica count and, for each replica, a 16-bit node-ID length and node ID (up to 64 IDs, each 1–100 safe ASCII characters). Version 1 loads with an empty placement list.
6. 64 ASCII hex bytes containing SHA-256 over all preceding encoded bytes.

The loader checks the 64 MiB file bound before allocation; it rejects unsupported versions, malformed fields, invalid IDs/digests, non-contiguous sequences, unexpected chunk IDs, invalid sizes, length/count inconsistencies, trailing/truncated data, and checksum mismatch. The checksum detects accidental corruption but is not a signature.

## Operation sequences and failure guarantees

### `ChunkStore::put(id, bytes)`

1. Validate ID and maximum payload size.
2. Acquire the mutex stripe for the destination path (Day 7 local work).
3. Create the root directory, calculate SHA-256, write marker + digest + payload to a sibling temporary file, and flush the stream.
4. Rename the temporary file to the destination.
5. Return `ChunkInfo` on success; remove the temporary on detected write/rename failure.

**Guarantee boundary:** publication is atomic where the platform's rename semantics provide it, but the chunk and parent directory are not fsync'd. Cross-process writers do not coordinate. A replacement rename may behave differently across operating systems and needs platform-specific verification.

### `ChunkStore::get(id)`

1. Validate ID and acquire the destination stripe.
2. Open the chunk, validate the marker, read and bound the payload length, then read the payload.
3. Recalculate the payload digest and compare it to the stored digest.
4. Return bytes only when the header and checksum are valid.

### `FileTransfer::upload(source, fileId, store)`

1. Validate file ID, open source, allocate one reusable 4 MiB input buffer, initialize the whole-file SHA-256 state.
2. Read incrementally; for each non-empty buffer segment, update the whole-file digest, form one chunk vector, compute/persist it using deterministic sequence ID, and append a `ChunkReference`.
3. Finalize the whole-file digest and return `FileManifest`.

It does not call `ManifestStore::save`. Failure after earlier chunks leaves those chunks behind; no garbage collector currently removes them.

### `FileTransfer::download(manifest, store, destination)`

1. Validate manifest shape and destination filename.
2. Create destination parent and a temporary sibling file.
3. For each reference in sequence: fetch chunk, check referenced size and digest, update whole-file digest, and write to temporary output.
4. Check final whole-file digest; flush and close output.
5. Rename temporary output to destination only after all checks pass; clean up temporary output on errors.

The operation protects the destination from partial publication, but it does not fsync the output and directory. Temporary name collision across processes is not addressed yet.

### `ManifestStore::save(manifest)`

On POSIX: validate and encode in memory; acquire the path stripe; create a unique sibling temp with `O_EXCL` and mode `0600`; write all bytes (handling short write and `EINTR`); fsync file; close; rename over target; open and fsync parent directory; close. Pre-rename failures preserve the old target when cleanup succeeds. A directory open/fsync failure occurs after rename: the new manifest may be visible but durability is uncertain. Other platforms currently return an explicit unsupported-platform error.

### `ManifestStore::load()` and stale cleanup

`load` acquires the same path stripe as save, bounds the file size, reads exactly that many bytes, rejects a concurrent-size discrepancy, and strictly decodes/checks the manifest. Stale temp cleanup is an explicit POSIX operation scoped to the target's sibling prefix; it requires sufficient age, a valid PID/sequence name, a regular non-symlink file, and a PID that is not alive. It does not run automatically.

## Day 7 concurrency policy (locally verified)

- A fixed array of 257 `std::mutex` stripes is shared process-wide. An absolute lexically normalized path is hashed to one stripe.
- Same-process operations on an identical normalized path serialize across distinct store objects. Same-chunk writes are last-successful-writer-wins. Same-manifest saves are serialized; readers using `ManifestStore::load` do not overlap same-path publication.
- Stripe collisions only add contention. The table is bounded, but a slow filesystem call blocks other paths colliding on that stripe.
- The policy does not coordinate separate processes or hosts, resolve symlink aliases or case-variant Windows path spellings, make a multi-chunk upload atomic, or establish a distributed conflict rule.
- Lock ordering is currently simple: each operation acquires at most one path stripe and does not acquire another storage path lock while holding it. Preserve this invariant if higher-level operations add locking.

## Day 8 catalog operations

- The data root contains `chunks/` and `manifests/`; each `<file-id>.manifest` is the discoverable catalog entry.
- File IDs are limited to 1–100 ASCII letters, digits, `-`, and `_`. Manifest and tombstone paths reject symbolic links.
- A process-wide 257-stripe catalog mutex keyed by normalized root serializes catalog operations across `FileCatalog` instances in one process. Lock order is catalog-root lock, then the existing per-path chunk/manifest lock. No storage path lock calls back into the catalog, preventing a lock cycle.
- Upload rejects duplicate IDs, stores chunks, then publishes the manifest. Failure before manifest publication can leave orphan chunks; upload is not a multi-chunk transaction.
- List scans regular `.manifest` files, validates each record and filename/ID match, ignores tombstones and sorts by ID.
- Delete renames the manifest to `<id>.manifest.deleting` before removing chunks. A retry resumes cleanup using the tombstone. Missing-file delete is idempotent. The metadata file is hidden immediately, while chunk cleanup may be incomplete until retry succeeds.
- This lock is process-local. Separate processes using the same data root are unsupported concurrently.
- `dfsnode` is built on UNIX platforms, binds to `127.0.0.1`, and handles one HTTP request at a time. It limits headers to 8 KiB, chunk bodies to 4 MiB, and socket reads to two seconds. `/healthz` checks catalog listing; `PUT/GET/DELETE /v1/chunks/<id>` use ChunkStore, whose GET verifies stored checksums. SIGINT/SIGTERM close the listener and stop the loop. The node has no remote manifest/catalog API, authentication, TLS, or cross-host listener.

## Placement candidate ranking

`PlacementPolicy::select_replicas(chunk_id, nodes, replication_factor)` computes SHA-256 over `node_id`, a NUL separator, and `chunk_id`, then sorts candidates by descending digest, with node ID as a deterministic tie-break. It returns the first `replication_factor` distinct nodes. Input node order does not affect the result. `ReplicatedChunkStorage` probes every configured node's `/healthz` before each chunk write and supplies only healthy members to the selector. Health is a point-in-time observation; a node may still fail after the probe.

## Replicated chunk storage and failure semantics

- The UNIX adapter accepts a static node list and replication factor. Endpoint syntax is `host:port`; chunk IDs are restricted before being appended to the HTTP path.
- Each request uses one TCP connection, HTTP/1.1 with `Connection: close`, a three-second connect/read/write timeout, and a response-size cap of 4 MiB plus headers. The node independently caps headers at 8 KiB, bodies at 4 MiB, and reads at two seconds.
- `put_chunk` probes health, computes rendezvous placement over healthy nodes, and sends the chunk sequentially to every selected node. It returns its SHA-256 and ordered node IDs only if every node returns HTTP 201. If fewer healthy nodes than the replication factor are available, it fails before writing that chunk. A later replica failure can leave earlier replicas with orphan chunks. `FileCatalog` does not save the file manifest when `FileTransfer::upload` fails.
- `get_chunk` uses node IDs persisted in the manifest (or recomputes placement for a version 1 manifest) and tries replicas in order until one returns HTTP 200. The node's `ChunkStore::get` verifies its on-disk checksum; `FileTransfer` then verifies manifest chunk and whole-file checksums. A corrupted or unavailable node can be skipped if another selected replica is good.
- `remove_chunk` attempts every selected copy and reports failure if any request fails. Since file deletion first writes a tombstone, retrying `remote-delete` after the node returns finishes cleanup.
- `repair_chunk` reads selected replicas until it finds bytes matching the manifest size and SHA-256, then rewrites any missing/corrupt copy. It processes one chunk and one node request at a time; if no valid source exists or a target is unavailable, it returns an error for the caller to retry. It does not change manifest placement or run in the background.
- The node endpoint map is supplied with each command. It must contain every node ID referenced by a version 2 manifest; version 1 manifests use current placement as a compatibility fallback. Health is checked during writes and explicit repair, not monitored in the background. TLS/authentication and cross-host deployment are not implemented.

## Remaining target modules

| Module | Planned responsibility |
|---|---|
| Membership service | Persist node identities/endpoints and track health beyond write-time probes |
| Background repair and orphan collector | Periodically locate degraded manifests and clean unreferenced chunks under bounded limits |
| Secure cross-host transport | Add authentication/TLS, authorization and an explicit non-loopback deployment configuration |
| Coordinator availability | Define cross-process metadata locking, restart recovery and coordinator failover policy |

The local chunk API and a static-membership file coordinator are present. The current remote workflow is an interview/demo prototype, not a secure production distributed service. The explicit repair command is sequential; remaining work includes background health/repair, orphan collection, cross-process coordination, authentication/TLS and cross-host deployment.

## Test map

| Test file | Invariants covered |
|---|---|
| `tests/unit/checksum_test.cpp` | SHA-256 vectors and empty input |
| `tests/unit/chunk_store_test.cpp` | Chunk round trip, ID/size rejection, checksum corruption, concurrent same-ID writers |
| `tests/unit/file_transfer_test.cpp` | Streaming upload/download, file checksum, invalid/corrupt data and publication behavior |
| `tests/unit/manifest_store_test.cpp` | Format validation, durability/fault injection, recovery, concurrent saves and overlapping reads |
| `tests/unit/file_catalog_test.cpp` | Catalog persistence, ordering, ID validation, delete and tombstone recovery |
| `tests/unit/placement_policy_test.cpp` | Deterministic ranking, distinct replicas and invalid membership/factor rejection |
| `tests/integration/cli_lifecycle.cmake` | End-to-end CLI upload/list/inspect/download/checksum/delete flow |
| `tests/integration/node_api_lifecycle.sh` | Node health, chunk PUT/GET/DELETE, invalid-ID handling and graceful shutdown |
| `tests/integration/distributed_file_lifecycle.sh` | Three-node health-aware placement, single-node repair verification, insufficient-health rejection, checksum-verified repair, read failover and tombstone delete retry |
| `tests/integration/node_invalid_port.sh` | Rejects a numeric port argument that would overflow a 32-bit unsigned integer |

The current GitHub Actions workflow builds with CMake and runs CTest under ASan/UBSan on Ubuntu, including a local two-process multi-node scenario. It does not exercise cross-host networking, authentication/TLS, Windows filesystem replacement semantics, automatic repair, or production-scale load.

On Windows, `scripts/test-container.ps1` builds the pinned Ubuntu test image from `Dockerfile.test` and runs CTest in a disposable container. The image keeps compiler/build output out of the working tree and enables the same sanitizer flags as CI.
