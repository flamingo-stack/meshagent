# Microscript Sha256

## Overview

The Microscript Sha256 module exposes hashing and, when TLS support is enabled, RSA signing and verification facilities to the Duktape-based Microscript runtime. Although the module name emphasizes SHA-256, the implementation registers streaming adapters for MD5, SHA-1, SHA-256, SHA-384, and SHA-512.

The implementation is native C code in [`microscript/ILibDuktape_SHA256.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_SHA256.c). It translates Duktape objects and buffers into OpenSSL digest contexts, and translates completed digest results back into Node.js-compatible Duktape buffer objects.

The module has two operating modes:

- **Hashing:** synchronous one-shot hashing plus writable-stream hashing that emits a `hash` event when the stream ends.
- **Signing and verification:** SHA-256 signing, SHA-256/SHA-384/SHA-512 verification, and one-shot RSA signing and verification when `MICROSTACK_NOTLS` is not defined.

## Responsibilities

Microscript Sha256 is responsible for:

1. Registering native module handlers with the Duktape module-search system.
2. Creating per-instance digest state backed by OpenSSL `EVP_MD_CTX` objects.
3. Accepting data through writable-stream callbacks and forwarding each chunk to `EVP_DigestUpdate`.
4. Finalizing digests and emitting binary results as Duktape buffer objects.
5. Supporting one-shot digest methods through `syncHash`.
6. Managing certificate-backed signing and verification state for TLS-enabled builds.
7. Reporting failed signatures through rejected promises or boolean verification results, depending on the API used.

It does not implement the digest algorithms itself. OpenSSL supplies the cryptographic primitives, while Duktape, the Microscript writable-stream implementation, and the event-emitter implementation supply the runtime integration.

## Architecture Overview

```mermaid
flowchart LR
    Runtime["Duktape Microscript Runtime"] --> Registry["Duktape Module Search Registry"]
    Registry --> HashModules["MD5Stream, SHA1Stream, SHA256Stream"]
    Registry --> ExtendedHash["SHA384Stream, SHA512Stream"]
    Registry --> SigningModules["Signer, Verifier, RSA"]
    HashModules --> Stream["Writable Stream Adapter"]
    ExtendedHash --> Stream
    SigningModules --> Stream
    Stream --> Digest["OpenSSL EVP Digest Context"]
    SigningModules --> Crypto["OpenSSL EVP Sign and Verify"]
    Crypto --> Certificate["util_cert Certificate and Key"]
    Stream --> Events["Duktape Event Emitter"]
    Events --> Result["Buffer Result or Promise Outcome"]
```

The module is an adapter layer. Duktape code selects a registered module, the adapter creates native state, and OpenSSL performs the digest or public-key operation. The stream and event components are supplied by the wider Microscript runtime rather than reimplemented here.

## Module Registration

`ILibDuktape_SHA256_Init()` registers module-search handlers under these names:

| Module name | Purpose | TLS requirement |
| --- | --- | --- |
| `MD5Stream` | Streaming and synchronous MD5 hashing | Always registered |
| `SHA1Stream` | Streaming and synchronous SHA-1 hashing | Always registered |
| `SHA256Stream` | Streaming and synchronous SHA-256 hashing | Always registered |
| `SHA384Stream` | Streaming and synchronous SHA-384 hashing | Always registered |
| `SHA512Stream` | Streaming and synchronous SHA-512 hashing | Always registered |
| `SHA256Stream_Signer` | Streaming SHA-256 signing | Disabled with `MICROSTACK_NOTLS` |
| `SHA256Stream_Verifier` | Streaming SHA-256 verification | Disabled with `MICROSTACK_NOTLS` |
| `SHA384Stream_Verifier` | Streaming SHA-384 verification | Disabled with `MICROSTACK_NOTLS` |
| `SHA512Stream_Verifier` | Streaming SHA-512 verification | Disabled with `MICROSTACK_NOTLS` |
| `RSA` | One-shot RSA signing and verification | Disabled with `MICROSTACK_NOTLS` |

The registration layer only publishes module factories. Actual digest contexts are allocated when a stream instance is created.

## Hashing Components

### Digest State Structures

Each hash family has a native state structure containing the Duktape context, a reference to the JavaScript object, a fixed-size output buffer, and an OpenSSL digest context:

- `ILibDuktape_MD5_Data` stores an MD5 context and an MD5-sized result buffer.
- `ILibDuktape_SHA1_Data` stores a SHA-1 context and a SHA-1-sized result buffer.
- `ILibDuktape_SHA256_Data` stores a SHA-256 context and a SHA-256-sized result buffer.
- `ILibDuktape_SHA512_Data` is used for both SHA-384 and SHA-512. The selected algorithm determines the OpenSSL initialization and output size.

The `ctx` and `object` fields allow native completion callbacks to return to the correct Duktape object. The digest context is released after finalization for streaming operations.

### Streaming Hash Lifecycle

Each stream factory creates a Duktape object, associates a native state buffer with it, creates an event emitter, and initializes an OpenSSL digest context. The writable-stream adapter then invokes the algorithm-specific write and end callbacks.

```mermaid
sequenceDiagram
    participant Script as Microscript Script
    participant Factory as Stream Factory
    participant Native as Native Digest State
    participant Stream as Writable Stream
    participant EVP as OpenSSL EVP
    participant Event as Hash Event

    Script->>Factory: require module and call create
    Factory->>Native: allocate state and digest context
    Factory->>Stream: initialize writable stream callbacks
    Script->>Stream: write data chunks
    Stream->>Native: invoke algorithm write callback
    Native->>EVP: EVP_DigestUpdate(chunk)
    Script->>Stream: end stream
    Stream->>Native: invoke algorithm end callback
    Native->>EVP: EVP_DigestFinal_ex()
    Native->>Event: emit hash with Buffer
    Event-->>Script: completed digest
```

The write callbacks always return `ILibTransport_DoneState_COMPLETE` after forwarding a chunk. If the context has already been cleared, the hash write callbacks skip the OpenSSL update. The end callbacks finalize the digest, free the context, create an external buffer view, and emit `hash` with a Node.js-compatible buffer object.

### Synchronous Hashing

The `syncHash` method accepts a Duktape buffer or string-compatible value through the module's buffer conversion helper. It creates a temporary OpenSSL context, initializes the selected digest, updates it once, finalizes it into the instance's result buffer, and returns a buffer view.

The synchronous methods are:

| Stream | Factory | Method | OpenSSL algorithm |
| --- | --- | --- | --- |
| MD5 | `MD5Stream.create()` | `syncHash` | `EVP_md5()` |
| SHA-1 | `SHA1Stream.create()` | `syncHash` | `EVP_sha1()` |
| SHA-256 | `SHA256Stream.create()` | `syncHash` | `EVP_sha256()` |
| SHA-384 | `SHA384Stream.create()` | `syncHash` | `EVP_sha384()` |
| SHA-512 | `SHA512Stream.create()` | `syncHash` | `EVP_sha512()` |

The source also contains documentation comments describing string-returning hash methods, but the implementation shown registers `syncHash` and the binary `hash` event. Consumers should therefore treat the buffer APIs as the authoritative interface unless another layer adds string conversion.

## Signing and Verification

Signing and verification are compiled only when TLS support is available. They use certificate material represented by `struct util_cert` and OpenSSL public-key primitives.

### Streaming SHA-256 Signer

`SHA256Stream_Signer` exposes a `Create` method. It accepts certificate material through one of the following forms:

- A `MeshAgent` object containing the non-leaf certificate.
- A `pfx` buffer and `passphrase`, which are decoded with `util_from_p12`.
- A direct non-leaf certificate property.

The signer initializes `EVP_DigestSignInit` with SHA-256 and the certificate private key. Incoming chunks are passed to `EVP_DigestSignUpdate`. At stream completion, the implementation determines the signature length, allocates a Duktape buffer, calls `EVP_DigestSignFinal`, and invokes the configured `OnSignature` callback with the signature buffer.

The signer retains the OpenSSL context in `ILibDuktape_SHA256_Signer_Data`. Its finalizer frees that context if it remains allocated.

### Streaming Verifiers

The SHA-256, SHA-384, and SHA-512 verifier factories share the same verifier implementation. Each factory supplies a different digest pointer through the `mdtype` property.

A verifier receives a certificate and signature, creates a promise, initializes `EVP_DigestVerifyInit` with the certificate public key, and exposes a writable stream. Chunks are processed with `EVP_DigestVerifyUpdate`. At completion:

- A valid signature resolves the promise.
- An invalid signature rejects the promise with `Signature Failed`.
- An OpenSSL error rejects the promise with an error containing the OpenSSL error code.

The verifier's native state is guarded with `ILibMemory_CanaryOK` before processing data or completing the stream.

```mermaid
flowchart TD
    Input["Script Data and Signature"] --> Verifier["Verifier Create"]
    Verifier --> Cert["Certificate Public Key"]
    Verifier --> VerifyInit["EVP Digest Verify Init"]
    VerifyInit --> Updates["Digest Verify Updates"]
    Updates --> Final["EVP Digest Verify Final"]
    Final --> Decision{{"Signature valid?"}}
    Decision -->|"yes"| Resolve["Resolve Promise"]
    Decision -->|"no"| Reject["Reject with Signature Failed"]
    Decision -->|"error"| Error["Reject with OpenSSL Error"]
```

### One-Shot RSA API

The TLS-enabled `RSA` module exposes `sign`, `verify`, and a `TYPES` object containing `SHA256`, `SHA384`, and `SHA512` digest identifiers.

`sign` obtains a private key from `util_cert`, rejects the operation if private-key access is unavailable, selects a supported digest by NID, and calls `EVP_DigestSign`. It returns a buffer containing the signature.

`verify` obtains the public key from the certificate, selects a supported digest, and calls `EVP_DigestVerify`. It returns a boolean. Unsupported digest types, allocation failures, and verification failures result in `false` rather than a thrown OpenSSL error.

## Data and Memory Flow

```mermaid
flowchart LR
    Chunk["Input Buffer"] --> Convert["Duktape Buffer Conversion"]
    Convert --> Update["EVP Digest Update"]
    Update --> Context["EVP MD Context"]
    Context --> Finalize["EVP Digest Final"]
    Finalize --> NativeBuffer["Fixed Native Result Buffer"]
    NativeBuffer --> External["Duktape External Buffer"]
    External --> View["Node.js-Compatible Buffer View"]
    View --> Consumer["Script Consumer"]
```

Important ownership boundaries are:

- Duktape owns the JavaScript-visible object and buffer wrappers.
- The native state is stored in Duktape-managed fixed buffers associated with private property keys.
- OpenSSL owns the allocated `EVP_MD_CTX` until the module explicitly frees it.
- Streaming end callbacks free digest contexts before emitting results.
- Certificate and key lifetime is supplied by the certificate owner; the signer may allocate certificate storage when decoding a PFX input.

## Component Relationships

The core components in `ILibDuktape_SHA256.c` participate in the following relationships:

| Component | Role |
| --- | --- |
| `ILibDuktape_SHA256_Data` | SHA-256 stream state and output storage |
| `ILibDuktape_SHA512_Data` | SHA-384 and SHA-512 stream state and output storage |
| `ILibDuktape_SHA1_Data` | SHA-1 stream state and output storage |
| `ILibDuktape_MD5_Data` | MD5 stream state and output storage |
| `ILibDuktape_SHA256_Signer_Data` | SHA-256 signing context, stream, certificate-related callbacks, and signature callback state |
| `ILibDuktape_Verifier_Data` | Verification context, writable stream, certificate, signature, and promise state |
| `ILibDuktape_WritableStream` | Stream callback integration used by hashing, signing, and verification |
| `util_cert` | Certificate, private-key, and public-key representation used by TLS-enabled operations |

The module also depends on Duktape helpers for buffer access, private properties, finalizers, method creation, and uncaught-exception handling. The event emitter dispatches completed hash values and signer callbacks.

## Error and Edge-Case Behavior

- If an OpenSSL digest context cannot be allocated, synchronous hash methods still return a buffer backed by the instance state, but the digest contents are not populated by that failed context.
- Streaming hash writes ignore input after their digest context has been cleared.
- Hash event callback exceptions are routed through the Duktape uncaught-exception handler.
- PFX decoding failures return `Invalid PFX/Passphrase`.
- Signer creation rejects unrecognized certificate parameters.
- Signing without an accessible private key returns `Private Key Access Denied`.
- RSA signing rejects unsupported digest identifiers and OpenSSL signing failures.
- RSA verification returns `false` for unsupported digest identifiers and verification errors.
- The verifier distinguishes invalid signatures from OpenSSL errors and reports them through promise rejection.
- `ILibDuktape_SHA256_VERIFIER_Create` is present as a symbol but returns `Not implemented`; the active verifier path is `ILibDuktape_VERIFIER_Create`, which is shared by the SHA-256, SHA-384, and SHA-512 verifier factories.

## Security Considerations

- MD5 and SHA-1 are retained for compatibility and should not be selected for new integrity or signature designs.
- Hashes are not authentication. Use the certificate-backed signing and verification paths when authenticity is required.
- Private-key operations depend on the `util_cert` object and its key access policy. The signer does not bypass a missing private key.
- PFX passwords are passed to the certificate decoder and should be handled as sensitive data by the caller.
- Signature verification must be performed with the correct certificate and digest type. A successful cryptographic verification does not, by itself, establish certificate trust or authorization.
- Consumers should treat returned buffers as binary values and apply explicit encoding when converting them for transport or display.

## Maintenance Guidance

When changing this module:

1. Preserve the pairing between each stream factory, its private pointer property, its write callback, its end callback, and its OpenSSL digest.
2. Free every `EVP_MD_CTX` on both normal completion and finalization paths.
3. Keep Duktape stack operations balanced around event dispatch, promise handling, and buffer creation.
4. Update TLS guards when adding certificate-backed functionality so non-TLS builds remain compilable.
5. Test both one-shot and streaming paths because they use different OpenSSL context lifecycles.
6. Verify binary digest lengths for every algorithm, especially the shared SHA-384/SHA-512 state structure.
7. Keep error behavior consistent with the existing API: buffer-returning hash methods, callback-based signing, promise-based streaming verification, and boolean one-shot verification.

## Summary

Microscript Sha256 is a native Duktape bridge for OpenSSL hashing and certificate-backed RSA operations. Its primary abstraction is a writable stream that accumulates input through `EVP_DigestUpdate` and emits a binary digest on completion. It also provides synchronous digest methods and, in TLS-enabled builds, streaming and one-shot signing and verification. The design keeps cryptographic state in native OpenSSL contexts while exposing results through Duktape buffers and runtime events.
