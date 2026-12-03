# File Logging

The File Logging sub-module implements process-local output capture in `openframe_file_logger.h`. It can duplicate standard output and standard error to `meshcentral-agent.log`, preserve interactive console output, rotate the active file at 10 MiB, and fall back to stdout when disk writes fail.

## Core Responsibilities

- `enable_file_logging` opens the append-only log, records startup metadata, creates a platform pipe, and redirects standard streams.
- A platform-specific tee thread copies redirected output to the log and, when a terminal is available, to the original console.
- `openframe_printf` adds UTC timestamps and `tool_id=meshcentral-agent`, serializes direct writes, flushes them, and checks rotation.
- `disable_file_logging` restores descriptors, stops the tee thread, writes an ending banner, and resets state.

## Rotation and Recovery

The active file is `meshcentral-agent.log`; the retained archive is `meshcentral-agent.log.old.gz`. Rotation removes the old archive, compresses or copies the active file, reopens it, and resets the tracked size. POSIX builds use zlib gzip output, while the Windows fallback copies bytes despite the `.gz` suffix. Repeated write or flush failures temporarily disable disk writes while stdout remains available.

## Platform Behavior

POSIX builds use `pipe`, `dup2`, pthreads, and `isatty`. Windows builds use `_pipe`, descriptor duplication, Win32 threads, and `_isatty`. The implementation uses `stat`, `timespec`, and `tm` for file metadata, high-resolution timestamps, and calendar formatting. These are the supplied core component identities for this sub-module.

## Data Flow

```mermaid
flowchart TD
    Start["Application output"] --> Format["Timestamp and format"]
    Format --> File["Active log file"]
    Format --> Console["stdout fallback or console"]
    File --> Limit{{"10 MiB reached?"}}
    Limit -->|"Yes"| Rotate["Archive and reopen"]
    Limit -->|"No"| Continue["Continue logging"]
```

The logger is header-only and stores state in static variables. Projects should centralize inclusion when one process-wide logger is required.
