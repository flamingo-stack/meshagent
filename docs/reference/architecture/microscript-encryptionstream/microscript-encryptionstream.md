# Microscript Encryptionstream

The Microscript Encryptionstream module exposes AES-256-CTR encryption and decryption as paired Duktape duplex streams. It is a native C integration layer for Microscript: callers provide a key and initialization vector, then write ciphertext to `encryptedStream` or plaintext to `decryptedStream`.

The module is implemented in `microscript/ILibDuktape_EncryptionStream.c`. It is available only when TLS and cryptographic support are enabled, because the implementation uses OpenSSL EVP cipher contexts and is omitted when `MICROSTACK_NOTLS` is defined.

## Purpose and Scope

Microscript Encryptionstream provides four capabilities:

- Create a stream pair backed by AES-256 in CTR mode.
- Decode base64 key and initialization-vector strings, or accept raw Duktape buffers.
- Transform data incrementally through the existing Duktape duplex-stream abstraction.
- Generate a Duktape buffer populated with cryptographically suitable random bytes through the platform `util_random` helper.

The module does not define a network protocol, persist keys, or negotiate cryptographic parameters. The caller is responsible for choosing, transporting, and protecting the key and initialization vector.

## Architecture Overview

The implementation combines a Duktape module registration layer, two duplex streams, and two OpenSSL cipher contexts. The stream pair is attached to one JavaScript-visible object, while native state is kept in an internal buffer associated with that object.

```mermaid
flowchart TD
    Module["Encryptionstream module"] --> Factory["Create(options)"]
    Factory --> State["Encryptionstream native state"]
    State --> EncContext["AES-256-CTR encrypt context"]
    State --> DecContext["AES-256-CTR decrypt context"]
    State --> Encrypted["encryptedStream"]
    State --> Decrypted["decryptedStream"]
    Encrypted --> DecryptSink["Decrypt write sink"]
    DecryptSink --> DecryptedOutput["Decrypted output"]
    Decrypted --> EncryptSink["Encrypt write sink"]
    EncryptSink --> EncryptedOutput["Encrypted output"]
    Finalizer["Duktape finalizer"] --> EncContext
    Finalizer --> DecContext
```

### Native State

`ILibDuktape_EncryptionStream_Ptrs` is the central state structure. It stores:

- The owning Duktape context and JavaScript object handle.
- A duplex stream pointer for the encrypted side.
- A duplex stream pointer for the clear, or decrypted, side.
- One OpenSSL `EVP_CIPHER_CTX` for encryption.
- One OpenSSL `EVP_CIPHER_CTX` for decryption.

The native state is allocated in a Duktape fixed buffer and stored as a private property on the returned object. Private property names are prefixed with the module's internal `\xFF` convention, reducing the chance of collision with application properties.

## Module Registration

`ILibDuktape_EncryptionStream_init()` registers the module search handler named `EncryptionStream` unless `MICROSTACK_NOTLS` is defined. The handler creates a module object and adds two instance methods:

- `Create`
- `GenerateRandom`

The generated module object therefore follows this conceptual usage pattern:

```javascript
const EncryptionStream = require('EncryptionStream');
const streamPair = EncryptionStream.Create({ key, iv });
const randomBytes = EncryptionStream.GenerateRandom(32);
```

The exact surrounding stream methods come from the shared Duktape duplex-stream implementation. This module only supplies the cryptographic transformation callbacks and exposes the two stream properties.

## Public API

### `Create(options)`

Creates an encryption-stream object and returns it to Microscript.

Required options:

| Option | Accepted forms | Meaning |
| --- | --- | --- |
| `key` | Base64 string or raw buffer | AES key material. The implementation initializes AES-256, so callers must provide key material appropriate for a 256-bit key. |
| `iv` | Base64 string or raw buffer | Initial counter state for AES-CTR. |

If `key` or `iv` is absent, creation fails with a Duktape error. Strings are base64-decoded into internal buffers. Non-string values are treated as buffers by the native implementation.

The returned object exposes:

- `encryptedStream`: writing ciphertext here decrypts it and forwards plaintext to the paired stream's readable side.
- `decryptedStream`: writing plaintext here encrypts it and forwards ciphertext to the paired stream's readable side.

The property names describe the data represented by the corresponding output direction: the encrypted stream emits encrypted data, while the decrypted stream emits decrypted data. Internally, each stream's write sink performs the opposite transformation on incoming data.

### `GenerateRandom(numBytes)`

Allocates a buffer of `numBytes`, fills it with `util_random`, and returns it as a Node.js-compatible Duktape buffer object. This is useful for producing key or IV material, but callers must still apply an appropriate key-management policy and ensure that random values are not reused incorrectly.

## Stream Data Flow

The two streams share the same key and IV and maintain separate cipher contexts. Data is processed in chunks of up to 4,096 bytes per EVP update call.

```mermaid
flowchart LR
    PlainInput["Plaintext input"] --> DecryptedStream["decryptedStream write"]
    DecryptedStream --> EncryptUpdate["EVP_EncryptUpdate"]
    EncryptUpdate --> CipherOutput["Ciphertext output"]
    CipherOutput --> EncryptedReader["encryptedStream readable side"]
    CipherInput["Ciphertext input"] --> EncryptedStream["encryptedStream write"]
    EncryptedStream --> DecryptUpdate["EVP_DecryptUpdate"]
    DecryptUpdate --> PlainOutput["Plaintext output"]
    PlainOutput --> DecryptedReader["decryptedStream readable side"]
```

### Encryption Direction

The `decryptedStream` write sink receives plaintext. It repeatedly calls `EVP_EncryptUpdate` with at most 4,096 bytes, writes the resulting bytes to the encrypted duplex stream, and returns the duplex stream's completion state.

When the input stream ends, the corresponding end sink calls `EVP_EncryptFinal`, forwards any final bytes, and ends the encrypted stream.

### Decryption Direction

The `encryptedStream` write sink receives ciphertext. It repeatedly calls `EVP_DecryptUpdate` with at most 4,096 bytes and writes the resulting plaintext to the clear/decrypted duplex stream.

When ciphertext input ends, the corresponding end sink calls `EVP_DecryptFinal`. If finalization fails, the module emits an `error` event with the message `Decrypt Error` on the decrypted stream. It then ends that stream. Any final plaintext produced by successful finalization is written before the stream is ended.

## Component Interaction

```mermaid
sequenceDiagram
    participant Script as Microscript caller
    participant Factory as Create factory
    participant Pair as Stream pair
    participant EVP as OpenSSL EVP
    participant Consumer as Stream consumer
    Script->>Factory: Create key and iv
    Factory->>EVP: Initialize AES-256-CTR contexts
    Factory-->>Script: Return encryptedStream and decryptedStream
    Script->>Pair: Write plaintext to decryptedStream
    Pair->>EVP: Encrypt update in chunks
    EVP-->>Pair: Ciphertext chunks
    Pair-->>Consumer: Emit encrypted output
    Script->>Pair: Write ciphertext to encryptedStream
    Pair->>EVP: Decrypt update in chunks
    EVP-->>Pair: Plaintext chunks
    Pair-->>Consumer: Emit decrypted output
```

## Backpressure and Completion

Each write sink forwards the return value of `ILibDuktape_DuplexStream_WriteData` into the transport completion state:

- A zero result produces `ILibTransport_DoneState_COMPLETE`.
- A nonzero result produces `ILibTransport_DoneState_INCOMPLETE`.

The resume callbacks connect backpressure across the pair. Resuming the encrypted side marks the clear side ready, and resuming the clear side marks the encrypted side ready. Pause callbacks currently perform no additional work.

```mermaid
flowchart TD
    Write["Write transformed data"] --> Ready{"Downstream ready?"}
    Ready -->|"Yes"| Complete["Return COMPLETE"]
    Ready -->|"No"| Incomplete["Return INCOMPLETE"]
    Incomplete --> Resume["Peer resume callback"]
    Resume --> PeerReady["Mark opposite stream ready"]
    PeerReady --> Write
```

## Lifecycle and Resource Management

Creation performs the following operations:

1. Validate that `key` and `iv` properties exist.
2. Convert string key and IV values from base64 into Duktape buffers.
3. Allocate and attach the native pointer structure.
4. Create the two duplex streams and attach their callbacks.
5. Expose the `encryptedStream` and `decryptedStream` properties through Duktape getters.
6. Register a Duktape finalizer.
7. Allocate and initialize separate encryption and decryption EVP contexts with AES-256-CTR.

The finalizer releases both EVP contexts with `EVP_CIPHER_CTX_free`. The stream objects and Duktape-managed buffers remain under Duktape's garbage-collection ownership. The source does not expose an explicit close or reset operation, so a new `Create` call is required to establish a new cipher state.

```mermaid
stateDiagram-v2
    [*] --> Registered
    Registered --> Created: Create with key and iv
    Created --> Active: EVP contexts initialized
    Active --> Active: Process stream chunks
    Active --> Ending: Input stream ends
    Ending --> Active: Final bytes emitted
    Ending --> Finalized: Finalizer runs
    Finalized --> [*]
```

## Cryptographic Behavior

The implementation selects `EVP_aes_256_ctr()` for both contexts. AES-CTR transforms data as a stream, so it does not require block-aligned writes and does not add padding in the normal update path. The encryption and decryption contexts are initialized independently with the same key and IV.

Operational considerations:

- Reusing the same key and IV pair for multiple independent messages is unsafe for CTR mode because it can expose relationships between plaintexts.
- The module provides confidentiality transformation only. AES-CTR does not authenticate ciphertext, and `EVP_DecryptFinal` failure should not be treated as a complete integrity check for arbitrary tampering.
- Key and IV sizes are not explicitly validated in this source before being passed to OpenSSL. Callers should supply correctly sized material and validate inputs at the API boundary.
- Base64 strings are decoded natively; malformed or unexpected lengths should be rejected by callers before use.
- The random-buffer helper generates bytes, but it does not label whether they are intended for a key, IV, nonce, or other purpose.

## Error Handling

Creation errors are raised through `ILibDuktape_Error` when the required `key` or `iv` option is absent. During decryption finalization, a failure emits an `error` event on the decrypted stream with `Decrypt Error`. If invoking the event handler itself raises an exception, the module routes it to `ILibDuktape_Process_UncaughtException`.

The update callbacks do not inspect the return values from `EVP_EncryptUpdate` or `EVP_DecryptUpdate`. Consumers should therefore treat input validation, stream errors, and correct cipher configuration as part of the integration contract.

## Build and Availability Constraints

The implementation includes the OpenSSL AES and crypto headers only when TLS support is enabled. When `MICROSTACK_NOTLS` is defined:

- The native pointer structure and cryptographic callbacks are not compiled.
- The module registration handler is not added.
- `ILibDuktape_EncryptionStream_init` becomes a no-op.

A build that needs this module must therefore include the OpenSSL EVP implementation and the shared Microscript Duktape stream and helper facilities.

## Maintenance Notes

Changes to this module should preserve the following invariants:

- Keep encryption and decryption contexts independent so each direction maintains its own stream position.
- Keep stream end handling paired: finalization must occur before the destination stream is ended.
- Preserve backpressure propagation through the peer resume callbacks.
- Free both EVP contexts in the finalizer.
- Avoid exposing private Duktape state properties as public API.
- Treat key, IV, authentication, and nonce-reuse policy as security-sensitive API behavior, not merely stream plumbing.

The module is intentionally narrow: stream composition, event behavior, and Duktape object mechanics are delegated to the shared Microscript stream infrastructure, while this file owns cipher setup, chunk transformation, finalization, and random-byte generation.
