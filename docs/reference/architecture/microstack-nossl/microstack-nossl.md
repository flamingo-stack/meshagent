# Microstack Nossl

## Overview

The Microstack Nossl module provides a small, self-contained collection of message-digest and keyed-digest primitives for builds that do not link against OpenSSL. It contains the public context definitions and function declarations for MD5, SHA-1, SHA-224, SHA-256, SHA-384, SHA-512, and HMAC.

The module is implemented as C headers under `microstack/nossl/` and is intended to be paired with the corresponding C implementations during compilation. It does not provide sockets, certificate validation, TLS, key exchange, or encryption. Its responsibility is limited to hashing and message authentication building blocks that other Microstack and MeshAgent components can call.

## Architectural Role

Microstack Nossl sits at the cryptographic utility layer. Networking, WebRTC, WebClient, and agent components can use it when they need a digest without depending on an external SSL library. The module exposes stateful contexts so callers can process data incrementally rather than loading an entire payload into memory.

```mermaid
flowchart TD
    Consumer["Microstack or MeshAgent Consumer"] --> DigestAPI["Digest API"]
    Consumer --> HmacAPI["HMAC API"]
    DigestAPI --> Contexts["Algorithm Contexts"]
    HmacAPI --> Unified["USHA Context"]
    Unified --> Contexts
    Contexts --> Result["Digest Bytes"]
    Result --> Consumer
    Contexts -.-> NoTls["No TLS or Certificate Handling"]
```

### Module Boundaries

The module has three public header areas:

- `microstack/nossl/md5.h` defines the OpenSSL-compatible MD5 context and lifecycle functions.
- `microstack/nossl/sha1.h` defines a compact SHA-1 context and compatibility macros for the conventional `SHA_CTX`, `SHA1_Update`, and `SHA1_Final` names.
- `microstack/nossl/sha.h` defines the FIPS-style SHA family contexts, the unified SHA interface, and HMAC interfaces.

The `HAVE_OPENSSL` conditional in `md5.h` allows a build to substitute OpenSSL's MD5 declarations. When OpenSSL is unavailable, the local `MD5_CTX` definition and declarations are used instead. The SHA headers provide local declarations directly.

## Component Inventory

### MD5 Context

`meshagent.microstack.nossl.md5::MD5_CTX` stores the MD5 chaining state and pending input. Its fields include low and high length counters, four 32-bit working words, a 64-byte input buffer, and sixteen 32-bit block words. The declared lifecycle is:

1. `MD5_Init` initializes the context.
2. `MD5_Update` consumes zero or more input bytes.
3. `MD5_Final` writes the 16-byte digest and completes the operation.

The interface follows the familiar OpenSSL naming convention, which reduces adapter code in callers. MD5 is not suitable for new security-sensitive integrity or authentication designs; its presence is primarily for compatibility with existing protocols and data formats.

### Compact SHA-1 Context

`meshagent.microstack.nossl.sha1::sha1nfo` is a compact SHA-1 implementation context. It contains a 64-byte working buffer, five 32-bit state words, a byte counter, a buffer offset, and storage for HMAC key material and the inner hash.

The header aliases this type to `SHA_CTX` and exposes two implementation-specific operations:

- `sha1_write` appends input bytes to the context.
- `sha1_result` finalizes or retrieves the SHA-1 result buffer.

It also supplies compatibility forms for `SHA1_Init`, `SHA1_Update`, and `SHA1_Final`. The `SHA1_Final` macro copies 20 result bytes into caller storage. Callers should treat the result operation as the end of the context lifecycle and should not continue writing to the same context afterward.

### SHA-1 Context

`meshagent.microstack.nossl.sha::SHA1Context` is the standards-oriented SHA-1 context. It stores a 160-bit intermediate digest, a 64-bit message length represented by two 32-bit fields, a 64-byte message block, the current block index, and `Computed` and `Corrupted` status flags.

Its operations are `SHA1Reset`, `SHA1Input`, `SHA1FinalBits`, and `SHA1Result`. The `FinalBits` operation supports a final partial byte, which is useful for conformance-oriented callers but is not needed by ordinary byte-aligned messages.

### SHA-224 and SHA-256 Contexts

`meshagent.microstack.nossl.sha::SHA224Context` is an alias of `SHA256Context`, because SHA-224 uses the SHA-256 compression structure with different initial values and a shorter result. `meshagent.microstack.nossl.sha::SHA256Context` stores eight 32-bit intermediate words, a 64-bit message length, a 64-byte message block, the block index, and status flags.

Both algorithms expose reset, byte input, partial-bit finalization, and result operations. SHA-224 produces 28 bytes, while SHA-256 produces 32 bytes.

### SHA-384 and SHA-512 Contexts

`meshagent.microstack.nossl.sha::SHA384Context` is an alias of `SHA512Context`, because SHA-384 uses the SHA-512 compression structure with different initial values and a shorter result. `meshagent.microstack.nossl.sha::SHA512Context` stores eight 64-bit intermediate words and 64-bit length fields by default, with a `USE_32BIT_ONLY` representation available for environments that cannot use 64-bit state directly.

These algorithms process 128-byte message blocks. SHA-384 produces 48 bytes and SHA-512 produces 64 bytes. As with the smaller SHA variants, callers use reset, input, optional final-bit input, and result operations.

### Unified SHA Context

`meshagent.microstack.nossl.sha::USHAContext` selects one SHA variant through `whichSha` and contains a union of the algorithm-specific contexts. It is the common abstraction used by the HMAC implementation and by callers that select a digest algorithm at runtime.

The unified functions are:

- `USHAReset` selects and initializes a SHA variant.
- `USHAInput` appends byte-aligned data.
- `USHAFinalBits` appends a final partial-byte value.
- `USHAResult` writes the digest into caller-provided storage.
- `USHABlockSize`, `USHAHashSize`, and `USHAHashSizeBits` return algorithm metadata.

The `SHAversion` enumeration supports `SHA1`, `SHA224`, `SHA256`, `SHA384`, and `SHA512`.

### HMAC Context

`meshagent.microstack.nossl.sha::HMACContext` builds keyed hashing on top of `USHAContext`. It records the selected algorithm, digest size, and block size, embeds the active unified SHA context, and stores the outer key pad in `k_opad`.

The HMAC API supports both one-shot and incremental use:

- `hmac` processes a complete text buffer and key in one call.
- `hmacReset` initializes an incremental operation with an algorithm and key.
- `hmacInput` adds message bytes.
- `hmacFinalBits` adds a final partial-bit value.
- `hmacResult` writes the authentication digest.

The key is normalized according to the selected hash's block size by the implementation. Callers should use the digest length returned by the algorithm metadata rather than assuming that every HMAC result is 64 bytes; the output buffer is sized for the maximum SHA-512 digest.

## Digest Sizes And Blocks

| Algorithm | Digest Size | Message Block Size | Context |
|---|---:|---:|---|
| MD5 | 16 bytes | 64 bytes | `MD5_CTX` |
| SHA-1 | 20 bytes | 64 bytes | `SHA1Context` or `sha1nfo` |
| SHA-224 | 28 bytes | 64 bytes | `SHA224Context` |
| SHA-256 | 32 bytes | 64 bytes | `SHA256Context` |
| SHA-384 | 48 bytes | 128 bytes | `SHA384Context` |
| SHA-512 | 64 bytes | 128 bytes | `SHA512Context` |

The unified constants expose the SHA sizes programmatically. `USHAMaxHashSize` is 64 bytes and `USHA_Max_Message_Block_Size` is 128 bytes, so generic callers can allocate maximum-sized buffers while using the selected algorithm's actual size for transmission or comparison.

## Processing Flows

### Incremental Digest Flow

All standards-oriented SHA contexts follow the same conceptual lifecycle. Input can be split across any number of calls, provided the context is reset before reuse and the result is requested only after all input has been supplied.

```mermaid
flowchart LR
    Start["Allocate Context"] --> Reset["Reset Context"]
    Reset --> Input["Input One Or More Byte Ranges"]
    Input --> More{{"More Data?"}}
    More -->|"yes"| Input
    More -->|"no"| FinalBits["Finalize Optional Partial Bits"]
    FinalBits --> Result["Write Digest Result"]
    Result --> Reuse["Discard Or Reset For Reuse"]
```

`SHA1FinalBits`, `SHA224FinalBits`, `SHA256FinalBits`, `SHA384FinalBits`, and `SHA512FinalBits` are optional for byte-aligned input. A caller that uses them must observe the state transition rules and must not append ordinary input after finalization.

### HMAC Flow

HMAC starts with a selected SHA variant and a key. The implementation prepares the inner and outer keyed states, accepts message data, and emits the selected digest size.

```mermaid
sequenceDiagram
    participant Caller
    participant Hmac as "HMAC API"
    participant Usha as "USHA Context"
    Caller->>Hmac: Select algorithm and key
    Hmac->>Usha: Initialize keyed inner state
    Caller->>Hmac: Supply message chunks
    Hmac->>Usha: Hash message bytes
    Caller->>Hmac: Request result
    Hmac->>Usha: Complete inner and outer hashes
    Usha-->>Hmac: Return digest bytes
    Hmac-->>Caller: Copy digest and length
```

## Error And State Handling

The SHA API defines these status values: `shaSuccess`, `shaNull`, `shaInputTooLong`, `shaStateError`, and `shaBadParam`. Implementations use them to report null arguments, invalid parameters, excessive input, and operations performed after finalization.

The `Computed` and `Corrupted` fields in the SHA contexts make terminal and invalid states explicit. Callers should check return values from reset, input, final-bit, and result functions, and should treat a non-success result as a failed digest operation. A context that has entered an error state should be discarded or reset according to the implementation contract rather than continuing blindly.

The compact SHA-1 interface is less explicit because `sha1_write` and `sha1_result` use a void or pointer-returning interface. Code using that interface should still follow the same lifecycle discipline and should ensure that destination buffers are large enough for 20 bytes.

## Integration With The Wider MeshAgent Stack

The module is designed to support neighboring low-level components rather than expose an application-facing service:

- WebClient and WebServer code can use digest or HMAC routines for protocol metadata and integrity checks.
- WebRTC and wrapper code can use hashing primitives as part of signaling or authentication support, while transport and certificate behavior remains outside this module.
- Agent and script-container code can use the routines for content fingerprints or keyed message validation when the build intentionally avoids OpenSSL.
- `microstack-crypto` and the OpenSSL-based modules provide broader cryptographic and certificate functionality. Microstack Nossl should not be treated as a replacement for those modules when encryption, X.509 processing, or TLS is required.

These relationships are layering relationships, not declarations that every neighboring component directly calls every function. Actual callers determine which algorithms are included in a particular build.

## Portability Considerations

The headers use standard integer types where available and keep platform-specific details out of the digest contexts. The SHA-512 context supports a `USE_32BIT_ONLY` configuration for constrained targets. The MD5 header also supports an OpenSSL-backed declaration path through `HAVE_OPENSSL`, allowing the same public names to work in builds that provide OpenSSL.

Because the module is header-driven, build integration must compile and link the matching implementation files. Including a header alone does not provide function bodies. Projects should also preserve the licensing and attribution notices present in the MD5, SHA-1, and SHA headers when redistributing the implementation.

## Security Guidance

MD5 and SHA-1 are retained for compatibility and interoperability. They should not be selected for new collision-resistant integrity designs. Prefer SHA-256 or a stronger SHA-2 variant for general-purpose hashing, and prefer HMAC with a secret key when authenticity is required.

Hashing is not encryption. A digest cannot be decrypted, and an unkeyed digest does not authenticate its source. Likewise, Microstack Nossl does not validate certificates, negotiate TLS, protect network traffic, or manage private keys. Those responsibilities belong to the higher-level cryptographic and transport layers.

## Maintenance Notes

When changing this module, preserve the public structure layouts and function signatures unless all dependent callers can be updated together. In particular:

- Keep digest output sizes synchronized with the `SHA*HashSize` constants.
- Keep `SHAversion` values aligned with unified-context dispatch.
- Ensure aliases for SHA-224 and SHA-384 continue to match their underlying compression contexts.
- Preserve the distinction between byte input and final partial-bit input.
- Test one-shot and chunked input with the same known-answer vectors.
- Test HMAC using keys shorter than, equal to, and longer than each algorithm's block size.
- Verify builds both with and without `HAVE_OPENSSL`, and where applicable with `USE_32BIT_ONLY`.

## Summary

Microstack Nossl is the portable digest foundation for no-SSL builds. Its three headers provide compatible MD5 and SHA-1 interfaces, a complete SHA-2 family, runtime-selected unified SHA processing, and one-shot or streaming HMAC. The module deliberately stops at hashing and keyed hashing, allowing networking and agent subsystems to consume predictable cryptographic primitives without taking ownership of TLS or certificate operations.
