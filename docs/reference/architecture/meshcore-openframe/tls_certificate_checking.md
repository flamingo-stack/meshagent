# Tls Certificate Checking

The Tls Certificate Checking module provides an operating-system trust verdict for the OpenFrame control channel's server certificate. It receives the leaf certificate, the server-supplied intermediates, and the target host name from the OpenSSL-based connection layer. It then performs the same practical trust evaluation used by the platform TLS client, while keeping the connection path responsive through a single background worker, a bounded cache, and short waits.

The implementation is in `meshcore/openframe_tls_check.c`. Its public entry points are `OpenFrameTlsCheck_Supported`, `OpenFrameTlsCheck_Running`, and `OpenFrameTlsCheck_Verify`. The private `OpenFrameTlsCheck_Job` and `OpenFrameTlsCheck_Entry` structures coordinate asynchronous evaluation and cached results.

## Purpose and Scope

The module answers whether the operating system trusts the exact certificate chain presented for a host. It is deliberately separate from the initial OpenSSL parsing and handshake path:

- OpenSSL supplies the parsed leaf and chain objects.
- This module serializes those objects to DER and hashes the host plus complete chain.
- Windows uses Schannel and the Windows certificate store APIs.
- macOS uses Security Framework trust evaluation with the system anchors.
- A successful result is cached only while the leaf certificate remains valid and within the configured trusted-result lifetime.
- Unsupported platforms return an error rather than pretending that the certificate is trusted.

This module does not replace the TLS handshake. It provides an additional operating-system verdict for the already established or inspected server chain.

## Architecture Overview

The module has three cooperating layers: an OpenSSL-facing API, a platform trust adapter, and chain-thread-owned scheduling and caching state.

```mermaid
flowchart TD
    Caller["OpenFrame Control Channel"] --> API["OpenFrameTlsCheck_Verify"]
    API --> Key["Host and Chain Key"]
    Key --> Cache["Eight Entry Verdict Cache"]
    API --> Scheduler["Single Worker Scheduler"]
    Scheduler --> Job["OpenFrameTlsCheck_Job"]
    Job --> Platform["Platform Trust Adapter"]
    Platform --> Windows["Windows Schannel APIs"]
    Platform --> MacOS["macOS Security Framework"]
    Platform --> Result["Trusted, Not Trusted, or Error"]
    Result --> Cache
    Cache --> API
```

### Core Components

#### `OpenFrameTlsCheck_Job`

`OpenFrameTlsCheck_Job` owns one immutable evaluation request after creation. It contains:

- A copied host name, limited to 255 characters plus the terminator.
- Up to ten DER-encoded certificates, including the leaf.
- A 32-byte SHA-256 cache key.
- The first eight bytes of the leaf fingerprint rendered as hexadecimal for diagnostic logs.
- The monotonic start time and the remaining lifetime of the leaf certificate.
- The worker's verdict and bounded reason string.
- A `done` state used to transfer ownership between the worker and the chain thread.

The worker writes the verdict and reason before publishing `done = 1`. The chain thread then collects and frees the job, or marks an overdue job abandoned so that the worker frees it when it eventually returns.

#### `OpenFrameTlsCheck_Entry`

`OpenFrameTlsCheck_Entry` is one slot in the eight-entry cache. Each entry stores the request key, verdict, reason, cache expiry, and the leaf's absolute validity deadline. The cache replacement policy prefers an existing matching key, then an unused or expired slot, and finally the entry closest to expiry.

#### `timespec` Usage

The `timespec` component represents the POSIX clock values used on macOS. `OpenFrameTlsCheck_NowMs` converts `CLOCK_MONOTONIC` values to milliseconds, and `OpenFrameTlsCheck_SleepBriefly` uses a five-millisecond `nanosleep` while waiting for a worker. Windows uses `GetTickCount64` and `Sleep` instead.

## Platform Trust Evaluation

The platform adapter receives the copied DER chain and host from the job. It intentionally mirrors the platform-specific client behavior described in the source comments rather than building a second independent trust model.

### Windows Evaluation

On Windows, `OpenFrameTlsCheck_VerifyOs`:

1. Creates an in-memory certificate store.
2. Adds the leaf and any parseable intermediate certificates to that store.
3. Builds a chain with server-authentication usages.
4. Requests cache-only revocation checks and excludes the root from chain revocation checking.
5. Converts the UTF-8 host name to UTF-16.
6. Applies the Schannel SSL policy for that server name.
7. Ignores unknown-revocation flags in the policy result, matching the client configuration.
8. Returns `Trusted` only when `CertVerifyCertificateChainPolicy` reports success.

Certificate parsing, chain construction, host conversion, and policy failures become `Error` with a formatted Win32 error code. A completed policy failure becomes `NotTrusted` with the policy error code.

### macOS Evaluation

On macOS, `OpenFrameTlsCheck_VerifyOs`:

1. Converts each DER certificate into a Security Framework certificate object.
2. Preserves the leaf requirement while skipping an intermediate that cannot be parsed.
3. Creates an SSL policy bound to the UTF-8 host name.
4. Creates a trust object from the supplied chain and policy.
5. Sets an empty explicit anchor list, then allows the system anchors to remain available.
6. Uses `SecTrustEvaluateWithError` on macOS 10.14 and later.
7. Uses the deprecated `SecTrustEvaluate` fallback on earlier systems.

A successful modern evaluation, or an older result of `kSecTrustResultProceed` or `kSecTrustResultUnspecified`, returns `Trusted`. A failed trust evaluation returns `NotTrusted` with a numeric reason when available. Framework and object-creation failures return `Error`.

### Unsupported Builds

The implementation is compiled only when `MICROSTACK_NOTLS` is not defined. Even then, full trust checking is enabled only for Windows and macOS builds. Other platforms expose stubs:

- `OpenFrameTlsCheck_Supported` returns `0`.
- `OpenFrameTlsCheck_Running` returns `0`.
- `OpenFrameTlsCheck_Verify` returns `Error` and writes `unsupported platform` when the reason buffer is usable.

This behavior makes lack of operating-system support explicit to the caller.

## Request and Cache Data Flow

The request key includes the host and every copied certificate, not merely the leaf fingerprint. Each certificate length is encoded before its DER bytes, which prevents ambiguous concatenations from producing the same digest.

```mermaid
flowchart LR
    Input["Leaf, Intermediates, Host"] --> Validate["Validate Inputs"]
    Validate --> Encode["Encode Certificates as DER"]
    Encode --> Digest["SHA-256 Host and Length-Prefixed Chain"]
    Digest --> Lookup["Look Up Cache Key"]
    Lookup -->|"Fresh hit"| Verdict["Return Cached Verdict"]
    Lookup -->|"Miss"| Worker["Start One Background Worker"]
    Worker --> Wait["Wait Briefly for Matching Job"]
    Wait --> Collect["Collect Completed Job"]
    Collect --> Store["Store Verdict with Expiry"]
    Store --> Verdict
    Wait -->|"Still running"| Pending["Return Pending"]
```

### Input Preparation

`OpenFrameTlsCheck_NewJob` rejects a missing leaf, an empty or overlong host, an unhashable leaf, allocation failure, or a leaf that cannot be encoded. It computes the remaining time until the leaf's `notAfter` value. A certificate that is already expired or has no usable future validity produces a zero remaining lifetime; the operating-system evaluation still determines the verdict, but a trusted result cannot receive a long cache lifetime.

The leaf is always copied first. Other certificates are copied until either the supplied stack is exhausted or ten total certificates have been collected. A duplicate of the leaf is skipped. If an intermediate cannot be encoded, it is omitted and the operating system may either fail the check or retrieve what it needs according to its normal trust behavior.

### Cache Lifetime

The cache has eight slots and uses monotonic milliseconds for expiry decisions:

- Non-trusted results use `OPENFRAME_TLS_CHECK_REFUSED_TTL_MS`.
- Trusted results use the smaller of the certificate's remaining lifetime and `OPENFRAME_TLS_CHECK_TRUSTED_TTL_MS`.
- A trusted result is retained for at least one second so the connection that waited for it can consume the result.
- A trusted result whose ordinary TTL elapsed can still be used while the leaf remains valid. The module starts a background refresh and returns the stale trusted result immediately.

The cache key includes the complete chain, so a changed intermediate or leaf cannot reuse the verdict for an earlier chain.

## Verification Process

```mermaid
sequenceDiagram
    participant Channel as Control Channel
    participant Check as Tls Certificate Checking
    participant Worker as Background Worker
    participant OS as Operating System
    participant Cache as Verdict Cache
    Channel->>Check: Provide leaf, chain, and host
    Check->>Cache: Search host and chain key
    alt Fresh cached result
        Cache-->>Check: Verdict and reason
        Check-->>Channel: Trusted or Not Trusted
    else Cache miss
        Check->>Worker: Copy job and start worker
        Worker->>OS: Evaluate platform trust policy
        OS-->>Worker: Platform verdict
        Worker->>Cache: Publish completed job
        Check->>Cache: Collect and read result
        alt Worker completed within wait window
            Cache-->>Check: Verdict and reason
            Check-->>Channel: Trusted or Not Trusted
        else Worker still running
            Check-->>Channel: Pending
        end
    end
```

`OpenFrameTlsCheck_Verify` performs the following sequence:

1. Validate the reason buffer and build a new job.
2. Collect a previously completed global job.
3. Return a fresh cache result immediately when the key matches.
4. Abandon an overdue worker using an atomic state transition, allowing a replacement check to start.
5. If a stale trusted result exists, return it and refresh the check in the background without logging it.
6. If another check is running for a different chain, free the new job and return `Pending`.
7. If no check is running, optionally attach a log sink and start the worker.
8. Wait for the matching worker for a bounded interval.
9. Collect a completed result and return it if available; otherwise return `Pending`.

There is only one global job at a time. This avoids concurrent operating-system trust evaluations but means callers inspecting different chains may receive `Pending` while the current job completes.

## Concurrency and Ownership

The cache and global job pointer are owned by the chain thread. A worker touches only its own job until it atomically publishes completion. The platform-specific completion macros provide the required ordering:

- Windows uses `InterlockedCompareExchange`.
- Non-Windows builds use GCC or Clang atomic operations and a compare-and-swap transition.

The job states are:

```mermaid
stateDiagram-v2
    [*] --> Running: Worker starts
    Running --> Done: Worker publishes verdict
    Running --> Abandoned: Chain thread gives up
    Done --> Collected: Chain thread caches result
    Collected --> [*]: Job freed by chain thread
    Abandoned --> [*]: Worker frees job on return
```

A worker that finishes normally changes `running` to `done`. If the chain thread has already changed the state to `abandoned`, the worker frees the job itself. This prevents both threads from freeing the same allocation.

## Pending and Retry Behavior

A normal check waits for `OPENFRAME_TLS_CHECK_WAIT_MS`, sleeping in five-millisecond increments. When a check remains pending, the next wait interval doubles, up to eight times the base interval. A successful cache lookup resets this pending streak.

The backoff is important for certificate chains that change on every connection, such as a TLS inspection proxy. Without it, repeated callers would repeatedly start or poll checks that can never hit the cache. A worker that exceeds `OPENFRAME_TLS_CHECK_OVERDUE_MS` is treated as hung by the chain thread, while its eventual return path still owns the responsibility to free an abandoned job.

## Logging and Diagnostics

A caller may provide an `OpenFrameTlsCheck_LogSink`. The module logs the platform verdict, host, short leaf fingerprint, chain count, reason, and elapsed evaluation time. To prevent repeated failures from flooding logs, only `OPENFRAME_TLS_CHECK_MAX_LOGGED` verdicts are logged during one agent lifetime. The next eligible call emits one summary line and disables further verdict logging until restart.

Reasons are intentionally compact and bounded. Examples include certificate parsing failures, host conversion failures, platform error codes, policy error codes, `check not started`, and `unsupported platform`. The leaf fingerprint in a log is only the first eight bytes of the SHA-256 digest; it identifies a certificate for operators without exposing the complete digest in the log message.

## Operational Contract

Callers should:

- Pass the same host spelling used by the TLS connection policy.
- Preserve the complete server-provided chain when available.
- Treat `Trusted` as an operating-system trust verdict for the exact host and chain key.
- Treat `NotTrusted` and `Error` as non-success outcomes and inspect the reason where useful.
- Treat `Pending` as a request to retry through the surrounding connection or control-channel flow.
- Provide a writable reason buffer when they need diagnostics.
- Check `OpenFrameTlsCheck_Supported` before relying on platform verification.

`OpenFrameTlsCheck_Running` collects completed work as a side effect, then reports whether a current job is still within the overdue threshold. It is therefore useful for status reporting, but it does not start or cancel a check.

## Resource and Failure Handling

The module frees every DER buffer when a job is collected, abandoned, or rejected after partial construction. Windows certificate stores and contexts are released on every exit path. macOS Core Foundation objects are released in the common cleanup section. A failed worker creation frees the job immediately and returns `Error` with `check not started`.

The implementation protects the caller from malformed input through host length checks, leaf presence checks, digest and DER encoding checks, bounded certificate counts, and bounded reason formatting. On Microsoft C builds, the worker also catches structured exceptions around the Windows verification call and converts them into an `Error` verdict.

## Configuration Constants

The source defines the following limits and policy controls. Their values are supplied by the corresponding public header or build configuration where applicable:

| Constant or field | Role |
| --- | --- |
| `OPENFRAME_TLS_CHECK_HOST_MAX` | Maximum host storage, including the terminating byte. |
| `OPENFRAME_TLS_CHECK_MAX_CERTS` | Maximum certificates copied into one job. |
| `OPENFRAME_TLS_CHECK_CACHE_SIZE` | Number of cached verdict entries. |
| `OPENFRAME_TLS_CHECK_LINE_MAX` | Maximum formatted log line size. |
| `OPENFRAME_TLS_CHECK_TRUSTED_TTL_MS` | Upper bound for a trusted cache result. |
| `OPENFRAME_TLS_CHECK_REFUSED_TTL_MS` | Lifetime for a non-trusted or error cache result. |
| `OPENFRAME_TLS_CHECK_WAIT_MS` | Initial synchronous wait interval. |
| `OPENFRAME_TLS_CHECK_OVERDUE_MS` | Threshold at which a worker is abandoned. |
| `OPENFRAME_TLS_CHECK_MAX_LOGGED` | Number of verdict log messages allowed per process lifetime. |

## Summary

Tls Certificate Checking is a platform bridge for OpenFrame's server-certificate verdict. It combines OpenSSL DER serialization and SHA-256 identity, native Windows or macOS trust evaluation, bounded asynchronous work, stale-trusted refresh, and ownership-safe cleanup. The result is a responsive control-channel integration that can distinguish a fresh trusted verdict, a cached refusal, an unresolved pending check, and a platform or input error without conflating unsupported operating systems with successful validation.
