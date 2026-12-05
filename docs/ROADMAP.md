# Roadmap

## Done

- Bounded chunk store with SHA-256 verification and atomic temp-file publication
- Streaming file chunking and verified reconstruction
- Versioned, checksummed manifest format with durable publication, stale-temp recovery and syscall fault injection
- Per-chunk and per-node concurrency control; node quotas
- Length-prefixed TCP RPC; hash-based placement; replication with read fallback
- Content-addressed chunk IDs (deduplication, idempotent writes, verification after every network read)
- File-level distributed upload/download with a manifest commit point
- Per-file replica audit and repair
- Thread-per-connection node server with timeouts and a connection cap
- CI: build, 73 tests under ASan/UBSan, three-node end-to-end demo

## Next

1. Parallel replica writes with a configurable write quorum
2. Consistent hashing with virtual nodes
3. Typed error codes in `Result<T>` instead of message matching
4. Background repair loop and orphan-chunk garbage collection
5. Replicated metadata (Raft), or manifests stored as content-addressed chunks
6. Benchmarks: throughput and latency per chunk size and replication factor, with hardware and method stated
