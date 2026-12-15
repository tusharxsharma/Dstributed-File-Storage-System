# 10-Day Delivery Roadmap

This plan compresses the original 30-day outline into ten daily work sessions for one developer. Delivery days 1–4 cover repository milestones 1–6. Delivery days 5–10 have been verified locally; final remote CI and publication checks remain before the November 29 goal. The repository's dated technical notes retain their original milestone numbers.

The scheduled project goal is November 29, 2026. Each session must finish a coherent, tested increment and update the learning notes. Keep the design as one practical system with clear process boundaries; do not add microservices or Kubernetes.

| Delivery day | Status | Focus | Expected outcome |
|---|---|---|---|
| 1 | Complete | Foundation and file transfer | C++20/CMake, CI, SHA-256 chunk store, bounded-memory upload and verified reconstruction (repository milestones 1–2) |
| 2 | Complete | Metadata persistence | Versioned bounded manifest format, checksum, strict validation and reload (milestone 3) |
| 3 | Complete | Local durability | Unique temp file, file sync, atomic rename and directory sync on POSIX (milestone 4) |
| 4 | Complete | Recovery and fault injection | Conservative stale-temp cleanup and deterministic publication failure tests (milestones 5–6) |
| 5 | Verified locally; remote CI pending | Local concurrency | Define same-chunk and same-manifest writer policy; test concurrent operations across store instances |
| 6 | Verified locally; remote CI pending | Metadata and user interface | Persistent local catalog plus CLI for upload, list/inspect, download and delete; document lifecycle and consistency limits |
| 7 | Verified locally; remote CI pending | Storage-node process | Add a UNIX loopback node process with catalog health, bounded chunk PUT/GET/DELETE, and graceful shutdown |
| 8 | Verified locally; remote CI pending | Node API and placement | Multi-process coordinator uses rendezvous placement, persists per-chunk replica IDs in manifest v2, reads v1 manifests compatibly, requires all selected replica acknowledgements, and handles read failover and retryable deletes |
| 9 | Verified locally; remote CI pending | Failure handling | Probe node health during writes; provide explicit bounded checksum-verified repair and retry behavior; define remaining failure limits |
| 10 | Verified locally; remote CI pending | Operations and final validation | Basic Prometheus counters, Release-mode local transfer baseline, setup/run docs, final architecture/LLD review and full verification |

## Current repository state

Repository milestones 1–6 are implemented and recorded in `docs/PROGRESS.md` and `docs/learning/DAY-01.md` through `DAY-06.md`. Day 7 adds bounded process-local locking; Day 8 adds the persistent local catalog and CLI; Day 9 adds a loopback node chunk API; delivery day 8 adds replicated file commands and persisted placement; delivery day 9 adds write-time health selection and explicit checksum-verified repair; delivery day 10 adds Prometheus counters and a local Release baseline. The 58-test suite passes in the documented Ubuntu 24.04 Docker workflow with ASan/UBSan, including three-node health-aware placement, failover, repair, metrics and invalid-port checks. Remote CI for Days 7–10 is pending publication of the final candidate.

## Scope and completion checks

- Preserve bounded payload memory, checksums, manifest validation and the established durability ordering.
- Keep guarantees explicit: a process-local lock is not a cross-process lock, and POSIX fsync/rename behavior is not a universal power-loss guarantee.
- Use C++20, CMake, GoogleTest and OpenSSL. Docker supplies reproducible build/test/benchmark environments; Prometheus scrapes basic node counters. Add no extra service unless the milestone requires it and it can build and run reproducibly.
- Run the full CI build/test workflow at integration points and fix failures before marking a day complete.
- Include a repeatable local multi-node walkthrough, truthful limitations and exact verification evidence in the final documentation.
- Keep daily learning notes local in this repository until the user begins studying them.
- Never label the project production-ready without matching implementation and evidence.
