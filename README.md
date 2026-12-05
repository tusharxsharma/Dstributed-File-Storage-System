# Distributed File Storage System

A distributed file store written in C++20. It splits files into 4 MiB chunks, names each chunk by the SHA-256 of its content, replicates the chunks across storage-node processes over a custom TCP protocol, and keeps the files readable when a node goes down. An audit/repair command finds lost or corrupted replicas and copies them back from a healthy one.

The project focuses on correctness under failure: atomic and durable writes, end-to-end checksums, bounded memory and message sizes, fault-injection tests, and limitations stated explicitly.

```text
                dfs_cluster_cli  (upload / download / audit / repair)
                       |
             DistributedFileService
           /           |            \
  MetadataCatalog   FileTransfer   ReplicaRepairService
  (file manifests)  (chunking +    (audit + repair)
                     verification)
                       |
             DistributedChunkService  (placement, replication, read fallback)
                       |   length-prefixed TCP RPC
        +--------------+--------------+
   dfs_rpc_node    dfs_rpc_node    dfs_rpc_node
   StorageNode     StorageNode     StorageNode   (quota, content-address check)
   ChunkStore      ChunkStore      ChunkStore    (temp file + rename, SHA-256 header)
```

## What it does

- **Streaming chunking.** Files are read through one reusable 4 MiB buffer, so memory use does not grow with file size.
- **Content-addressed chunks.** A chunk's ID is the SHA-256 of its bytes. Nodes reject a chunk whose bytes don't hash to its ID, and clients check the hash again after every network read. Identical chunks are stored once (deduplication), and two replicas with the same ID can only differ through corruption.
- **Replication with read fallback.** Each chunk goes to `replication_factor` distinct nodes, chosen by hashing the chunk ID. A read tries those nodes in order and returns the first copy that verifies.
- **Manifest commit point.** A file's manifest (ordered chunk list, sizes, whole-file SHA-256) is published only after every chunk is fully replicated. A reader never sees a file whose chunks weren't all written.
- **Durable metadata.** Manifests use a versioned, checksummed binary format, written as temp file → `fsync` → `rename` → `fsync(directory)`, with fault-injection tests for every step.
- **Audit and repair.** Reads every replica of every chunk of a file, reports missing/corrupt/unavailable copies, and copies verified bytes onto under-replicated nodes, then reads each new copy back to confirm it.
- **Concurrent storage nodes.** Each connection is handled on its own thread with socket timeouts and a connection limit, so a slow or idle client cannot block a node.

## Build and test

Requirements: a C++20 compiler, CMake 3.20+, OpenSSL development headers.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DDFS_ENABLE_SANITIZERS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure      # 73 GoogleTest cases, ASan + UBSan
bash scripts/demo-multi-node.sh demo-run build  # three-node end-to-end demo
```

GoogleTest is fetched by CMake on the first configure. CI (GitHub Actions) runs the build, the tests under AddressSanitizer and UndefinedBehaviorSanitizer, and the three-node demo on every pull request.

## Run a cluster

Start three storage nodes (each in its own terminal; type `quit` to stop one):

```bash
./build/dfs_rpc_node node-a ./nodes/node-a 127.0.0.1 7101
./build/dfs_rpc_node node-b ./nodes/node-b 127.0.0.1 7102
./build/dfs_rpc_node node-c ./nodes/node-c 127.0.0.1 7103
```

Describe the cluster in a config file:

```text
# cluster.conf
metadata ./cluster-metadata
replication_factor 2
node node-a 127.0.0.1 7101
node node-b 127.0.0.1 7102
node node-c 127.0.0.1 7103
```

Then use the cluster:

```bash
./build/dfs_cluster_cli cluster.conf upload  report ./report.pdf
./build/dfs_cluster_cli cluster.conf inspect report
./build/dfs_cluster_cli cluster.conf download report ./restored.pdf
./build/dfs_cluster_cli cluster.conf audit   report
./build/dfs_cluster_cli cluster.conf repair  report
./build/dfs_cluster_cli cluster.conf list
```

The demo script does all of this automatically: it uploads a 10 MiB file, deletes a replica and repairs it, then stops a node and downloads the file again.

A single-machine mode without networking is also available: `./build/dfs_cli ROOT upload|download|list|inspect ...`.

## Limitations

These are deliberate scope limits, listed so nobody mistakes the prototype for production storage:

- **Metadata has a single owner.** Manifests live in one coordinator's catalog (like a GFS master / HDFS NameNode without the replication). Losing it loses the file-to-chunk mapping.
- **Static membership.** Placement is `hash(chunk_id) % N` over a fixed node list. Adding a node moves most chunks; consistent hashing would fix that.
- **All-replica writes, written one after another.** An upload succeeds only if every replica write succeeds. There is no quorum and no parallel fan-out yet.
- **Partial uploads leave orphan chunks.** No garbage collector.
- **Chunk files are atomic but not fsync'd.** Manifests are fsync'd; chunk payloads rely on replication instead.
- **Trusted network only.** The TCP protocol is plaintext and unauthenticated.
- **POSIX only** (Linux/macOS).

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the design and the failure analysis, and [docs/ROADMAP.md](docs/ROADMAP.md) for what's next.
