# High-Level Design

## Purpose and scope

This project is evolving into a small, interview-ready distributed file storage system. The checked-in implementation provides a local storage library and CLI, plus a same-host multi-process replication prototype using loopback-only storage nodes. This document separates what exists today from the target design so planned behavior is not mistaken for a current guarantee.

## Current system boundary (local workflow and multi-process prototype)

```mermaid
flowchart LR
    User[User / CLI] --> CLI[dfsctl]
    CLI --> Catalog[FileCatalog]
    CLI --> ReplicaStore[ReplicatedChunkStorage]
    ReplicaStore --> Placement[PlacementPolicy]
    ReplicaStore --> NodeA[dfsnode A]
    ReplicaStore --> NodeB[dfsnode B]
    Probe[Write-time /healthz probe] --> Node[dfsnode]
    Prometheus[Prometheus scraper] --> Node
    Node --> Catalog
    Catalog --> FT[FileTransfer]
    FT --> CS[ChunkStore]
    Catalog --> MS[ManifestStore]
    Node --> CS
    CS --> Disk[(Local chunk directory)]
    MS --> Meta[(Local manifest file)]
```

The catalog supports persistent upload/list/inspect/download/delete behavior. UNIX `dfsctl remote-*` commands probe `/healthz` before each chunk write, then use rendezvous placement to replicate across healthy nodes from the statically supplied loopback `dfsnode` set. Manifest v2 stores ordered replica node IDs per chunk; v1 remains readable and uses deterministic placement fallback. The coordinator publishes the file manifest only after every selected replica acknowledges every chunk. Reads fail over across recorded replicas, `remote-repair` restores damaged copies after checksum verification, and deletion can resume from its tombstone. `/metrics` exports process-local Prometheus counters. Health probing and repair are operator-triggered; neither runs in the background. Authentication/TLS and cross-host networking remain unimplemented.

## Target deployment shape

The intended deployment is one executable with clear internal boundaries, plus several instances of that executable for a local multi-node demonstration. It does not require microservices or Kubernetes.

```mermaid
flowchart TB
    Client[CLI / client] --> API[Node API and request validation]
    API --> Catalog[Metadata catalog and placement]
    API --> Transfer[Streaming transfer service]
    Transfer --> Local[(Local chunk store)]
    Catalog --> Metadata[(Durable metadata)]
    Catalog --> RPC[Peer RPC client]
    RPC <--> Peer[Other storage-node process]
    Peer --> PeerDisk[(Peer local chunk store)]
    Monitor[Health, metrics, repair loop] --> Catalog
    Monitor --> RPC
```

In the target design, the catalog owns logical file metadata and placement decisions while each storage node owns its local chunk bytes. The current prototype requires all selected replicas to acknowledge each chunk before committing the manifest; it does not implement quorum writes or a dynamic membership registry.

## Main flows

### Upload (current local catalog path)

1. `dfsctl` validates the command shape; `FileCatalog` validates the safe file ID, rejects duplicates, and serializes operations sharing this root in the process.
2. `FileTransfer` reads at most one 4 MiB buffer at a time.
3. Derive a deterministic chunk ID from file ID and sequence; calculate per-chunk and whole-file SHA-256.
4. `ChunkStore` writes each chunk through a temporary sibling and rename.
5. `FileCatalog` persists the returned ordered manifest with `ManifestStore`; listing and inspection therefore survive process restarts.

### Upload (current multi-process prototype)

1. CLI receives the coordinator root, replication factor and static node IDs/endpoints.
2. For each chunk, probe `/healthz` on configured nodes and pass the healthy snapshot to rendezvous placement.
3. Require HTTP 201 from every selected node and record ordered replica IDs in the manifest.
4. Publish the manifest only after all chunks have succeeded; failed upload can leave orphan chunks.

### Download (current local path)

1. `FileCatalog` loads and validates the manifest.
2. Read chunks in sequence and verify chunk IDs, lengths, per-chunk digest, and whole-file digest.
3. Write to a temporary destination and rename only after complete verification.

### Delete (current local path)

1. Rename the manifest to a `.deleting` tombstone so list/inspect/download no longer discover the file.
2. Remove each referenced chunk; remove the tombstone only after cleanup succeeds.
3. A retry resumes from an existing tombstone. Calls are serialized within one process, not across processes.

### Download (current multi-process prototype)

Use the persisted replica IDs for each chunk, or deterministic selection for a legacy v1 manifest. Try configured endpoints in order; node checksum validation and whole-file validation precede output publication. The endpoint map must include every referenced node ID.

For each chunk, try the recorded replicas in order (or deterministic placement for a legacy v1 manifest), verify the bytes, and continue to another recorded replica after a recoverable node failure. The read path does not run a separate health probe; the request result is the availability signal. Keep chunk ordering and whole-file checksum validation at the transfer boundary.

## Data ownership and consistency

- Chunk bytes are owned by storage nodes; logical file names, versions, ordered chunk references, placement, and replica state belong to the metadata catalog.
- A chunk digest detects accidental corruption; it does not authenticate a writer.
- The current process-local striped mutex serializes operations for the same path only inside one process. It is not a distributed lock.
- FileCatalog also serializes catalog operations for one normalized root in this process; another process can still race the same data directory.
- The current local chunk publication uses rename but does not fsync the chunk or directory. Manifest save requests POSIX file and directory sync in a defined order. Neither is a universal hardware-level power-loss promise.
- The current upload has no transaction spanning all chunks and manifest publication. A failed upload may leave unreferenced chunk files.
- Delete hides metadata before chunk cleanup. If interrupted, retrying delete resumes from the tombstone; there is no orphan-chunk collector yet.
- File versioning, idempotency keys, cross-process metadata coordination, and recovery from correlated failures remain open design areas.

## Availability and failure model

The current library returns explicit errors for malformed metadata, missing/corrupt chunks, I/O failures, and publication uncertainty after manifest rename. The prototype fails closed when fewer healthy nodes than the replication factor respond, reads from surviving recorded replicas, and supports explicit sequential repair when a valid source remains. It assumes the local filesystem and coordinator metadata remain available. It does not claim availability under correlated disk, network, or metadata-store failures.

## Scale and resource bounds

- Payload memory is bounded to one 4 MiB input buffer plus the current chunk and bounded read buffers; manifests are separately capped at 64 MiB and 300,000 chunk records.
- The local path-lock registry is a fixed 257 mutex stripes.
- The target should bound network buffers, in-flight chunk requests, retry queues, and repair concurrency; backpressure must be explicit.
- The project targets a reproducible local multi-node demo and a single-node deployment. Large-cluster scheduling, automatic rebalancing, and cloud-scale control planes are out of scope.
- The current loopback-only endpoint configuration is not a cross-host or AWS deployment profile. No cloud infrastructure files are provided until authentication, transport security, and an intentional bind/network policy exist.

## Security boundary

Current chunk/file IDs are restricted to filename-safe characters, and manifest input is size-bounded and checksummed. There is no authentication, authorization, encryption in transit, signed metadata, quota enforcement, or multi-tenant isolation yet. Do not expose the current library directly to an untrusted network.

## Key design decisions

1. Keep payloads on disk as bounded chunks instead of loading a whole file into memory.
2. Keep the first implementation in C++20 and CMake, with explicit storage interfaces and failure injection.
3. Introduce networking only after local storage and metadata invariants are clear.
4. Keep one deployable system with process boundaries for node-to-node communication; avoid a service-per-feature architecture.
5. Add databases, RPC frameworks, containers, and monitoring only when the milestone has a concrete need and reproducible build path.

## Further detail

See [LLD.md](LLD.md) for current class responsibilities, formats, operations, locking, and failure-state details. See [ARCHITECTURE.md](ARCHITECTURE.md) for the chronological milestone notes and [ROADMAP.md](ROADMAP.md) for delivery status.
