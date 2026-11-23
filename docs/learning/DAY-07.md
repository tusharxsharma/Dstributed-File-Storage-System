# Day 7 — Same-process concurrency policy

- **Date:** November 23, 2026
- **Status:** Local Docker verification passed; remote CI pending
- **Delivery schedule:** Session 5 of 10; this technical milestone follows repository Days 1–6.

## Goal

Define what happens when threads in this process touch the same chunk or manifest path at once. Keep the guarantee narrow: serialize access to one path within this process, without claiming cross-process locking or a transaction across every chunk in a file.

## What changed

- Added `include/dfs/storage/detail/path_mutex.hpp`, a bounded table of 257 mutex stripes shared by all translation units and store instances.
- The path key uses an absolute, lexically normalized path. A stripe collision only causes extra waiting; it does not permit simultaneous operations on the same path.
- `ChunkStore::put` and `get` lock the chunk destination. Concurrent same-ID writes are serialized, so successful writes have last-writer-wins behavior; reads in this process wait for a same-path write to finish.
- `ManifestStore::save`, `load`, and stale-temp cleanup lock the manifest path. Save and cleanup cannot race within this process; readers observe a complete saved manifest.
- Added concurrent-writer tests using separate store instances that refer to the same paths, plus a reader stress test that accepts only complete old or new manifest versions while writes are active.
- Linked the standard thread library through CMake because the core now uses mutexes and the tests use threads.

## Code map

| File | Responsibility |
|---|---|
| `include/dfs/storage/detail/path_mutex.hpp` | Bounded path-to-mutex stripes shared across the process |
| `src/core/chunk_store.cpp` | Serializes same-path chunk reads and writes |
| `src/core/manifest_store.cpp` | Serializes save, load, and stale-temp cleanup for a manifest path |
| `tests/unit/chunk_store_test.cpp` | Exercises concurrent writes to the same chunk ID |
| `tests/unit/manifest_store_test.cpp` | Exercises concurrent saves and reads of the same manifest |
| `CMakeLists.txt` | Declares the thread library dependency |
| `Dockerfile.test` and `scripts/test-container.ps1` | Reproducible Ubuntu sanitizer build and CTest workflow for Windows contributors |
| `docs/ARCHITECTURE.md` | States the guarantee and its boundaries |
| `docs/ROADMAP.md` | Compresses the work into the ten-session delivery plan |

## Data flow and lock boundary

```text
ChunkStore::put(id) -> derive destination path -> acquire stripe -> temp write -> rename -> release
ChunkStore::get(id) -> derive source path      -> acquire same stripe -> read/checksum -> release

ManifestStore::save -> encode -> acquire manifest-path stripe -> durable publication -> release
ManifestStore::load -> acquire manifest-path stripe -> bounded read/parse -> release
cleanup_stale_temporary_files -> acquire manifest-path stripe -> scan/remove -> release
```

The lock is process-wide and selected by path, rather than stored in each class instance. A fixed stripe count avoids an unbounded map of mutexes as the number of chunk IDs grows.

## Design decisions and trade-offs

1. **Fixed stripes instead of a per-path mutex map:** memory remains constant. A collision between different paths can reduce parallelism but does not affect correctness.
2. **Path identity instead of object identity:** separate store objects with equivalent paths coordinate. Absolute lexical normalization removes common relative-versus-absolute spelling differences; symbolic-link aliases are not canonicalized.
3. **Locking around the whole file operation:** a reader in this process cannot race a same-path writer. This costs throughput for concurrent reads to a path and can serialize unrelated colliding paths.
4. **No cross-process lock:** portable filesystem locking needs a separate design, stale-owner rules, and crash behavior. The current mutex cannot coordinate separate processes or hosts.
5. **No multi-chunk transaction:** each chunk write is protected independently. Two uploads reusing the same file ID can still interleave at the file level; higher-level atomic upload/version publication remains future work.

## Failure modes and limits

- If a thread exits unexpectedly, RAII releases its mutex during stack unwinding; process termination releases all in-process locks.
- A slow filesystem operation blocks other operations that map to the same stripe.
- A separate process can still replace a chunk or manifest concurrently.
- Concurrent upload calls for one file ID are not atomic as a group. A future metadata/version protocol must publish a file manifest only after all referenced chunks are stable.
- The lock table does not strengthen the POSIX durability guarantees documented for manifest publication.

## Verification

- Added tests: `ConcurrentSameIdWritesPublishOneCompletePayload`, `ConcurrentSavesToSamePathLeaveACompleteManifest`, and `LoadsDuringConcurrentSavesAlwaysReturnACompleteManifest`.
- Local configure/build/CTest: Windows host toolchain unavailable. Ran `scripts/test-container.ps1` with ASan/UBSan enabled; configure passed, build passed, and all 43 tests passed in 4.30 seconds on the latest run.
- GitHub Actions (ASan/UBSan build and full CTest suite): pending. Record the exact run and commit here after remote CI completes.

## Interview questions and answer outlines

1. **Why is a mutex stored in each `ChunkStore` object insufficient?** Two objects can refer to the same directory, so per-object locks would not coordinate them.
2. **Why use a fixed stripe table?** It bounds memory independent of the number of paths; the cost is occasional unnecessary serialization from hash collisions.
3. **What is the concurrency policy for writes to one chunk ID?** In-process writes serialize; the last successful writer determines the published bytes. It is not a distributed conflict policy.
4. **Does a mutex protect against two processes?** No. A process-local mutex is invisible to other processes and machines.
5. **Why include reads in the same path lock?** It gives a simple in-process contract and avoids OS-specific rename/open interactions, at the cost of serializing readers.
6. **Does locking each chunk make upload atomic?** No. Multiple chunk writes plus manifest publication need a separate transaction or versioned commit protocol.
7. **What is a lock stripe collision?** Two distinct path hashes map to one mutex. They wait on each other, but operations remain safe.
8. **Why normalize paths before hashing?** Equivalent relative and absolute spellings should generally select the same stripe within the same working directory.

## Hands-on exercises

1. Add a reader thread to the chunk concurrency test and assert each returned value is one complete test payload.
2. Change the stripe count and discuss the memory-versus-contention trade-off.
3. Create two `ChunkStore` objects using relative and absolute spellings of the same root and verify that they coordinate.
4. Design an inter-process lock file protocol and list its stale-lock and crash-recovery problems.
5. Sketch a file-upload commit protocol that writes chunks under a new version ID and atomically publishes a manifest pointer only after all chunks succeed.

## Revision flashcards

- **Q:** What does Day 7 guarantee? **A:** Same-process, same-normalized-path serialization for chunk and manifest operations.
- **Q:** What is the cost of a stripe collision? **A:** Extra waiting between unrelated paths.
- **Q:** Is a same-chunk write last-writer-wins across hosts? **A:** No; this policy is only inside one process.
- **Q:** Do per-chunk locks make an upload transactional? **A:** No; the multi-chunk operation needs a higher-level commit protocol.
- **Q:** Why a bounded lock table? **A:** It prevents memory growth with user-created chunk IDs.

## Next milestone

Finish the metadata and user interface milestone: make file lifecycle operations usable, document the consistency contract, and preserve existing validation and checksum guarantees.
