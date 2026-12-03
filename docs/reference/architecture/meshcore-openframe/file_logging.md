# File Logging

The File Logging module provides process-wide logging for MeshAgent. It captures formatted output, writes it to a log file, preserves console output when an interactive console is available, rotates the active file at 10 MiB, and degrades toward stdout-only operation when storage writes fail.

The implementation is a header-only C facility in `meshcore/openframe_file_logger.h`. Its functions and state are declared `static` or `static inline`, so each including translation unit receives its own private logging state. The module is intended to be enabled early in process startup and disabled during orderly shutdown.

## Purpose and Scope

File Logging addresses several runtime environments with one interface:

- Interactive Windows and POSIX terminals, where output should remain visible on the console.
- Windows services and POSIX daemons, where no usable terminal exists.
- Long-running processes, where the active file must be bounded.
- Concurrent writers, where file access must be serialized.
- Disk-full or transient filesystem failures, where application output should continue through stdout.

The module does not define a general logging configuration system, log levels, remote delivery, or multiple independent log targets. The `log_prefix` argument is accepted for API compatibility but is currently ignored.

## Architecture Overview

```mermaid
flowchart LR
    App["MeshAgent Application"] --> Print["printf and stderr output"]
    App --> API["File Logging API"]
    API --> Format["Timestamp and tool identity formatting"]
    Format --> Writer["openframe_printf writer"]
    Print --> Redirect["Platform stdout and stderr redirection"]
    Redirect --> Tee["Platform tee thread"]
    Writer --> File["Active log file"]
    Tee --> File
    Tee --> Console["Original console when available"]
    Writer --> Rotate["Size check and rotation"]
    Rotate --> Archive["Compressed archive"]
    Writer --> Recovery["Disk failure tracking"]
    Recovery --> Stdout["stdout fallback"]
```

There are two related output paths:

1. `enable_file_logging` redirects process stdout and stderr through a pipe. A background tee thread copies pipe data to the log file and, when appropriate, to the original stdout handle.
2. The `printf` macro is overridden by `openframe_printf`. This path adds structured prefixes, writes directly to the file under a mutex, checks rotation, and always writes the formatted result to stdout as a backup.

Because both mechanisms can write to the same file, callers should treat the module as a process-wide facility and avoid enabling it more than once in the same translation unit.

## Public Operations

### Enable File Logging

`enable_file_logging(const char* log_directory, const char* log_prefix)` enables logging and returns `1` on success or `0` on failure.

Behavior:

- Uses the supplied directory when it is non-null and non-empty.
- Uses the current working directory when the directory is omitted.
- Appends to the active file rather than truncating it.
- Records the existing file size before accepting new output.
- Writes a startup banner containing UTC-independent local time, process ID, path, and the 10 MiB rotation limit.
- Creates the platform-specific pipe and tee thread.
- Redirects both stdout and stderr to the pipe.
- Disables buffering on stdout, stderr, and the log file.
- Reports repeated enable attempts as a warning and returns success without reinitializing the logger.

The generated active filename is `meshcentral-agent.log`. The archive filename is `meshcentral-agent.log.old.gz`. The introductory source comment refers to `meshagent.log`, but the constants used by the implementation are authoritative and produce the `meshcentral-agent` names.

### Enable File Logging Simple

`enable_file_logging_simple()` calls `enable_file_logging(NULL, NULL)`. It is the convenience entry point for writing the active log in the current working directory.

### OpenFrame Printf

`openframe_printf(const char* format, ...)` is the reliable formatted-output path and becomes the `printf` implementation when `OPENFRAME_PRINTF_OVERRIDE` is enabled.

For each formatted call, it:

1. Formats the caller's arguments into a bounded raw buffer.
2. Adds an ISO-like UTC timestamp and the `INFO` level at each new line.
3. Appends `tool_id=meshcentral-agent` immediately before each newline.
4. Serializes file access with the platform mutex.
5. Flushes successful writes immediately.
6. Updates the byte counter and invokes rotation when the limit is reached.
7. Writes the same final buffer to stdout regardless of file-write success.

The raw formatting buffer is 4,096 bytes. The final buffer is 8,192 bytes, and input beyond the available bounded space is truncated rather than dynamically allocated.

### Disable File Logging

`disable_file_logging()` stops the tee thread, restores the original stdout and stderr descriptors, closes the pipe and log file, writes an ending banner, and resets module state.

On POSIX systems, shutdown waits for the tee thread with `pthread_join`. On Windows, it waits up to one second for the tee thread. Calling the function when logging is inactive has no effect.

## Configuration Constants

| Constant | Value | Meaning |
| --- | ---: | --- |
| `LOG_BUFFER_SIZE` | 4,096 bytes | Tee-thread read buffer and Windows pipe size argument |
| `LOG_PATH_SIZE` | 512 bytes | Directory and path buffer capacity |
| `LOG_MAX_SIZE` | 10 MiB | Rotation threshold tracked by the module |
| `LOG_FILENAME` | `meshcentral-agent.log` | Active log filename |
| `LOG_ARCHIVE_FILENAME` | `meshcentral-agent.log.old.gz` | Single retained archive filename |

Paths are constructed with a slash separator on both platforms. Callers should provide a directory whose resulting path fits within `LOG_PATH_SIZE`; the implementation uses bounded formatting and does not expose a separate path-overflow status.

## Output Formatting

A line produced through `openframe_printf` has the following conceptual form:

```text
2026-01-02T03:04:05.006Z INFO message text tool_id=meshcentral-agent
```

The timestamp is generated as follows:

- Windows uses `GetSystemTime` and formats milliseconds from `SYSTEMTIME`.
- POSIX platforms use `clock_gettime(CLOCK_REALTIME)` and `gmtime_r`.
- The timestamp is UTC and ends with `Z`.
- The process ID and startup or shutdown banners use local time through `localtime`.

A timestamp is added only at the beginning of a logical line. Newlines reset the line-start state. The line-state flag is global to the translation unit, so callers should not assume independent formatting contexts across threads.

## Platform Implementations

### POSIX, Linux, macOS, and Unix

The POSIX branch uses `pipe`, `dup`, `dup2`, `read`, `write`, `close`, and `pthread_create`. It saves the original stdout descriptor, checks `isatty` to detect daemon-like operation, and starts `tee_thread_func`.

When the original descriptor is a terminal, the tee thread writes each pipe buffer back to that descriptor and to the file. When it is not a terminal, the module marks daemon mode and suppresses console duplication while retaining file output.

### Windows

The Windows branch uses `_pipe`, `_dup`, `_dup2`, `_read`, `_write`, `CreateThread`, and Windows synchronization and handle APIs. It checks `_isatty` on the duplicated stdout descriptor to distinguish console mode from service-like mode.

The Windows tee thread uses a `CRITICAL_SECTION` for direct formatted writes and a Windows thread handle for redirected stream output. Cleanup restores both standard descriptors before closing the original descriptor and pipe resources.

## Data Flow

```mermaid
flowchart TD
    Start["Application starts"] --> Enable["enable_file_logging"]
    Enable --> Open["Open active log in append mode"]
    Open --> Banner["Write startup banner"]
    Banner --> Pipe["Create pipe and tee thread"]
    Pipe --> Redirect["Redirect stdout and stderr"]
    Redirect --> Output["Application emits output"]
    Output --> Format["Format timestamped line"]
    Format --> Lock["Acquire logging mutex"]
    Lock --> Disk["Write and flush active file"]
    Disk --> Check["Update size and check threshold"]
    Check --> Limit{{"At size limit?"}}
    Limit -->|"No"| Unlock["Release mutex"]
    Limit -->|"Yes"| Rotate["Rotate active file"]
    Rotate --> Unlock
    Unlock --> Backup["Write final buffer to stdout"]
    Backup --> Output
```

The redirected-stream path runs in parallel with direct `openframe_printf` calls. Both paths are designed for immediate flushing, but only direct formatted writes take the explicit logging mutex. The tee thread writes redirected data independently.

## Log Rotation

Rotation occurs after a successful formatted write pushes `g_current_log_size` to or beyond `LOG_MAX_SIZE`. The process is:

1. Append a rotation marker to the current file.
2. Flush and close the active file.
3. Remove the previous archive.
4. Copy or compress the active file into the archive path.
5. Remove the old active file.
6. Reopen the active file in append mode.
7. Reset the tracked size to zero.
8. Write a post-rotation banner with time, process ID, active path, and archive path.

Only one archive is retained. A failed reopen returns failure from `rotate_log_file`, but the caller does not propagate that result from `check_and_rotate`; subsequent behavior therefore depends on the remaining global file state.

On POSIX systems, `compress_file_to_gzip` uses zlib's `gzopen` and writes a real gzip stream. On Windows, the same function copies bytes with `fopen`, despite the `.gz` suffix. Consumers should therefore not assume that the Windows archive is gzip-compressed.

## Failure Handling and Recovery

The module tracks disk health with `g_disk_error_count` and `g_disk_available`.

- A complete write followed by a successful flush resets the error counter.
- A flush failure increments the counter; after five such failures, disk writes are disabled.
- A short write increments the counter; after three such failures, disk writes are disabled and an error marker is attempted in the file.
- Stdout output continues even while disk writes are disabled.
- Every 50 errors, the module tentatively re-enables disk writes and tests the disk again.

This is a best-effort recovery mechanism. It prevents repeated disk errors from blocking application output, but it does not guarantee that the diagnostic error marker itself can be persisted.

## Concurrency and State

The module maintains process-local global state:

- `g_log_file` identifies the active `FILE` stream.
- `g_log_directory` stores the selected directory.
- `g_current_log_size` tracks bytes written through the direct formatted path.
- `g_logging_active` controls the tee thread.
- `g_original_stdout_fd` stores the pre-redirection stdout descriptor.
- `g_pipe_fds` stores the platform pipe endpoints.
- `g_daemon_mode` controls console duplication.
- `g_disk_error_count` and `g_disk_available` control write recovery.

The mutex protects direct file writes and disk-health state transitions. Rotation is performed while the direct-write mutex is held. The tee thread does not acquire this mutex, so output ordering between redirected stream writes and direct `openframe_printf` writes is not a strict global order.

Because the globals are `static` in a header, including the header in multiple translation units creates multiple independent logger instances. The override macro also affects the including translation unit only. Projects should centralize inclusion when they require one process-wide logger.

## Process Flow

```mermaid
flowchart TD
    Init["Initialize logger state"] --> Existing{{"Already enabled?"}}
    Existing -->|"Yes"| Warn["Warn and return success"]
    Existing -->|"No"| File["Open active file"]
    File --> FileOk{{"File opened?"}}
    FileOk -->|"No"| Fail["Warn and return failure"]
    FileOk -->|"Yes"| Resources["Create pipe and worker"]
    Resources --> ResourcesOk{{"Resources ready?"}}
    ResourcesOk -->|"No"| Cleanup["Close resources and return failure"]
    ResourcesOk -->|"Yes"| Active["Redirect streams and report enabled"]
    Active --> Running["Process output"]
    Running --> Stop["disable_file_logging"]
    Stop --> Restore["Restore streams and join worker"]
    Restore --> Close["Write ending banner and close file"]
    Close --> Reset["Reset global state"]
```

## Operational Considerations

- Enable logging before substantial startup output if early diagnostics are required.
- Check the return value of `enable_file_logging` and provide an alternate diagnostic path when it returns zero.
- Ensure the selected directory exists and is writable; the module does not create directories.
- Plan for a maximum active file of approximately 10 MiB plus a single archive. Rotation is triggered by direct formatted writes, while redirected tee output does not update `g_current_log_size`.
- Treat the archive as replaceable because each rotation removes the previous archive.
- Avoid calling `disable_file_logging` concurrently with output-producing threads unless the application has already quiesced those writers.
- Remember that the file is opened in append mode, so an existing file may rotate as soon as new direct output reaches the threshold.
- On Windows, validate archive handling before passing the `.gz` file to tools that require a genuine gzip stream.

## Component Reference

The supplied core-component identities are `stat`, `timespec`, and `tm` from `meshagent.meshcore.openframe_file_logger`. They represent the platform and time structures used by the header rather than exported logging operations:

- `stat` supports file-size checks and POSIX descriptor classification.
- `timespec` supplies high-resolution POSIX timestamps for formatted output.
- `tm` supplies calendar fields for UTC timestamps and local-time banners.

The behavior described in this document is implemented by the surrounding static inline functions in `meshcore/openframe_file_logger.h`, including `enable_file_logging`, `openframe_printf`, `rotate_log_file`, and `disable_file_logging`.

## Limitations

- The logger has no explicit log-level filtering; formatted output is labeled `INFO`.
- The `log_prefix` parameter does not change the filename or line format.
- The logger has no public flush, archive-retention count, or runtime reconfiguration API.
- The size counter does not account for all bytes written by the tee thread or startup and rotation banners.
- Long lines and formatted input are bounded and may be truncated.
- The Windows archive implementation preserves the archive filename suffix without applying gzip compression.
- Multiple translation-unit inclusions can produce independent global state and macro behavior.
