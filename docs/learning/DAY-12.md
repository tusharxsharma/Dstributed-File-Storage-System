# Delivery Day 9 — Point-in-time node health for placement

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

## Verification

- The pinned Ubuntu 24.04 Docker build passed with ASan/UBSan.
- CTest passed **57/57** tests in **5.59 seconds**, including the extended three-node distributed lifecycle.
- `git diff --check` passed before the documentation update.

## Limits and decisions

- Health is probed independently for each chunk, so a long upload can record different replica sets if node health changes between chunks.
- The probe is a point-in-time signal and cannot remove the race between health check and PUT.
- Health checks are sequential and bounded by the existing per-request timeout; the cost grows with configured node count and chunk count.
- There is no background health monitor, automatic repair, quorum write, or cross-host health evidence. A node that fails after a successful commit remains degraded until an explicit recovery feature is added.

## Interview questions

1. **Why probe before selecting replicas?** It avoids wasting a write attempt on a node already known to be unavailable and lets placement use healthy alternatives.
2. **Does a successful probe guarantee a successful write?** No. It is a point-in-time observation; the PUT acknowledgement determines write success.
3. **What happens when fewer healthy nodes than RF respond?** The write fails before uploading that chunk and the file manifest is not published.
4. **Can replica membership vary across chunks?** Yes. Health is probed per chunk, and each chunk's selected IDs are persisted in the manifest.
5. **Does health probing repair a node after failure?** No. It affects new placement only; reads fail over across the saved replicas, but no repair worker exists.

## Next milestone

Add a bounded, explicit repair workflow or document why it is deferred, then finish deployment/setup instructions, metrics/logging choices, workload-based performance evidence, and the final HLD/LLD audit.
