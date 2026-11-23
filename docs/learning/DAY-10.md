# Delivery Day 8 — Rendezvous placement selector

- **Date:** November 23, 2026
- **Status:** Selector implemented and locally tested; distributed integration remains in progress
- **Schedule:** Delivery session 8 of 10; RPC/coordinator, failure handling and final operations remain

## Goal

Add a small deterministic policy that selects replica candidates from a supplied healthy-node snapshot, while keeping health discovery and replica I/O in their own unimplemented coordinator boundary.

## What changed

- Added `StorageNode` (`node_id`, `endpoint`) and `PlacementPolicy::select_replicas(chunk_id, nodes, replication_factor)`.
- Score each node with SHA-256 over `node_id`, a NUL separator, and the chunk ID. Sort by descending digest; break ties by node ID.
- Return the first requested nodes. Reject empty chunk IDs, no nodes, empty fields, duplicate node IDs, zero replication, and a replication factor larger than the supplied node set.
- Added tests for deterministic ordering independent of input order, selecting all distinct members, and invalid membership/factor cases.

## Code map

| File | Responsibility |
|---|---|
| `include/dfs/storage/placement_policy.hpp` | Node descriptor and selector API |
| `src/core/placement_policy.cpp` | SHA-256 rendezvous scoring and deterministic rank |
| `tests/unit/placement_policy_test.cpp` | Determinism, distinctness and validation |
| `docs/LLD.md` | Algorithm and caller responsibilities |
| `docs/ARCHITECTURE.md` | Prototype boundary and missing coordinator work |

## Verification

- The pinned Ubuntu 24.04 container configured and built the project with C++20, GCC 13.3, ASan and UBSan.
- CTest passed **54/54** tests in **4.88 seconds**, including three placement-policy tests and the CLI/node integration tests.

## Important boundary

This selector is currently a prototype helper. It does not query health, filter unhealthy nodes itself, talk to `dfsnode`, upload replicas, persist node assignments, enforce acknowledgement counts, or restore replicas after failure. There is still no end-to-end distributed file write or read, so the repository must not be described as a verified distributed system yet.

## Interview questions

1. **Why rendezvous hashing?** Each key scores each node independently, making rank deterministic and reducing remapping when membership changes compared with simple modulo hashing.
2. **Why include node ID in the score?** The same chunk maps to different scores on different nodes.
3. **What happens when a node is added?** Existing relative node ranks remain stable; a new high-scoring node may enter the top replica set.
4. **Does this class determine health?** No; callers must provide a current healthy-node snapshot.
5. **Does selection mean data is replicated?** No; selection only produces candidates. The coordinator must perform writes and verify acknowledgements.

## Hands-on exercises

1. Add a movement test showing how many chunk assignments change after adding a node across a large fixed key set.
2. Add explicit node weights and compare weighted rendezvous with the current equal-weight rule.
3. Build a remote client that writes each chunk to the selected nodes and returns success only when the documented acknowledgement rule is met.
4. Persist placement in file manifests so downloads can locate replicas after restart.

## Revision flashcards

- **Q:** What does this policy return? **A:** An ordered list of distinct replica candidates.
- **Q:** How is rank calculated? **A:** SHA-256 over node ID, a NUL delimiter, and chunk ID; highest digest first.
- **Q:** Is selection aware of node health? **A:** Only through the supplied node snapshot.
- **Q:** Does it write or repair replicas? **A:** No, those are coordinator responsibilities.

## Next milestone

Implement the remote file coordinator and replica acknowledgement flow; keep deadline scope explicit and only claim multi-node behavior after a repeatable test launches multiple processes and proves recovery from one node failure.
