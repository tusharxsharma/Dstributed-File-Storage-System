# Day 8 — Persistent catalog and practical CLI

- **Date:** November 23, 2026
- **Status:** Locally verified in the pinned Docker test environment; remote CI pending
- **Delivery schedule:** Session 6 of 10

## Goal

Make the existing local storage primitives usable as a small tool. Add persistent file discovery and everyday upload, list, inspect, download, and delete commands without implying a distributed service already exists.

## What changed

- Added `FileCatalog`, which owns the local data-root layout and coordinates `FileTransfer`, `ChunkStore`, and `ManifestStore`.
- Added `dfsctl` with clear syntax, stdout results, stderr errors, and exit codes: 0 success, 1 operation failure, 2 incorrect command usage.
- A catalog ID is 1–100 ASCII letters, digits, hyphens, or underscores. Duplicate IDs are rejected; delete before reusing an ID.
- Listing validates regular manifest files, verifies their internal file ID matches the filename, and sorts by file ID.
- Delete atomically renames a manifest to a `.deleting` tombstone first, then removes its referenced chunks. Repeating delete resumes cleanup after interruption. Deleting a missing ID succeeds.
- Operations sharing a normalized data root are serialized across catalog instances within one process. Lock acquisition order is catalog root, then chunk/manifest path. Other processes are not coordinated.
- Added a CLI integration test which uploads a file, lists and inspects it, downloads and compares SHA-256, deletes it, and checks the empty catalog.

## Data flow

```text
dfsctl -> FileCatalog(root)
           upload: FileTransfer -> ChunkStore -> publish ManifestStore record
           list/inspect: enumerate or load validated manifests
           download: load manifest -> verified chunks -> verified output rename
           delete: rename manifest to tombstone -> remove chunks -> remove tombstone
```

## Code map

| File | Responsibility |
|---|---|
| `include/dfs/storage/file_catalog.hpp` | Public local catalog API |
| `src/core/file_catalog.cpp` | Root-level synchronization, metadata discovery, and deletion recovery |
| `include/dfs/storage/chunk_store.hpp`, `src/core/chunk_store.cpp` | Added idempotent chunk removal |
| `src/cli/main.cpp` | User-facing command parsing and output |
| `tests/unit/file_catalog_test.cpp` | Persistence, ordering, validation, deletion and tombstone tests |
| `tests/integration/cli_lifecycle.cmake` | End-to-end CLI lifecycle and checksum check |
| `docs/API.md` | Commands, examples, scope, and failure behavior |
| `docs/HLD.md`, `docs/LLD.md` | Current architecture and operation detail |

## Failure behavior and limits

- Upload writes chunks before publishing the manifest. If an error occurs before metadata publication, unreferenced chunks may remain; automatic orphan collection is not implemented.
- Manifest publication can return an error after rename if directory synchronization fails. The new manifest might be visible despite the error; inspect/list before blindly retrying.
- Delete makes the file undiscoverable before chunk removal. If cleanup fails or the process stops, the tombstone records the remaining work. Retry delete.
- The catalog mutex is process-local; separate processes pointing at one data root can race. Use one process per root until an inter-process policy is implemented.
- This tool remains single-node local storage. RPC, placement, replication, node health, repair, web UI and cloud deployment are not implemented.

## Verification

- Ran `scripts/test-container.ps1` with the pinned Ubuntu 24.04 image, C++20, GCC 13.3, CMake 3.28.3, ASan and UBSan.
- Configure and build passed; **50/50** CTest tests passed in **4.33 seconds**, including the full CLI lifecycle integration test.
- An initial run exposed that `symlink_status` reports a missing path using `no_such_file_or_directory` on the container filesystem. The catalog now treats that case as absent, and the full suite passed on rerun.
- GitHub Actions for the new local commit is still pending; no remote CI pass is claimed.

## Interview questions

1. **Why use a tombstone for delete?** It hides the logical file immediately while preserving the metadata required to retry chunk cleanup.
2. **Why is upload not atomic?** It publishes multiple independent chunk files before the manifest; without a transaction or staging/version protocol, earlier writes can remain after a later failure.
3. **What does the catalog lock protect?** Threads and catalog instances in one process that use equivalent normalized roots. It does not coordinate other processes or hosts.
4. **Why validate the manifest filename against its embedded ID?** It prevents silently cataloging a record under a name that disagrees with its metadata.
5. **What should an operator do after an ambiguous upload error?** Check list/inspect before retrying, because manifest rename may have happened before a directory-sync error.

## Hands-on exercises

1. Add `dfsctl verify <file-id>` to read all chunks and compare the whole-file digest without publishing a destination.
2. Add a garbage-collection report-only mode that identifies chunks not referenced by any manifest or deletion tombstone; do not delete until cross-file shared-chunk ownership is accounted for.
3. Simulate interruption after deleting one of several chunks, then retry delete and verify completion.
4. Write down an inter-process locking choice and its stale-owner recovery policy before implementing it.

## Revision flashcards

- **Q:** What files make a catalog item discoverable? **A:** A validated `<id>.manifest` in the manifests directory.
- **Q:** Why rename the manifest before deleting chunks? **A:** The item is hidden immediately, and the tombstone retains retry data.
- **Q:** Does an upload failure always leave no data? **A:** No; it can leave unreferenced chunks if manifest publication fails.
- **Q:** Can two processes safely share one root? **A:** Not yet; synchronization is process-local.
- **Q:** Is the project distributed now? **A:** No. The CLI is a usable front end to the existing single-node store.

## Next milestone

Use the remaining sessions through November 29 to prioritize a small storage-node boundary and health reporting, then only add RPC/replication/operations features that can be built, tested, demonstrated, and documented accurately.
