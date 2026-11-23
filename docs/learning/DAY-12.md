# Delivery Day 9 — Health-aware placement and explicit repair

- **Date:** November 23, 2026
- **Status:** Locally verified with the full Docker suite; remote CI pending
- **Schedule:** Session 9 of 10; one delivery session remains before November 29

## Goal

Avoid selecting a node that is already unavailable when writing a chunk, while keeping the replication acknowledgement rule explicit.

## Implementation

- Before each chunk write, `ReplicatedChunkStorage` probes each configured node's existing `/healthz` endpoint.
- Only nodes returning HTTP 200 with the expected healthy status are passed to rendezvous placement.
- If fewer healthy nodes than the configured replication factor respond, the chunk write fails before sending payload bytes. The coordinator therefore does not publish the file manifest.
- A selected node can still fail after its health probe. The write acknowledgement remains authoritative; if any selected PUT fails, upload fails and partial orphan chunks may remain.
- `remote-inspect` now prints each chunk's ordered replica node IDs so the saved placement is visible during review and study.
- The integration lifecycle now starts three node processes, takes one offline during an RF=2 upload, checks the manifest records only the healthy pair, checks an upload is rejected when only one node is healthy, and verifies the saved placement can be read after one selected process is stopped.
- Added `remote-repair <file-id> <replicas> <node-id=host:port>...`. For each manifest chunk, it finds a replica whose bytes match the stored size and SHA-256, then rewrites any selected copy that is missing or corrupt.
- Repair is sequential and bounded to one chunk/request at a time. If no verified source is available or a target node is down, the command reports failure and can be retried after recovery.
- The integration test corrupts one replica, runs repair from the intact copy, stops that intact copy, and confirms the repaired copy can serve the file by itself.

## Verification

- The pinned Ubuntu 24.04 Docker build passed with ASan/UBSan.
- CTest passed **57/57** tests in **6.27 seconds**, including the extended three-node health and repair lifecycle and the no-verified-source rejection case.
- `git diff --check` passed before the documentation update.

## Limits and decisions

- Health is probed independently for each chunk, so a long upload can record different replica sets if node health changes between chunks.
- The probe is a point-in-time signal and cannot remove the race between health check and PUT.
- Health checks are sequential and bounded by the existing per-request timeout; the cost grows with configured node count and chunk count.
- There is no background health monitor or automatic repair. Repair is an explicit operator command. There is no quorum write or cross-host health evidence.

## Interview questions

1. **Why probe before selecting replicas?** It avoids wasting a write attempt on a node already known to be unavailable and lets placement use healthy alternatives.
2. **Does a successful probe guarantee a successful write?** No. It is a point-in-time observation; the PUT acknowledgement determines write success.
3. **What happens when fewer healthy nodes than RF respond?** The write fails before uploading that chunk and the file manifest is not published.
4. **Can replica membership vary across chunks?** Yes. Health is probed per chunk, and each chunk's selected IDs are persisted in the manifest.
5. **Does the system repair a damaged replica automatically?** No. `remote-repair` is explicit; it verifies a source against manifest metadata and retries missing/corrupt selected copies sequentially.

## Next milestone

Finish deployment/setup instructions, metrics/logging choices, workload-based performance evidence, and the final HLD/LLD audit. Add repair failure-path coverage if the final test audit finds gaps.
