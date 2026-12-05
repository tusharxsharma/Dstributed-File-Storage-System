# Architecture

## Layers

| Layer | Type | Responsibility |
|---|---|---|
| Storage primitive | `ChunkStore` | One chunk per file: `DFSCHN1` magic + 64-char SHA-256 + payload. Written to a unique temp file, then `rename`d into place. Every read re-hashes the payload against the stored digest. Per-chunk mutex within a process. |
| Node | `StorageNode` | Node identity marker, payload-byte quota, and the content-address rule: `put(id, bytes)` requires `sha256(bytes) == id`. Re-putting a verified chunk is a no-op; a corrupt record is replaced by verified bytes. |
| Transport | `StorageNodeRpcServer` / `StorageNodeRpcClient` | Length-prefixed binary TCP protocol: `PUT`, `GET`, `STATUS`. Frames capped at 4 MiB + 256 bytes. Server: one thread per connection, at most 32 at once, 5 s socket timeouts. Client: 2 s timeouts, and re-verifies `sha256(bytes) == id` on every GET. |
| Cluster | `DistributedChunkService` | Placement (FNV-1a hash of the chunk ID, then `replication_factor` consecutive nodes in the configured ring), replicated writes, ordered read fallback. |
| Repair | `ReplicaRepairService` | Audit every replica of a chunk; copy a verified replica onto missing/corrupt/unreachable targets; read each repaired copy back. |
| Files | `FileTransfer` | Streams a file into chunks through one 4 MiB buffer, builds the `FileManifest` (ordered chunk IDs, sizes, whole-file SHA-256), reconstructs into a temp file and publishes it only after the whole-file hash matches. Works against any `ChunkRepository` (local or replicated). |
| Metadata | `ManifestStore` / `MetadataCatalog` | Versioned binary manifest format with a trailing SHA-256; durable publication; stale-temp cleanup; syscall fault-injection seam. |
| Facades | `StorageService` (local), `DistributedFileService` (cluster) | Upload = chunks first, manifest last. Download = load manifest, fetch and verify chunks. |

## Upload and download

```text
upload(file_id, source)
  read 4 MiB -> id = sha256(chunk) -> placement(id) -> PUT to each replica node
            (node checks sha256(bytes) == id, quota, atomic write)
  ... repeat until EOF, hashing the whole file as it streams
  all chunks fully replicated  ->  publish manifest (temp, fsync, rename, fsync dir)   <- commit point

download(file_id, destination)
  load manifest (bounded parse, checksum, structural validation)
  for each chunk: try replicas in placement order; first copy with sha256 == id wins
  write to temp file, check whole-file sha256, rename into place
```

## Why content addressing

Before this design, chunk IDs were `file_id-sequence`, and a re-upload under the same file ID overwrote chunks in place. Repair then had to decide which of several readable but different copies was correct, and it used whichever copy it read first. A stale copy could be copied over newer ones.

With `id = sha256(bytes)`:

- There is exactly one correct payload for an ID, and anyone can check it. Repair never has to choose between copies: any copy that verifies is correct.
- Writes are idempotent. Retrying a PUT, or two files sharing a chunk, costs nothing extra (deduplication).
- Corruption anywhere (disk, a buggy writer, the network) shows up as a hash mismatch, checked on the node and again on the client.

This is the same idea Git uses for objects and that content-addressed stores such as IPFS are built on.

## Failure scenarios

| Failure | What happens | Covered by |
|---|---|---|
| Node down during read | Client falls back to the next replica | `DownloadSurvivesOneNodeFailure`, demo step 3 |
| Node down during write | Upload fails and reports which replicas failed; no manifest is published; written chunks become orphans | `put_chunk` error path |
| Replica file deleted | Audit reports `missing`; repair copies it from a healthy replica and reads it back | `RepairCopiesFromSurvivingReplica`, demo step 2 |
| Bit flip in a replica | Node GET fails its checksum (`corrupt`); repair replaces it | `RepairsPayloadChecksumCorruption` |
| Wrong bytes written under an ID | Hash ≠ ID, reported `corrupt` and repaired | `RepairsReplicaWhoseBytesDoNotMatchItsId` |
| Every replica of a chunk lost | Repair reports no source; download fails rather than returning bad data | `ChunkLostOnEveryReplica...` |
| Idle or slow client | Its handler thread times out after 5 s; other clients are served meanwhile | `IdleConnectionDoesNotBlockOtherClients` |
| Too many connections | Extra connections get "server busy" immediately (fail fast, no unbounded threads) | connection cap |
| Crash mid manifest write | Old manifest stays intact (temp + rename); stale temps can be swept | `ManifestStoreTest.Injected*` |
| Crash after rename, before directory fsync | New manifest is visible but durability is uncertain; reported as a distinct error | `InjectedParentDirectorySyncFailure...` |
| Oversized or malformed RPC frame | Rejected before allocation | frame bounds |

## Trade-offs and what I would do next

- **Single metadata owner.** Simple and consistent, but a single point of failure. Next step: replicate the catalog (Raft) or store manifests as content-addressed chunks too, with a small replicated name→manifest-hash map.
- **Modulo placement.** `hash % N` reshuffles most chunks when N changes. Consistent hashing with virtual nodes would move about 1/N of them.
- **Write-all replication, one replica at a time.** Writes are only as available as the least available replica. Writing in parallel with a write quorum W (and read quorum R, W + R > N) would trade some consistency handling for availability and latency.
- **Custom TCP protocol instead of gRPC.** Three operations on bounded binary payloads did not justify generated code and a dependency. It also made framing, partial reads/writes, timeouts and bounds explicit and testable. The cost is no versioning, TLS or auth.
- **String-matched error classification.** Repair sorts failures into missing/corrupt/unavailable by message text. Typed error codes in `Result` would be more robust.
- **No background repair.** Audit/repair runs on demand. A scheduler that scans manifests and repairs under-replicated chunks would make it self-healing.
