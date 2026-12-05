# Changelog

## 0.2.0 — December 2026

- Distributed file upload/download: files are chunked, replicated across nodes, and committed by publishing the manifest after every chunk is fully replicated.
- Content-addressed chunk IDs (`sha256(bytes)`). Nodes reject mismatched IDs, clients re-verify every read, and identical chunks are deduplicated. Repair copies any verified replica instead of picking the first readable one.
- Removed the separate repair-PUT operation: an ordinary verified PUT now replaces corrupt records.
- Storage-node server handles each connection on its own thread, with 5 s socket timeouts and a 32-connection cap. Previously one idle client could block a node.
- `dfs_cluster_cli` now works on files and reads the cluster from a config file. `dfs_repair_cli` was folded into it as `audit` / `repair`.
- Removed the `dfs_node` interactive console; `dfs_rpc_node` is the storage-node process.
- Demo script exercises a 10 MiB multi-chunk file, replica loss and repair, and reading with a node stopped.

## 0.1.0 — November 2026

- Bounded SHA-256-verified chunk store with atomic temp-file publication.
- Streaming chunking and verified reconstruction.
- Versioned, checksummed manifest format; durable publication (fsync file + directory); stale-temp recovery; syscall fault injection.
- Per-chunk locking; metadata catalog and local CLI.
- Storage-node process with identity and quota.
- TCP RPC, hash-based placement, replication with read fallback; replica audit and repair.
- GitHub Actions CI with ASan/UBSan and a three-node demo.
