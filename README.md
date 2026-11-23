# Distributed File Storage System

A C++20 learning project that grows from a reliable single-node chunk store into a multi-node distributed file storage system. The emphasis is on correctness, explicit trade-offs, testability, and operational behaviour.

## Project status

**Current status — local file workflow and a same-host replication prototype; remote CI is pending.** The repository has a tested C++20 chunk store, bounded-memory transfer, persistent/checksummed manifests, POSIX manifest publication durability steps, stale-temp recovery, fault injection, process-local concurrency, a local catalog/CLI, a loopback node chunk API, deterministic rendezvous placement, and a replicated chunk adapter. Version 2 manifests persist per-chunk replica node IDs, and the loader accepts version 1 manifests. Uploads probe `/healthz` before each chunk write and select only healthy nodes; all 57 CTest tests passed in an Ubuntu 24.04 Docker container with ASan/UBSan, including three-node health-aware placement and read-failover checks. The multi-node path is limited to trusted same-host processes: membership/endpoints are supplied statically and endpoints are loopback-only. Background health monitoring, automatic repair, cross-host deployment, authentication/TLS and remote CI remain incomplete.

## Planned capabilities

- Stream files into bounded-size chunks rather than loading entire files into memory.
- Verify chunk integrity with SHA-256 checksums.
- Provide a persistent local file catalog and CLI, plus a small multi-process node and replica path.
- Extend the local replica prototype with durable placement metadata, dynamic membership, cross-host security, and repair.
- Add deployment configuration, operational metrics, and a workload-based benchmark after core distributed behavior is stable.

## Technology

- C++20 and CMake
- GoogleTest
- OpenSSL Crypto for SHA-256
- POSIX sockets and a bounded HTTP chunk protocol for the local prototype
- Docker for reproducible Linux builds and integration tests

## Build

Requirements: a C++20 compiler, CMake 3.20+, and OpenSSL development headers/libraries.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

GoogleTest is fetched by CMake when `BUILD_TESTING` is enabled. The first configure requires network access; use `-DBUILD_TESTING=OFF` for an offline build configuration.

The build creates `dfsctl`, a local catalog CLI. Its commands and storage behavior are documented in [docs/API.md](docs/API.md).

On UNIX builds, CMake also creates `dfsnode`, a loopback-only process for health and bounded chunk operations. See the [API guide](docs/API.md) before running it.

UNIX builds also support `remote-upload`, `remote-list`, `remote-inspect`, `remote-download`, `remote-delete`, and explicit `remote-repair`. These commands use the coordinator's local manifest catalog and the node list supplied on each command. See [docs/API.md](docs/API.md) for the multi-node walkthrough and placement limitations.

### Build and test with Docker

Docker Desktop with its Linux engine can provide the Ubuntu build environment on Windows:

```powershell
.\scripts\test-container.ps1
```

The script builds `Dockerfile.test` and runs CTest in a disposable container. The image enables AddressSanitizer and UndefinedBehaviorSanitizer. Its first build downloads Ubuntu packages and GoogleTest.

## Repository layout

```text
include/dfs/       Public interfaces
src/               Implementation
tests/             Unit and integration tests
docs/              Architecture, decisions, and roadmap
```

## Design principles

1. Bound memory use; large files must be streamed.
2. Verify data using cryptographic checksums.
3. Make failures observable and test recovery through fault injection.
4. Do not claim distributed guarantees until replication, recovery, and consistency behaviour are implemented and tested.

See the [CLI/API guide](docs/API.md), [high-level design](docs/HLD.md), [low-level design](docs/LLD.md), [delivery roadmap](docs/ROADMAP.md), [architecture notes](docs/ARCHITECTURE.md), and dated [learning notes](docs/learning/).
