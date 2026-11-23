# Distributed File Storage System

A C++20 learning project that grows from a reliable single-node chunk store into a multi-node distributed file storage system. The emphasis is on correctness, explicit trade-offs, testability, and operational behaviour.

## Project status

**Current status — local catalog/CLI, loopback node chunk API, and placement selector prototype; remote CI is pending.** The repository has a tested C++20 chunk store, bounded-memory transfer path, persistent/checksummed manifests, POSIX manifest publication durability steps, conservative stale-temp recovery, deterministic fault-injection tests, same-process path serialization, a local catalog/CLI with resumable deletion cleanup, a POSIX `dfsnode` process with health and bounded chunk routes, and deterministic rendezvous-hash replica candidate selection. All 54 CTest tests passed in an Ubuntu 24.04 Docker container with AddressSanitizer and UndefinedBehaviorSanitizer enabled. The selector is not integrated into writes; file-level remote API, node discovery, replication, repair, and deployment features remain incomplete.

## Planned capabilities

- Stream files into bounded-size chunks rather than loading entire files into memory.
- Verify chunk integrity with SHA-256 checksums.
- Provide a persistent local file catalog and CLI; add the storage-node service and distributed metadata model in later milestones.
- Replicate chunks across independent nodes and recover after node failures.
- Add gRPC communication, metadata persistence, background repair, and observability.

## Technology

- C++20 and CMake
- GoogleTest
- OpenSSL Crypto for SHA-256
- Later phases: gRPC / Protocol Buffers, PostgreSQL, Docker, Prometheus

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
