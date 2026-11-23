# Delivery Day 8 — Replicated file coordinator

- **Date:** November 23, 2026
- **Status:** Locally verified in a two-process Docker integration test; remote CI pending
- **Schedule:** Session 8 of 10; two delivery sessions remain through November 29

## Goal

Connect deterministic placement and the node chunk API to the existing bounded file-transfer/catalog path, then test the whole lifecycle across separate node processes.

## What changed

- Added a `ChunkStorage` interface used by `FileTransfer` for chunk writes, reads and deletes. `ChunkStore` remains the local implementation.
- Added `ReplicatedChunkStorage` on UNIX. It ranks the supplied static node list with rendezvous hashing, writes each chunk to every selected node, reads from selected nodes in order, and attempts removal on every selected node.
- The client uses HTTP/1.1 over POSIX sockets with bounded endpoint parsing, connect/send/read timeouts, a response-size cap, and binary-safe bodies.
- Added `FileCatalog(root, chunk_storage)` so coordinator metadata remains local while chunk payloads use the replicated adapter.
- Added `dfsctl remote-upload`, `remote-list`, `remote-inspect`, `remote-download`, and `remote-delete`.
- Manifest publication is the file-level commit point after every selected replica has acknowledged every chunk. Partial writes can leave orphan chunks but do not publish the file.
- Downloads try replica candidates in deterministic order. The node verifies its stored chunk checksum, then `FileTransfer` verifies manifest references and the whole-file checksum before publishing the destination.
- Delete hides the manifest in a tombstone before remote cleanup; retrying after a node returns finishes cleanup.
- Added a two-node CTest scenario for failed replica writes, checksum fallback, stopped-node read failover, and retryable deletion.

## Data flow

```text
dfsctl remote-upload
  -> FileCatalog (coordinator manifests)
  -> FileTransfer (bounded stream + file digest)
  -> ReplicatedChunkStorage
  -> PlacementPolicy (stable node IDs + chunk ID)
  -> dfsnode PUT on each selected replica

remote-download:
  manifest -> selected node GET attempts -> per-chunk digest -> whole-file digest -> atomic output publish
```

## Code map

| File | Responsibility |
|---|---|
| `include/dfs/storage/chunk_storage.hpp` | Transfer-facing storage contract and 4 MiB limit |
| `include/dfs/storage/replicated_chunk_storage.hpp` | Replicated adapter interface |
| `src/core/replicated_chunk_storage.cpp` | HTTP socket client, request bounds, placement-based writes/read fallback/delete |
| `src/core/file_transfer.cpp` | Uses storage contract while retaining bounded streaming and checksums |
| `src/core/file_catalog.cpp` | Injects selected storage implementation and persists metadata locally |
| `src/cli/main.cpp` | Remote file commands and node-list parsing |
| `tests/integration/distributed_file_lifecycle.sh` | Two node processes, replica failure, failover and delete retry |
| `docs/API.md`, `docs/HLD.md`, `docs/LLD.md` | Commands, architecture, protocol and limitations |

## Verification

- Ran `scripts/test-container.ps1` against the pinned Ubuntu 24.04 image with C++20, ASan and UBSan.
- Configure and build passed; **57/57** CTest tests passed in **5.59 seconds**, including manifest v1 compatibility and v2 placement persistence checks.
- The distributed lifecycle test launches two node processes, writes a multi-chunk file to both selected replicas, reads it back, corrupts the preferred replica and verifies fallback, stops the preferred node and verifies another fallback, observes a failed delete and tombstone, restarts the node, and completes deletion on retry.
- The test also stops a node during upload and verifies the coordinator did not publish the manifest when every selected replica did not acknowledge.

## Commit and failure boundaries

- **Write policy:** require all selected replicas. This is intentionally strict for the prototype; it does not implement quorum semantics.
- **Read policy:** return the first successful selected replica after the node checksum passes. `FileTransfer` still verifies expected size/digest and full-file digest.
- **Delete policy:** attempt all selected copies and keep the tombstone if any request fails. Retry after node recovery.
- **Partial upload:** earlier replica chunks may be orphaned after a later request fails. An orphan collector is not present.
- **Placement metadata:** version 2 manifests now persist ordered replica node IDs per chunk; endpoints must still be configured for every referenced ID. Version 1 manifests use current deterministic placement as a compatibility fallback.

## Important limitations

- `dfsnode` and the remote client are POSIX/UNIX-only. The node binds to loopback; the automated multi-node test uses separate processes on the same host.
- There is no authentication, TLS, cross-host deployment mode, background health monitoring, durable membership registry, coordinator failover, background repair, or backpressure queue. A later milestone adds a point-in-time health probe during writes.
- A checksum failure and a missing node both cause that replica request to fail; the adapter tries another selected replica but does not repair the failed copy.
- This is an interview/demo prototype, not production-ready distributed storage.

## Interview questions

1. **Why abstract chunk storage?** It lets local and replicated implementations share one bounded file-transfer path and checksum policy.
2. **When is a remote file visible?** Only after every chunk has reached all selected replicas and the coordinator manifest is durably published.
3. **What if the second replica fails after the first write?** Upload fails and no manifest is published; the first replica may retain orphan chunks.
4. **How does read failover work?** The adapter retries selected nodes in deterministic order; the local chunk store validates the payload, then the transfer layer validates manifest and file checksums.
5. **How are old replicas located?** Version 2 manifests retain replica node IDs; each command must provide endpoints for those IDs. Legacy version 1 manifests still use deterministic selection.
6. **Does the integration prove cross-host availability?** No. Both node processes run on one host and bind to loopback.

## Hands-on exercises

1. Add explicit node health discovery and define behavior when a referenced replica is unavailable.
2. Add bounded repair attempts and define idempotency behavior for partial writes and deletes.
3. Add a quorum mode and compare its visibility guarantees with the current all-replicas rule.
4. Design bounded background repair with retry caps, backoff, and a report-only dry run.
5. Add TLS/authentication and a private-network bind configuration before enabling cross-host tests.

## Revision flashcards

- **Q:** Which storage implementations satisfy `ChunkStorage`? **A:** The local `ChunkStore` and the UNIX `ReplicatedChunkStorage`.
- **Q:** What is the upload acknowledgement rule? **A:** All selected replicas must return success for each chunk before the manifest is saved.
- **Q:** Does a failed upload roll back prior chunk writes? **A:** No; they may remain as orphans, while no file manifest becomes visible.
- **Q:** What is verified on read? **A:** Stored chunk checksum, manifest chunk digest/size, and whole-file checksum.
- **Q:** Is replica placement self-describing? **A:** Version 2 manifests store ordered node IDs per chunk. The caller must still configure endpoints for those IDs. Version 1 manifests use deterministic placement as a compatibility fallback.

## Next milestone

Address node health and membership stability, add bounded repair or document why it remains deferred, and prepare an operational local demo without overstating cross-host or security guarantees.
