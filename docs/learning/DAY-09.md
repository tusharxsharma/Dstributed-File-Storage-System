# Day 9 — Storage-node process and chunk API

- **Date:** November 23, 2026
- **Status:** Local Docker build and automated API lifecycle test passed; remote CI pending
- **Delivery schedule:** Session 7 of 10

## Goal

Move from a library and local CLI to a long-running node process with a health signal and bounded chunk operations, without claiming the full distributed file API is complete.

## What changed

- Added UNIX-only executable `dfsnode <data-root> [port]` (default port 8081).
- It constructs `FileCatalog` and `ChunkStore`, then binds a minimal HTTP listener to `127.0.0.1`.
- `GET /healthz` calls `FileCatalog::list()`. It returns HTTP 200 and `{"status":"ok"}` on success, or 503 on catalog failure.
- `PUT/GET/DELETE /v1/chunks/<id>` write, checksum-verify/read, and delete a chunk. Bodies are bounded to 4 MiB and headers to 8 KiB.
- The process handles one request at a time. Socket reads are bounded by a two-second timeout; each connection is closed after one request.
- SIGINT/SIGTERM close the listening socket and exit the accept loop with a shutdown message.
- Added an automated node integration test and updated the API/HLD/LLD with implemented behavior and its limits.

## Code map

| File | Responsibility |
|---|---|
| `src/node/main.cpp` | Bounded HTTP parsing, chunk routes, health, port parsing and signal shutdown |
| `tests/integration/node_api_lifecycle.sh` | Health, chunk write/read/delete, missing chunk, invalid ID and graceful shutdown |
| `CMakeLists.txt` | Builds `dfsnode` and registers its UNIX lifecycle test |
| `docs/API.md` | Start command, HTTP routes, response codes and limits |
| `docs/HLD.md`, `docs/LLD.md` | Current node boundary and remaining distributed design |

## Verification

- Rebuilt with the pinned Ubuntu 24.04 image, C++20, GCC 13.3, CMake 3.28.3, ASan and UBSan.
- The complete CTest suite passed **51/51** in **4.36 seconds**, including the automated node API lifecycle test.
- Separately exercised the node: chunk PUT returned 201, GET returned the original bytes with HTTP 200, DELETE returned 200, and SIGTERM produced the graceful shutdown log.
- The endpoint binds to container loopback. Host port forwarding did not connect, as expected with the local-only default.

## Design decisions and limits

1. **Keep the API local-only:** bind to loopback until a security boundary exists; the chunk routes have no authentication or TLS.
2. **Use catalog readability as the health signal:** this confirms metadata listing works, but does not prove every chunk is intact or there is free capacity.
3. **Keep requests sequential:** the service has simple routes and explicit size/time limits; concurrency and backpressure should follow measured need.
4. **No file catalog over HTTP yet:** `dfsctl` still accesses the local data root directly. Cross-process coordination is absent, so do not operate the CLI and node against the same root concurrently during writes.
5. **No distributed metadata:** placement, replicas, node identity, repair and remote file operations remain future work.

## Interview questions

1. **What does `/healthz` prove?** The catalog can list and validate manifest files at that instant; it does not validate all chunk bytes.
2. **Why bind to loopback?** To avoid exposing unauthenticated chunk operations before defining who may reach the node.
3. **How does shutdown interrupt `accept`?** The signal handler marks shutdown and closes the listening socket, causing the loop to exit.
4. **Why cap request sizes?** It bounds memory and avoids accepting arbitrarily large payloads into one operation.
5. **Why is this not the distributed file API?** It serves raw local chunks only; there is no remote catalog, placement, replication, or client routing.

## Hands-on exercises

1. Design `/livez` and `/readyz` separately; decide whether readiness should include a sampled chunk read.
2. Add configurable bind addresses only after documenting network access and authentication.
3. Design a metadata API with deadlines, idempotency, and explicit failure responses.
4. Add request concurrency only after measuring a workload and defining backpressure.

## Revision flashcards

- **Q:** Which HTTP routes exist? **A:** `GET /healthz` and `PUT/GET/DELETE /v1/chunks/<id>`.
- **Q:** What does a successful GET verify? **A:** The chunk's stored SHA-256 checksum.
- **Q:** Is the API remotely reachable by default? **A:** No, it binds to `127.0.0.1`.
- **Q:** Is this a distributed file service? **A:** No; it's a local chunk process without metadata placement or replication.
- **Q:** How many tests passed? **A:** 51 CTest checks with ASan/UBSan, including an automated node lifecycle test.

## Next milestone

Build a small file metadata API and explicit multi-node placement only after defining replica acknowledgements, retry behavior, and how clients locate nodes.
