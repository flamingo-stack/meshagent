# Meshcore Openframe

Meshcore Openframe provides two operational capabilities for the MeshAgent control plane: durable process logging and platform-native verification of the OpenFrame control-channel TLS certificate. The module is implemented as portable C code with Windows, macOS, and POSIX-oriented paths where the operating system offers the required facilities.

## Purpose

The Meshcore Openframe module helps the agent remain diagnosable and secure while it runs as either an interactive process or a background service. Its responsibilities are intentionally narrow:

- Duplicate standard output and standard error into a file while retaining console output when a terminal is available.
- Rotate logs at 10 MiB, compressing the previous log on platforms with zlib support.
- Add UTC timestamps and a MeshAgent tool identifier to formatted output.
- Evaluate a server certificate chain using the operating system's trust APIs on Windows and macOS.
- Cache certificate verdicts, avoid blocking the control path indefinitely, and report `Trusted`, `NotTrusted`, `Pending`, or `Error` outcomes through the TLS-check API.

## Architecture Overview

```mermaid
flowchart LR
    Agent["MeshAgent Process"] --> Logger["OpenFrame File Logger"]
    Agent --> Tls["OpenFrame TLS Check"]
    Logger --> Streams["stdout and stderr"]
    Logger --> LogFile["meshcentral-agent.log"]
    LogFile --> Archive["Compressed log archive"]
    Tls --> Chain["Presented certificate chain"]
    Chain --> Platform["Windows or macOS trust API"]
    Platform --> Cache["Short-lived verdict cache"]
    Cache --> Agent
```

The logger operates in-process and redirects standard streams through a tee thread. The TLS checker separates certificate evaluation from the chain thread: a worker performs the platform trust operation, while the caller polls briefly, consumes a cached verdict, or returns `Pending`.

## Sub-Modules

### File Logging

[File Logging](file_logging/file_logging.md) documents `openframe_file_logger.h`, including stream redirection, synchronization, timestamp formatting, disk-failure handling, and rotation behavior.

### TLS Certificate Checking

[TLS Certificate Checking](tls_certificate_checking/tls_certificate_checking.md) documents `openframe_tls_check.c`, including certificate-chain serialization, Windows and macOS verification, worker ownership, caching, and timeout behavior.

These are the generated child documents for the Meshcore Openframe module; their paths are relative to this file and use the module tree's snake_case hierarchy.

## Component Relationships

```mermaid
flowchart TD
    Entry["Agent startup"] --> Enable["Enable file logging"]
    Enable --> Tee["Tee standard streams"]
    Tee --> Rotate["Rotate at 10 MiB"]
    Rotate --> Archive["Write compressed archive"]
    Entry --> Handshake["Control-channel handshake"]
    Handshake --> Verify["Verify presented certificate"]
    Verify --> Worker["Background verification worker"]
    Worker --> Verdict["Trusted, NotTrusted, or Error"]
    Verdict --> VerdictCache["Cache verdict"]
    VerdictCache --> Control["Return result to connection path"]
```

## Runtime Data Flow

1. The agent enables file logging, optionally supplying a directory. The logger opens `meshcentral-agent.log`, records process metadata, and redirects both standard streams through an operating-system pipe.
2. A tee thread copies output to the original console descriptor when the process is interactive and writes the same bytes to the log file. The logger falls back to stdout when disk writes fail repeatedly.
3. Formatted OpenFrame output receives an ISO-like UTC timestamp at each line start and appends `tool_id=meshcentral-agent` before each newline.
4. During a control-channel connection, the TLS checker copies the leaf and up to nine additional certificates into a job. It hashes the host and encoded chain to form a cache key.
5. A worker invokes Schannel on Windows or Security.framework on macOS. The chain thread collects the result, stores it with an expiry, and returns the verdict to the caller. A slow or concurrent evaluation produces `Pending` rather than blocking indefinitely.

## Platform Boundaries

| Capability | Windows | macOS | Other POSIX Platforms | TLS-disabled Build |
| --- | --- | --- | --- | --- |
| File logging | Win32 handles, pipe, and thread | POSIX descriptors and pthreads | POSIX descriptors and pthreads | Logger remains independently available |
| TLS verdict | Schannel certificate store and SSL policy | Security.framework trust evaluation | Unsupported by the supplied TLS checker | Explicitly reports unsupported |
| Log compression | File-copy fallback in the supplied implementation | zlib gzip output | zlib gzip output | Depends on logger build configuration |

The TLS checker is compiled as supported only when `WIN32` or `__APPLE__` is defined and TLS is enabled. On unsupported builds, `OpenFrameTlsCheck_Supported` returns zero and verification returns `Error` with an `unsupported platform` reason.

## Operational Considerations

- Logging is process-global because the implementation stores the file handle, output descriptors, and rotation state in static variables.
- `enable_file_logging` is idempotent while logging is active, and `disable_file_logging` restores the original descriptors and closes the worker resources.
- The logger uses a mutex around file writes and treats repeated flush or write failures as a signal to temporarily use stdout only.
- The TLS cache is deliberately small, holding eight entries. Trusted results cannot outlive the leaf certificate's `notAfter` time, while refused results use a shorter refusal TTL defined by the TLS-check header.
- Only one TLS verification worker is active at a time. A stale trusted result can be returned while a background refresh runs.
- The provided component set contains data structures and implementation logic, but it does not expose a separate configuration file or network endpoint owned by this module.

## Source Components

The module's core implementation is split between `openframe_file_logger.h` for logging and `openframe_tls_check.c` for operating-system certificate evaluation. The principal structures are `stat`, `timespec`, and `tm` in the logger, plus `OpenFrameTlsCheck_Job`, `OpenFrameTlsCheck_Entry`, and `timespec` in the TLS checker.
