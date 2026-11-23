# 10-Day Delivery Roadmap

This plan compresses the original 30-day outline into ten daily work sessions for one developer. Days 1–4 are complete. The repository's technical notes retain their original milestone numbers (Days 1–6) so the implementation history stays accurate; those six milestones fit into the first four delivery sessions. Six delivery sessions remain.

The scheduled project goal is November 29, 2026. Each session must finish a coherent, tested increment and update the learning notes. Keep the design as one practical system with clear process boundaries; do not add microservices or Kubernetes.

| Delivery day | Status | Focus | Expected outcome |
|---|---|---|---|
| 1 | Complete | Foundation and file transfer | C++20/CMake, CI, SHA-256 chunk store, bounded-memory upload and verified reconstruction (repository milestones 1–2) |
| 2 | Complete | Metadata persistence | Versioned bounded manifest format, checksum, strict validation and reload (milestone 3) |
| 3 | Complete | Local durability | Unique temp file, file sync, atomic rename and directory sync on POSIX (milestone 4) |
| 4 | Complete | Recovery and fault injection | Conservative stale-temp cleanup and deterministic publication failure tests (milestones 5–6) |
| 5 | Verified locally; remote CI pending | Local concurrency | Define same-chunk and same-manifest writer policy; test concurrent operations across store instances |
| 6 | Planned | Metadata and user interface | Complete metadata model and a small usable CLI/API for upload, list/inspect, download and delete; document lifecycle and consistency limits |
| 7 | Planned | Storage-node process | Turn the local store into a node process with configuration, health reporting and graceful shutdown |
| 8 | Planned | RPC and placement | Add a small gRPC/Protobuf boundary where dependencies are available; implement deterministic placement and a modest replication factor |
| 9 | Planned | Failure handling | Node health transitions, fault simulation, bounded repair work, idempotency and backpressure |
| 10 | Planned | Operations and final validation | Repeatable multi-node local demo, logs/metrics, deployment instructions, benchmarks with stated workload, final architecture/LLD review and full verification |

## Current repository state

Repository milestones 1–6 are implemented and recorded in `docs/PROGRESS.md` and `docs/learning/DAY-01.md` through `DAY-06.md`. The Day 6 GitHub Actions run passed 40/40 tests with AddressSanitizer and UndefinedBehaviorSanitizer. Day 7 adds bounded process-local locking for chunk and manifest paths; the complete 43-test suite now passes in an Ubuntu 24.04 Docker build with AddressSanitizer and UndefinedBehaviorSanitizer. Remote CI is pending.

## Scope and completion checks

- Preserve bounded payload memory, checksums, manifest validation and the established durability ordering.
- Keep guarantees explicit: a process-local lock is not a cross-process lock, and POSIX fsync/rename behavior is not a universal power-loss guarantee.
- Use C++20, CMake, GoogleTest and OpenSSL. Add gRPC, Docker, PostgreSQL, Prometheus or Grafana only when the upcoming milestone requires them and the project can build and run reproducibly.
- Run the full CI build/test workflow at integration points and fix failures before marking a day complete.
- Include a repeatable local multi-node walkthrough, truthful limitations and exact verification evidence in the final documentation.
- Keep daily learning notes local in this repository until the user begins studying them.
- Never label the project production-ready without matching implementation and evidence.
