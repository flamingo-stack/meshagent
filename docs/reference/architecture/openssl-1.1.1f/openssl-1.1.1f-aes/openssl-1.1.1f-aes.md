# Openssl 1.1.1F Aes

## Overview

The Openssl 1.1.1F Aes module is the AES-focused slice of the OpenSSL 1.1.1F compatibility surface used by MeshAgent. Its core implementation begins with the low-level AES key schedule and block operations, then connects those operations to reusable block-cipher modes, the EVP abstraction, ASN.1 serialization, BIO-based I/O, configuration, error reporting, and encrypted container formats.

Although the module name emphasizes AES, the supplied component set also contains the public structures required to assemble and expose OpenSSL's broader cryptographic API. This documentation therefore treats AES as the center of a dependency graph rather than describing every header as an independent cipher implementation.

The module is a header/API boundary. The supplied files declare data layouts, constants, function signatures, opaque handles, and macros. They do not, by themselves, establish which compile-time algorithms are enabled; feature guards such as `OPENSSL_NO_AES`, `OPENSSL_NO_CMS`, and `OPENSSL_NO_ENGINE` are evaluated by the build configuration.

## Architecture Overview

```mermaid
flowchart TD
    App["MeshAgent callers"] --> EVP["EVP cipher abstraction"]
    App --> Direct["Direct AES API"]
    EVP --> AES["AES key schedule and block functions"]
    Direct --> AES
    AES --> Modes["Shared 128-bit mode helpers"]
    Modes --> AEAD["GCM, CCM, OCB, and XTS contexts"]
    EVP --> BIO["BIO streaming and buffering"]
    EVP --> ASN1["ASN.1 encoding templates"]
    ASN1 --> Containers["CMS, PKCS7, and PKCS12"]
    Config["Configuration and ENGINE selection"] --> EVP
    Memory["Crypto memory and thread services"] --> AES
    Errors["Error queue"] --> EVP
    Errors --> ASN1
```

At runtime, callers normally use EVP rather than the low-level AES functions. EVP selects an AES variant and mode, initializes an `EVP_CIPHER_CTX`, and dispatches updates and finalization to the selected implementation. The direct AES API remains important for internal mode helpers, hardware-optimized paths, compatibility code, and callers that need an explicit key schedule.

## Component Groups

### AES Core

The `openssl-1.1.1f/include/openssl/aes.h` declarations define the module's primary public contract:

- `AES_KEY` and `aes_key_st` hold the expanded round key in `rd_key` and the number of rounds in `rounds`.
- `AES_MAXNR` is 14, covering AES-256's maximum round count.
- `AES_BLOCK_SIZE` is 16 bytes.
- `AES_set_encrypt_key` and `AES_set_decrypt_key` build direction-specific schedules for 128-, 192-, or 256-bit keys.
- `AES_encrypt` and `AES_decrypt` process one 16-byte block.
- ECB, CBC, CFB1, CFB8, CFB128, OFB128, IGE, and bi-IGE entry points provide legacy and specialized mode interfaces.
- `AES_wrap_key` and `AES_unwrap_key` expose 128-bit key wrapping operations.

`AES_ENCRYPT` and `AES_DECRYPT` are direction selectors. The low-level functions use caller-owned input, output, key, and state buffers; callers are responsible for buffer sizing, IV lifecycle, alignment assumptions imposed by the implementation, and cleansing sensitive schedules when they are no longer needed.

### Shared Block-Cipher Modes

The `openssl-1.1.1f/include/openssl/modes.h` declarations factor common mode logic away from a particular cipher. The `block128_f` callback lets CBC, CTR, OFB, and CFB helpers invoke a cipher's 16-byte block primitive. This layer includes:

- CBC encryption and decryption.
- CTR, including a CTR32 optimization callback.
- OFB and CFB with byte, bit, and full-block variants.
- Ciphertext stealing and NIST ciphertext-stealing helpers.
- AES key wrapping and padded key wrapping.
- GCM, CCM, OCB, and XTS context types and operations.

The mode contexts are stateful. GCM and CCM maintain authentication state, OCB tracks offsets and checksums, and XTS uses a second key for the tweak calculation. A context must not be reused across messages unless the relevant initialization and IV or nonce setup functions explicitly permit it.

```mermaid
flowchart LR
    Key["AES_KEY"] --> Block["AES block callback"]
    Block --> CBC["CBC and CTS"]
    Block --> CFB["CFB and OFB"]
    Block --> CTR["CTR"]
    Block --> GCM["GCM authentication"]
    Block --> CCM["CCM authentication"]
    Block --> Wrap["Key wrap"]
    Key --> XTS["XTS with tweak key"]
```

### EVP Cipher Integration

The `openssl-1.1.1f/include/openssl/evp.h` declarations provide the preferred algorithm-neutral entry point. AES registrations expose variants such as:

- AES-128, AES-192, and AES-256.
- ECB, CBC, CFB1, CFB8, CFB128, OFB, and CTR.
- GCM and CCM authenticated encryption.
- XTS, OCB where enabled, and RFC 3394-style wrapping.
- TLS CBC cipher suites combined with HMAC-SHA1 or HMAC-SHA256 where enabled.

An `EVP_CIPHER` describes block size, key length, IV length, flags, and callbacks. An `EVP_CIPHER_CTX` carries the selected cipher's mutable state. The standard lifecycle is initialization, one or more updates, finalization, and context release. `EVP_CIPHER_CTX_ctrl` handles mode-specific operations such as AEAD IV lengths, tags, TLS additional data, and pipeline buffers.

The EVP layer also connects AES to password-based encryption, public-key envelopes, digest contexts, `EVP_PKEY`, ENGINE selection, and algorithm lookup through object names. This is why the AES module includes declarations for RSA, DSA, DH, EC, BIO, ASN.1, and ENGINE types even when AES itself does not implement those algorithms.

### ASN.1 Types and Templates

The `asn1.h` and `asn1t.h` declarations define the serialization machinery used by algorithm identifiers, cipher parameters, certificates, and encrypted containers.

- `ASN1_STRING` and its aliases represent encoded primitive values such as octet strings, integers, bit strings, object identifiers, and time values.
- `ASN1_ENCODING` preserves a received DER encoding when signature-sensitive round-tripping is required.
- `ASN1_TEMPLATE`, `ASN1_ITEM`, `ASN1_AUX`, and `ASN1_ADB` describe primitive types, sequences, choices, callbacks, optional fields, tagging, and `ANY DEFINED BY` dispatch.
- `ASN1_TLC` caches tag and length information while decoding.
- The `d2i_*` and `i2d_*` conventions decode from and encode to DER buffers, while BIO variants stream through OpenSSL I/O objects.

The template macros are compile-time declarations, not a separate runtime schema language. A sequence definition expands into an `ASN1_ITEM` containing field templates, offsets, tags, and structure metadata. This allows the same generic encoder and decoder to serve CMS, PKCS7, PKCS12, EC parameters, and cipher parameter structures.

### BIO, Buffer, and Hash-Table Services

The `bio.h` declarations define the I/O abstraction used by encoding, streaming encryption, configuration loading, and error printing. BIOs can represent memory, files, sockets, datagrams, filters, cipher streams, ASN.1 streams, and compression filters. Retry flags distinguish ordinary read or write availability from special conditions such as a nonblocking connect.

`BUF_MEM` from `buffer.h` is the growable byte buffer used by memory BIOs and other serializers. The secure-buffer flag identifies buffers that require sensitive-data handling.

`OPENSSL_LHASH`, `OPENSSL_LH_NODE`, and their typed wrappers from `lhash.h` support dynamic lookup tables. They underpin configuration values, object-name registrations, and internal registries. The typed macros preserve callback signatures while delegating storage and hashing to the generic implementation.

### Initialization, Configuration, and Engines

The `crypto.h`, `conf.h`, and `engine.h` declarations control how the module is brought up and how implementations are selected.

- `OPENSSL_init_crypto` enables cipher and digest registration, configuration loading, asynchronous support, and built-in engines.
- `CRYPTO_THREAD_*` provides portable locks, thread-local storage, one-time initialization, and atomic operations.
- OpenSSL allocation functions include ordinary, cleared, and secure-memory variants; `OPENSSL_cleanse` is available for explicit buffer cleansing.
- `NCONF_*` and `CONF_*` load values from files or BIOs and invoke registered configuration modules.
- ENGINE APIs can register cipher, digest, public-key, and random-number implementations, including hardware-backed alternatives.

Configuration and ENGINE behavior is build- and deployment-dependent. A caller should not assume that an ENGINE exists or that a configured ENGINE supports every AES mode. Always check return values and use the error queue for diagnostics.

### Error Handling and Randomness

`err.h` defines the per-thread error queue, packed library/function/reason codes, error-string lookup, and BIO or file output. AES callers should inspect errors after failed key setup, cipher initialization, ASN.1 conversion, ENGINE selection, or AEAD finalization. A failed authentication finalization must be treated as an authentication failure, not merely as a recoverable formatting error.

`rand.h` exposes `RAND_bytes`, `RAND_priv_bytes`, entropy polling, and the legacy `RAND_METHOD` interface. Random IVs, nonces, salts, wrapping values, and private keys must come from an appropriately initialized cryptographic random source. The module does not infer nonce uniqueness or enforce application-level IV policies.

### Protocol and Container Structures

The supplied structures connect AES to higher-level formats:

- `CMS_ContentInfo` and related recipient, signer, receipt, and certificate structures support CMS authenticated and encrypted content.
- `PKCS7`, `PKCS7_ENC_CONTENT`, recipient information, signer information, and envelope structures support legacy PKCS7 and S/MIME workflows.
- `PKCS12`, `PKCS12_SAFEBAG`, and MAC structures support password-protected key and certificate bundles.
- OCSP, X.509, EC, DSA, RSA, and related structures provide certificate, signature, key-agreement, and validation metadata consumed by those containers.

These formats use ASN.1 for structure and EVP for algorithm selection. AES supplies the content-encryption primitive, while certificate lookup, recipient key transport, signatures, MACs, and policy validation are implemented by neighboring OpenSSL subsystems.

## Data and Control Flow

```mermaid
sequenceDiagram
    participant Caller as "Application"
    participant EVP as "EVP layer"
    participant Mode as "AES mode"
    participant BIO as "BIO or memory"
    participant Err as "Error queue"

    Caller->>EVP: Select AES cipher
    Caller->>EVP: Initialize context with key and IV
    EVP->>Mode: Expand key and initialize mode state
    Caller->>EVP: Encrypt or decrypt update
    EVP->>BIO: Read input or write output
    EVP->>Mode: Process blocks and authenticate if required
    Caller->>EVP: Finalize operation
    Mode-->>EVP: Return status or authentication result
    EVP-->>Caller: Output and status
    EVP-->>Err: Record failure details when needed
```

For direct use, the caller performs the equivalent steps manually: validate the key size, call `AES_set_encrypt_key` or `AES_set_decrypt_key`, initialize the IV and mode counters, process data, and securely discard the schedule and mutable mode state. Direct mode APIs that update `ivec` or `num` require the caller to preserve those values across fragmented calls.

## Security and Correctness Considerations

### Key and IV Ownership

Key schedules contain derived key material and should be treated as secret. Do not serialize or log `AES_KEY`, `EVP_CIPHER_CTX`, GCM, CCM, OCB, or XTS contexts. Use secure allocation or explicit cleansing where the surrounding API allows it.

CBC, CFB, OFB, IGE, and CTR do not authenticate plaintext. Use an authenticated mode such as GCM or CCM, or pair encryption with a separately verified MAC according to the protocol's specification. Never reuse a nonce with the same key in GCM or CCM. XTS is intended for storage-sector style encryption and does not provide general message authentication.

### Buffer and Length Rules

AES operates on 16-byte blocks, but modes differ in their length requirements. ECB and ordinary CBC generally require complete blocks unless EVP padding is enabled. CFB, OFB, CTR, GCM, and CCM can process arbitrary lengths. Key wrapping has its own minimum and alignment constraints. Callers must allocate output for the selected mode and account for EVP padding or authentication tags.

### Error and Authentication Handling

Treat all failure returns as meaningful. In particular, a decrypt operation that fails AEAD tag verification must not release or consume the resulting plaintext as trusted data. Clear or discard output buffers after authentication failure when the application may otherwise expose them.

### Compatibility Guards

The public surface contains deprecated compatibility aliases and feature guards. Code should prefer the current 1.1.1 APIs and compile conditionally when optional algorithms, CMS, OCSP, ENGINE support, standard I/O, sockets, or OCB are disabled. Structure layouts marked as public for compatibility should not be modified by application code unless the API explicitly provides a setter.

## Representative API Lifecycles

### EVP AES Encryption

```c
EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
const EVP_CIPHER *cipher = EVP_aes_256_gcm();
int out_len = 0;
int final_len = 0;

EVP_EncryptInit_ex(ctx, cipher, NULL, NULL, NULL);
EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, iv_len, NULL);
EVP_EncryptInit_ex(ctx, NULL, NULL, key, iv);
EVP_EncryptUpdate(ctx, out, &out_len, input, input_len);
EVP_EncryptFinal_ex(ctx, out + out_len, &final_len);
EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, tag_len, tag);
EVP_CIPHER_CTX_free(ctx);
```

The example shows the control flow only. Production code must validate every return value, use a unique nonce, provide any required AAD, size buffers correctly, and define cleanup behavior for partial initialization or failure.

### Direct AES Block Setup

```c
AES_KEY schedule;
int result = AES_set_encrypt_key(key, 256, &schedule);
if (result == 0) {
    AES_encrypt(input_block, output_block, &schedule);
}
OPENSSL_cleanse(&schedule, sizeof(schedule));
```

Direct block operations do not provide padding, nonce management, authentication, or message framing. Those responsibilities remain with the caller or with the EVP and mode layers.

## Source Surface

The core declarations used by this module are located under `openssl-1.1.1f/include/openssl/`, including `aes.h`, `modes.h`, `evp.h`, `asn1.h`, `asn1t.h`, `bio.h`, `buffer.h`, `crypto.h`, `conf.h`, `engine.h`, `err.h`, and the CMS, PKCS7, PKCS12, OCSP, and key-type headers listed in the module input. The implementation and build configuration determine which declarations are linked and which optional branches are compiled.

## Summary

The Openssl 1.1.1F Aes module is a layered cryptographic boundary:

1. AES key schedules and block primitives provide the fundamental 16-byte operation.
2. Shared mode helpers turn that operation into streaming, counter, feedback, wrapping, and authenticated modes.
3. EVP exposes a stable algorithm-neutral lifecycle and integrates AES with digests, keys, BIOs, and ENGINEs.
4. ASN.1 templates and container protocols serialize cipher parameters, keys, certificates, signatures, and encrypted content.
5. Crypto memory, randomness, configuration, threading, and error services provide the operational controls required for safe use.

For new application code, use the EVP interface with an authenticated AES mode whenever possible, validate all status returns, enforce nonce and key lifecycle rules, and keep low-level structures behind a narrow compatibility boundary.