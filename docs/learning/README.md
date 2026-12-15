# Study guide

These notes follow the project from a local chunk store to a same-host multi-process replication prototype. Read them in order; later notes build on the storage guarantees and limitations introduced earlier.

## Learning path

| Notes | Topic | What to understand |
|---|---|---|
| [Day 1](DAY-01.md) | Repository and chunk store | C++20 layout, SHA-256, safe chunk IDs, atomic chunk publication |
| [Day 2](DAY-02.md) | Streaming file transfer | Bounded-memory upload, ordered chunks, whole-file verification |
| [Day 3](DAY-03.md) | Manifest format | Versioning, bounds checks, checksums, strict decoding |
| [Day 4](DAY-04.md) | Durable metadata writes | Temporary files, rename, POSIX sync ordering and its limits |
| [Day 5](DAY-05.md) | Stale temporary cleanup | Conservative ownership and age checks during recovery |
| [Day 6](DAY-06.md) | Fault injection | Testing write, sync, close, rename and cleanup failures |
| [Day 7](DAY-07.md) | Local concurrency | Process-local path locks and the limits of that guarantee |
| [Day 8](DAY-08.md) | Persistent catalog and CLI | Local file lifecycle, tombstones and retryable deletion |
| [Day 9](DAY-09.md) | Storage node | Loopback HTTP chunk API, request bounds and graceful shutdown |
| [Day 10](DAY-10.md) | Rendezvous placement | Deterministic replica selection from static membership |
| [Day 11](DAY-11.md) | Replicated coordinator | Persisted placement, replica acknowledgements, read failover and delete retry |
| [Day 12](DAY-12.md) | Health-aware writes and repair | Point-in-time health selection, checksum-verified explicit repair, failure limits |

Days 1–9 record the original technical milestone numbering and delivery days 1–7. Days 10–12 cover delivery days 8–9. Their status lines describe the state at that milestone; use the [delivery roadmap](../ROADMAP.md), [progress log](../PROGRESS.md), [HLD](../HLD.md), and [LLD](../LLD.md) for current status and design.

## Run the project while studying

Start with the build and Docker test instructions in the [repository README](../../README.md). For the local CLI and same-host multi-node walkthrough, follow the [API guide](../API.md). After the full suite passes, compare implementation details with the HLD/LLD and read the [local benchmark report](../benchmarks/LOCAL-2026-11-23.md).

The latest recorded local verification passed **58/58 tests** under AddressSanitizer and UndefinedBehaviorSanitizer in Ubuntu 24.04. It does not establish cross-host security, automatic repair, coordinator failover, or production-scale performance; those limits are called out in the HLD/LLD.
