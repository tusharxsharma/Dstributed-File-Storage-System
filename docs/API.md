# Local catalog and CLI

## Scope

`dfsctl` is a local command-line interface over `FileCatalog`. It provides upload, list, inspect, download, and delete against one data directory. It is not an HTTP server or a distributed node API yet. Files are stored under `<data-root>/chunks` and `<data-root>/manifests`.

The CLI returns exit code `0` for success, `1` for an operation error, and `2` for invalid command syntax. Errors are printed to standard error. The catalog persists each file manifest so a new `dfsctl` process can list and recover it.

## Commands

```text
dfsctl <data-root> upload <source-file> <file-id>
dfsctl <data-root> list
dfsctl <data-root> inspect <file-id>
dfsctl <data-root> download <file-id> <destination-file>
dfsctl <data-root> delete <file-id>
```

Examples:

```powershell
.\build\dfsctl.exe .\data upload .\samples\report.pdf report-2026
.\build\dfsctl.exe .\data list
.\build\dfsctl.exe .\data inspect report-2026
.\build\dfsctl.exe .\data download report-2026 .\restored\report.pdf
.\build\dfsctl.exe .\data delete report-2026
```

```bash
./build/dfsctl ./data upload ./samples/report.pdf report-2026
./build/dfsctl ./data list
./build/dfsctl ./data inspect report-2026
./build/dfsctl ./data download report-2026 ./restored/report.pdf
./build/dfsctl ./data delete report-2026
```

`list` prints `file-id`, byte size, and chunk count, sorted by file ID. `inspect` prints the whole-file digest and each ordered chunk reference. `upload` rejects an existing ID; delete it before uploading a replacement. File IDs are 1–100 ASCII letters, digits, hyphens, or underscores.

## Deletion and recovery

Delete first renames the manifest to `<file-id>.manifest.deleting`, which hides the file from list/inspect/download. It then removes each referenced chunk and removes the tombstone after cleanup succeeds. If the process stops mid-delete, retry `delete <file-id>` to resume from the tombstone. Deleting an absent ID succeeds. Catalog calls for one data root are serialized within the process; separate processes do not share that lock.

An upload that fails before manifest publication may leave chunks that no manifest references. Automatic orphan collection is not implemented yet. Manifest publication can report a post-rename directory-sync error even though the new manifest is visible; check `list` or `inspect` before retrying blindly.

## C++ API

`dfs::FileCatalog` exposes equivalent `upload`, `list`, `inspect`, `download`, and `remove_file` methods returning `Result<T>`. It holds no open database connection or process-wide service state. See [LLD.md](LLD.md) for lock order, storage layout, and failure boundaries.
