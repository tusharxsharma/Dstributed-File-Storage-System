# Architecture

## Current milestone: local catalog and CLI over the single-node store

The local storage layer isolates chunk persistence behind ChunkStore. Each chunk is limited to 4 MiB, written to a temporary file, and renamed into place. The record contains a format marker, a SHA-256 digest, and the payload. Chunk IDs are restricted to safe filename characters.

FileTransfer builds on that primitive. Upload reads a source file incrementally into one reusable 4 MiB buffer, stores each non-empty block under a deterministic file-and-sequence chunk ID, and returns an ordered in-memory FileManifest. The manifest records total bytes, per-chunk sizes and checksums, and a SHA-256 checksum for the complete file. Download validates manifest structure before reading chunks, verifies each chunk against both the chunk-store record and manifest, writes to a temporary destination, verifies the complete-file digest, and only then renames the temporary output into place.

ManifestStore persists a bounded, checksummed version-2 binary format and remains compatible with version 1. Version 2 records ordered replica node IDs with each chunk reference; version 1 loads with no placement metadata and uses the current deterministic selector as a compatibility fallback. The loader checks the file-size bound before allocation, rejects unsupported versions and invalid lengths/counts, verifies the metadata checksum, and validates the reconstructed manifest.

Chunk writes still use temporary sibling files followed by rename and do not claim power-loss durability. ManifestStore::save is hardened on POSIX: it creates a unique temporary sibling with exclusive creation, writes all bytes, fsyncs the temporary file, closes it, renames it over the destination, then fsyncs the containing directory. A successful save therefore requests durable publication in the filesystem ordering supported by these calls; actual hardware/filesystem guarantees vary. If the directory fsync fails after rename, the new manifest may already be visible but durability is uncertain. Stale temporary-file recovery is available as an explicit, target-scoped POSIX sweep with a 24-hour default age threshold and owner-PID liveness check; it ignores symlinks and malformed names. Cross-platform replacement policy, PID-reuse/race hardening, and destination locking still need work. ChunkStore has not yet adopted this durability sequence.

## Upload, persistence and download data flow

~~~text
Upload:
source file -> reusable 4 MiB buffer -> per-chunk SHA-256 + whole-file SHA-256
            -> ChunkStore::put -> ordered FileManifest (memory)
            -> ManifestStore::save -> versioned/checksummed manifest file

Recovery/download:
ManifestStore::load -> bounded parse + metadata checksum + structural validation
                   -> FileManifest -> ChunkStore::get -> per-chunk checks
                   -> temporary output + whole-file SHA-256 -> rename to destination
~~~

## Target architecture

~~~text
Client
  |
  v
API / Coordinator  ---- Metadata Store
  |                       (PostgreSQL)
  |
  +---- Storage Node A
  |       +-- chunk files
  |
  +---- Storage Node B
  |       +-- replicated chunks
  |
  +---- Storage Node C
          +-- chunk files

Coordinator / Repair Worker
  +-- placement decisions
  +-- replica health checks
  +-- repair and rebalancing
~~~

## Planned metadata model

- File: logical file ID, owner, size, chunking parameters, version.
- Chunk: content ID, size, SHA-256, placement and replica state.
- Node: node ID, endpoint, capacity, available bytes, health state.
- Replica: chunk ID, node ID, state, last verified time.

## Design decisions

- Chunk payloads are kept separate from file-level metadata.
- A fixed maximum chunk size bounds the amount of payload data handled by one storage operation.
- The upload path does not retain the entire source file in memory. Manifest metadata still grows with the number of chunks.
- Chunk checksums detect per-chunk corruption; the whole-file checksum detects incorrect order, missing bytes, or a manifest that references a different complete payload.
- The version-1 manifest uses a small explicit binary format instead of adding a serialization dependency before the storage semantics are settled. Integers are little-endian and strings are length-prefixed.
- Manifest parsing is bounded to 64 MiB and 300,000 chunk records before large allocations are attempted.
- A final manifest checksum detects accidental metadata corruption. It is not a MAC or signature and does not authenticate the manifest's source.
- Download publishes output only after every chunk and the complete file checksum pass.
- Client-facing APIs and storage-node protocols are separate boundaries.
- Replication policy, quorum semantics, and consistency guarantees must be explicit before being advertised.
- Failed operations must leave enough state for reconciliation rather than silently losing metadata or data.

## Day 5 recovery hygiene

ManifestStore can explicitly scan only the sibling temporary-file prefix associated with its target manifest. The sweep requires both an age threshold and a dead owner PID, skips symlinks/non-regular files and malformed names, and is idempotent. It is not invoked automatically by save/load. This is a conservative local policy, not a cross-host lock or proof against every PID-reuse race. ChunkStore temporary-file naming is not covered by this sweep. The deletion itself is best-effort and is not directory-fsync'd.


## Day 6: deterministic fault injection

ManifestStore now accepts an injected operations object for temporary-file creation, write, file/directory fsync, close, rename, parent-directory open and recovery removal. Normal construction uses POSIX wrappers. Tests override one operation at a time and assert the pre-rename preservation invariant or the post-rename visible-but-durability-uncertain outcome. This is a test seam, not a new platform-independent durability guarantee. ChunkStore and transfer operations are not covered.

## Day 7: process-local path serialization

ChunkStore reads and writes to the same normalized destination path are serialized by a bounded process-wide striped mutex table. ManifestStore save, load and stale-temp cleanup use the same path-lock helper. The table has a fixed number of stripes, so lock memory does not grow with the number of chunk IDs; unrelated paths can occasionally share a stripe and wait briefly. Locking by path rather than by object means two store instances in the same process coordinate when given equivalent paths.

This policy defines same-process behavior: same-chunk writes are serialized and therefore last-writer-wins, same-manifest saves are serialized, and a read in this process does not overlap a write to the same path. It does not prevent another process or host from writing the same files. A striped lock also is not a transaction across all chunks in a file upload; concurrent uploads using the same file ID can interleave chunk publications. Higher-level upload transactions and cross-process locking remain future work.

## Day 8: persistent local catalog and CLI

`FileCatalog` composes file transfer with chunk and manifest storage. The data root has `chunks/` and `manifests/`; valid manifest files are the discoverable entries. `dfsctl` now supports upload, list, inspect, download, and delete. Catalog operations for one normalized root serialize within the process and acquire the root lock before storage path locks.

Delete first renames the manifest to a `.deleting` tombstone, then removes referenced chunks, then removes the tombstone. A repeated delete resumes cleanup. This improves retryability but is not a transaction with rollback: metadata becomes hidden before all chunk deletion completes. Failed uploads may likewise leave unreferenced chunks. Cross-process coordination and orphan collection are not implemented. The original `dfsctl` commands remain a local single-node interface; the later `remote-*` commands use the node service and coordinator described below.

## Day 9: local node process and chunk API

The UNIX `dfsnode` executable owns a `FileCatalog` and `ChunkStore`, listening on `127.0.0.1` for `/healthz`, `/metrics`, and `PUT/GET/DELETE /v1/chunks/<id>`. Chunk bodies are bounded to 4 MiB, headers to 8 KiB, and GET validates the stored checksum. It exits its accept loop on SIGINT/SIGTERM. The server is sequential and local-only; there is no authentication/TLS, remote file catalog, or cross-process coordination. Node identities are supplied statically by the coordinator. Health-aware placement and the replicated file workflow are implemented in the following delivery milestone.

## Delivery Day 8: rendezvous placement and replicated coordinator

`PlacementPolicy` ranks a supplied node snapshot using SHA-256 rendezvous scores over `(node_id, chunk_id)` and chooses the requested number of distinct candidates. Before each chunk write, the UNIX `ReplicatedChunkStorage` adapter probes `/healthz` and selects from the current healthy snapshot. Version 2 manifests persist the resulting ordered node IDs; version 1 remains readable through deterministic-selection fallback. Remote reads fail over across selected nodes, and `remote-repair` verifies chunks against the manifest before restoring missing or corrupt copies sequentially. Tombstones make interrupted deletes retryable. The automated three-node lifecycle covers insufficient-health rejection, healthy-node placement, repair, node-down read failover, and delete retry. Current verification is 58/58 CTest tests in the pinned Ubuntu container with ASan/UBSan, including numeric port-overflow rejection. Background health monitoring, automatic repair, cross-host networking and transport security remain out of scope.
