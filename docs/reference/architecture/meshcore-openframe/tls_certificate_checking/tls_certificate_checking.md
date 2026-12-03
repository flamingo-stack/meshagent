# TLS Certificate Checking

The TLS Certificate Checking sub-module evaluates the OpenFrame control channel's server certificate with the operating system's trust APIs. It is implemented in `openframe_tls_check.c` and bridges OpenSSL certificate objects to Schannel on Windows or Security.framework on macOS.

## Core Components

`OpenFrameTlsCheck_Job` owns a copied host, the leaf and up to nine additional DER certificates, a SHA-256 cache key, validity timing, a verdict, and a worker-completion state. `OpenFrameTlsCheck_Entry` stores one cached verdict, reason, expiry, and leaf validity deadline. `timespec` supports monotonic timing and brief POSIX worker waits.

## Verification Flow

```mermaid
flowchart TD
    Input["Leaf, chain, and host"] --> Encode["Copy and encode certificates"]
    Encode --> Key["Hash host and length-prefixed chain"]
    Key --> Lookup["Search eight-entry cache"]
    Lookup -->|"Hit"| Return["Return verdict"]
    Lookup -->|"Miss"| Worker["Run one background worker"]
    Worker --> Native["Windows or macOS trust API"]
    Native --> Collect["Publish and collect result"]
    Collect --> Return
    Worker --> Pending["Return Pending if slow"]
```

## Platform Trust

Windows builds create an in-memory certificate store, build a server-authentication chain, apply an SSL policy for the UTF-8 host, and use cache-only revocation checks. macOS builds create Security.framework certificates and an SSL host policy, retain system anchors, and use `SecTrustEvaluateWithError` or the legacy `SecTrustEvaluate` path. Unsupported platforms return `Error` with `unsupported platform`.

## Caching and Concurrency

The cache has eight entries and keys the complete host and certificate chain, preventing a changed intermediate or leaf from reusing an earlier result. Trusted entries are bounded by both the configured trusted TTL and the leaf's `notAfter` time. A stale trusted result may be returned while a background refresh runs. Non-trusted results use the refusal TTL.

Only one worker runs at once. The chain thread owns the global job and cache; the worker writes its result before atomically transitioning from running to done. If the chain thread abandons an overdue job, the worker frees it when it returns. Slow evaluations produce `Pending`, with repeated pending calls using an increasing wait interval up to the configured cap.

## Public Operations

- `OpenFrameTlsCheck_Supported` reports whether native verification is available.
- `OpenFrameTlsCheck_Running` collects completed work and reports whether a current job remains active.
- `OpenFrameTlsCheck_Verify` validates input, returns a cached or native verdict, or returns `Pending` while evaluation continues.

The core component identities are `OpenFrameTlsCheck_Entry`, `OpenFrameTlsCheck_Job`, and `timespec` from `meshagent.meshcore.openframe_tls_check`.
