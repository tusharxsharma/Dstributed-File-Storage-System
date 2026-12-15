# Distributed File Storage (single-host prototype)

A C++20 file store that splits files into chunks, stores copies of each chunk on several storage-node processes, and can read through and repair a failed or corrupted copy. Every node runs on one machine and is reached over loopback. It is a prototype for learning distributed-storage design, not a production system.

![CI](https://github.com/tusharxsharma/Dstributed-File-Storage-System/actions/workflows/ci.yml/badge.svg)

## What it does

- **Chunked, streaming transfer.** Files are split into chunks of up to 4 MiB and streamed, so memory use stays bounded whatever the file size.
- **Integrity checks.** Every chunk and every whole file carries a SHA-256 checksum, verified on each read. Corrupt data is reported, never returned.
- **Replication.** Each chunk is written to N storage nodes (N is chosen per upload). A file becomes visible only after every replica write succeeds.
- **Deterministic placement.** Rendezvous (highest-random-weight) hashing over `(node_id, chunk_id)` picks the nodes. The chosen node IDs are saved in the file's manifest, so later reads and deletes go to where the data actually is.
- **Health-aware writes.** Before writing a chunk, the coordinator checks each node's `/healthz` and places replicas only on healthy nodes.
- **Read failover and repair.** Reads try the next replica when one is down or corrupt. `remote-repair` re-copies missing or corrupt replicas from a verified copy.
- **Crash-safe metadata.** Manifests are written to a temp file, fsynced and atomically renamed. Temp files left behind by a crashed writer are cleaned up only once they are older than a minimum age and their owning process is gone. Deletes leave a tombstone, so an interrupted delete can be resumed.
- **Observability.** Each node serves Prometheus counters at `/metrics`.

## Architecture

```text
             dfsctl (coordinator)
   ┌──────────────────────────────────────┐
   │ FileCatalog: manifests on local disk │
   │ PlacementPolicy: rendezvous hashing  │
   │ ReplicatedChunkStorage: HTTP client  │
   └──────────────┬───────────────────────┘
        PUT/GET/DELETE /v1/chunks/<id>, GET /healthz
        ┌─────────┼──────────┐
        ▼         ▼          ▼
     dfsnode   dfsnode    dfsnode      each node: ChunkStore on its own data dir
     :8081     :8082      :8083        (checksummed chunk files)
```

Upload: split file → for each chunk, probe health → pick N healthy nodes by rendezvous hash → PUT to every replica → after all chunks succeed, publish the manifest (file size, whole-file SHA-256, ordered chunk list with replica node IDs).

Download: load manifest → fetch each chunk from its recorded replicas in order, skipping failures → verify chunk and whole-file checksums → write the output.

Design detail is in [docs/HLD.md](docs/HLD.md) and [docs/LLD.md](docs/LLD.md).

## Limitations

These are deliberate scope limits, not hidden bugs:

- **Single host.** Nodes bind to `127.0.0.1` and have no authentication or TLS.
- **Static membership.** The node list is passed on every command. There's no discovery, background health monitoring or automatic repair.
- **One coordinator.** Manifests live on the coordinator's disk. If it is lost, the metadata is lost.
- **Sequential node server.** Each node handles one request at a time.
- **Orphan chunks.** A failed upload can leave chunks that no manifest references, and there's no garbage collection yet.

## Build and test

Requirements: a C++20 compiler, CMake 3.20+ and OpenSSL development headers. GoogleTest is downloaded at configure time.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DDFS_ENABLE_SANITIZERS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

That runs 58 tests (unit tests plus end-to-end tests that start three node processes) under AddressSanitizer and UndefinedBehaviorSanitizer. On Windows, `.\scripts\test-container.ps1` runs the same suite in an Ubuntu Docker container. The node server and replicated commands need a UNIX build.

## Try it

```bash
# three storage nodes
./build/dfsnode ./node-a 8081 &
./build/dfsnode ./node-b 8082 &
./build/dfsnode ./node-c 8083 &

NODES="node-a=127.0.0.1:8081 node-b=127.0.0.1:8082 node-c=127.0.0.1:8083"

# upload with 2 replicas per chunk, then read it back
./build/dfsctl ./coord remote-upload ./big.bin big 2 $NODES
./build/dfsctl ./coord remote-inspect big
./build/dfsctl ./coord remote-download big ./big.out 2 $NODES

# stop a node and download again: reads fail over to the other replica
# bring it back and repair any missing copies
./build/dfsctl ./coord remote-repair big 2 $NODES
```

There's also a single-directory mode (`dfsctl <dir> upload|list|inspect|download|delete`). All commands are listed in [docs/API.md](docs/API.md).

## Performance

Release build, single node, 64 MiB file, upload plus download in a Docker container: roughly 320–480 MiB/s combined across runs. The method and raw numbers are in [docs/benchmarks](docs/benchmarks/LOCAL-2026-11-23.md). Treat these as a local baseline, not a capacity claim.

## Repository layout

```text
include/dfs/   public headers (common, storage, net)
src/           core library, dfsctl CLI, dfsnode server
tests/         GoogleTest unit tests and shell/CMake integration tests
docs/          API, HLD, LLD, roadmap, benchmark and learning notes
deploy/        Prometheus scrape config
scripts/       Docker test and benchmark runners
```
