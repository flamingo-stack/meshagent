# Openssl Main Engine

## Purpose

The Openssl Main Engine module is the engine-facing portion of the OpenSSL compatibility surface embedded in MeshAgent. It defines the public data structures and interfaces needed to discover, configure, initialize, register, and use cryptographic engines, while also exposing the supporting cryptographic types used by those interfaces.

The module contains 712 indexed core components. The supplied component set is concentrated in OpenSSL public headers under `openssl/include/openssl/`, including engine dispatch, EVP integration, error reporting, object and hash-table registries, cryptographic modes, certificate and message formats, random-number generation, and legacy algorithm contexts.

The ENGINE API is marked deprecated in OpenSSL 3.0. It remains relevant when compatibility with legacy providers, hardware accelerators, external key stores, or dynamically loaded engine libraries is required. New integrations should prefer provider-based EVP APIs where the surrounding application permits that migration.

## Architecture Overview

The module is a header-level contract rather than a standalone request-serving service. Applications normally enter through EVP or protocol-format APIs, which select algorithms and keys. When legacy engine support is enabled, those operations can be routed through an `ENGINE` implementation. Errors are recorded in the thread-local OpenSSL error state and can be rendered through BIO or standard I/O interfaces.

```mermaid
flowchart LR
    App["MeshAgent Application"] --> EVP["EVP Operation Layer"]
    App --> Formats["PKCS, OCSP, ESS, and X509 Formats"]
    EVP --> Registry["ENGINE Registry"]
    Registry --> Engine["ENGINE Implementation"]
    Engine --> Algorithms["RSA, Cipher, Digest, RAND, and PKEY Methods"]
    Algorithms --> Modes["CBC, GCM, CCM, OCB, XTS, and Wrap Modes"]
    Formats --> EVP
    Registry --> Errors["OpenSSL Error State"]
    EVP --> Errors
    Engine --> Errors
    Errors --> BIO["BIO or Error String Output"]
```

## Module Boundaries

The module is organized around the following responsibilities:

- **Engine lifecycle and dispatch**: engine identifiers, names, method callbacks, control commands, registration tables, functional references, and dynamic loading contracts.
- **EVP compatibility**: cipher, digest, public-key, key-management, signature, key-exchange, random, and MAC abstractions that can select an engine or provider-backed implementation.
- **Error and registry infrastructure**: structured error codes, error stacks, string lookup, object-name aliases, and type-safe hash-table wrappers.
- **Protocol and container formats**: ESS signing-certificate attributes, OCSP requests and responses, PKCS7 content, and PKCS12 bags, encryption, MAC, and parsing helpers.
- **Algorithm and mode support**: legacy digest and cipher contexts plus reusable block-cipher mode primitives.
- **Modern cryptographic interfaces exposed beside legacy APIs**: HPKE and provider-oriented EVP operations appear in the same public surface, even though the ENGINE API itself is deprecated.

## Engine Lifecycle

### Engine Discovery And Construction

An engine can be discovered by identifier with `ENGINE_by_id`, iterated with `ENGINE_get_first`, `ENGINE_get_next`, and related functions, or constructed with `ENGINE_new`. The caller then assigns an identifier, human-readable name, algorithm methods, callback functions, flags, and command definitions.

The `ENGINE_CMD_DEFN` and `ENGINE_CMD_DEFN_st` components describe engine-specific control commands. Each command has a number, name, description, and input flags. Numeric, string, no-input, and internal command categories allow callers and configuration systems to determine whether a command can safely be executed through the string-based control interface.

```mermaid
sequenceDiagram
    participant App as Application
    participant Registry as Engine Registry
    participant Engine as Engine Instance
    participant Error as Error State

    App->>Registry: Find engine by identifier
    Registry-->>App: Structural engine reference
    App->>Engine: Configure commands and methods
    App->>Engine: Initialize functional reference
    alt Initialization succeeds
        Engine-->>App: Operational engine
        App->>Engine: Execute EVP or engine operation
        Engine-->>App: Result or method output
    else Initialization fails
        Engine->>Error: Record initialization failure
        Error-->>App: Error code and diagnostics
    end
    App->>Engine: Finish functional reference
```

### Functional And Structural References

The API distinguishes between:

- **Structural references**, which permit access to an engine structure and support registry operations.
- **Functional references**, which represent an initialized engine ready to perform operations.

`ENGINE_init` obtains or increments a functional reference. `ENGINE_finish` releases it and also releases the associated structural reference. `ENGINE_free` manages a structural reference. Hardware availability, external key stores, and engine initialization callbacks can cause functional initialization to fail, so callers must check return values before using an engine.

### Method Registration And Defaults

The engine method flags identify supported categories such as RSA, DSA, DH, EC, RAND, ciphers, digests, public-key methods, and ASN.1 public-key methods. Registration can be selective or complete:

- `ENGINE_register_RSA`, `ENGINE_register_ciphers`, and related functions register one category.
- `ENGINE_register_complete` registers all supported categories.
- `ENGINE_set_default_RSA`, `ENGINE_set_default_ciphers`, and related functions select defaults for individual categories.
- `ENGINE_set_default` applies a bitwise combination of method flags.

The `ENGINE_TABLE_FLAG_NOINIT` option prevents registry lookup from initializing engines that are not already functional. This is useful when discovery must not activate hardware or load external state.

### Control Commands

`ENGINE_ctrl` accepts a numeric command and optional integer, pointer, or function parameters. `ENGINE_ctrl_cmd` uses a command name, while `ENGINE_ctrl_cmd_string` converts configuration-style string arguments into the input expected by the command.

An engine can delegate standard command discovery to the framework by installing an ordered, null-terminated `ENGINE_CMD_DEFN` array. Engines that need complete control over command processing can set `ENGINE_FLAGS_MANUAL_CMD_CTRL` and implement their own control behavior.

## Dynamic Engine Loading

The dynamic loading contract uses `dynamic_MEM_fns`, `st_dynamic_MEM_fns`, `dynamic_fns`, and `st_dynamic_fns`. These structures pass memory-management callbacks and shared static-state information from the loader to a dynamically loaded engine.

The contract defines a compatibility version and oldest supported version. A dynamically loaded library normally exports:

- `v_check`, which validates the loader version and returns the newest supported version.
- `bind_engine`, which populates the supplied engine structure with identifiers, methods, callbacks, and commands.

The `IMPLEMENT_DYNAMIC_CHECK_FN` and `IMPLEMENT_DYNAMIC_BIND_FN` macros provide standard implementations. Binding must not alter engine reference counts. If binding fails, the loader restores the prior engine state and unloads the shared library, so an implementation must release any private resources it allocated before returning failure.

```mermaid
flowchart TD
    Loader["Dynamic Engine Loader"] --> Version["Version Check"]
    Version --> Decision{{"Compatible?"}}
    Decision -->|"No"| Reject["Reject Library"]
    Decision -->|"Yes"| Memory["Pass Memory Callbacks"]
    Memory --> Bind["Call bind_engine"]
    Bind --> Configure["Populate ENGINE Structure"]
    Configure --> Ready["Register or Initialize Engine"]
    Bind -->|"Failure"| Rollback["Restore State and Unload"]
```

## EVP Integration

The EVP header components form the primary algorithm-neutral interface around the engine layer. They cover:

- `EVP_CIPHER_INFO` and `EVP_CTRL_TLS1_1_MULTIBLOCK_PARAM` for cipher metadata and pipelined TLS operations.
- Legacy key structures represented by `dh_st`, `dsa_st`, `ec_key_st`, and `rsa_st`.
- Cipher and digest lookup, fetch, aliases, context lifecycle, parameter access, and streaming operations.
- Public-key signing, verification, encryption, decryption, derivation, key generation, encapsulation, and decapsulation.
- Provider-oriented fetch and parameter APIs that coexist with deprecated ENGINE arguments.

Several compatibility entry points accept an `ENGINE *`, including digest initialization, cipher initialization, public-key context construction, raw-key construction, and legacy key assignment. These parameters allow an engine to supply an implementation or key operation while the EVP layer retains ownership of the high-level operation lifecycle.

The EVP operation flow is generally:

1. Create an EVP context or key object.
2. Select an algorithm by name, identifier, or engine method.
3. Configure parameters such as padding, digest, key length, IV, or property query.
4. Initialize the operation.
5. Process input and finalize it.
6. Inspect the return value and drain the error queue on failure.
7. Release the context, key, and any functional engine reference.

## Error Handling And Diagnostics

The `ERR_STRING_DATA` and `ERR_string_data_st` components map packed error codes to human-readable strings. The `err_state_st` component models the bounded error stack used by legacy error-state accessors, including error flags, packed codes, auxiliary data, source locations, and stack positions.

Error codes encode a library and reason. The module defines an engine library identifier, `ERR_LIB_ENGINE`, and the common reason marker `ERR_R_ENGINE_LIB`. Helpers such as `ERR_GET_LIB`, `ERR_GET_RFLAGS`, `ERR_GET_REASON`, and `ERR_FATAL_ERROR` decode packed values.

Preferred error handling records context with `ERR_new`, `ERR_set_debug`, and `ERR_set_error` or `ERR_raise_data`. Callers can then retrieve, peek, clear, mark, and restore errors with the `ERR_get_*`, `ERR_peek_*`, `ERR_clear_error`, and mark-management functions. Diagnostics can be emitted through `ERR_print_errors`, `ERR_print_errors_fp`, or a callback.

```mermaid
flowchart LR
    Failure["Operation Failure"] --> Raise["Raise Library and Reason"]
    Raise --> State["Thread Error State"]
    State --> Inspect["Get or Peek Error"]
    Inspect --> Decode["Decode Library and Reason"]
    Decode --> Render["Render String, BIO, File, or Callback"]
```

## Supporting Registries

### Object Names

`OBJ_NAME` and `obj_name_st` represent named algorithm registrations and aliases. The object-name registry supports initialization, insertion, lookup, removal, cleanup, and sorted iteration for digest, cipher, public-key, compression, MAC, and KDF method namespaces.

This registry connects textual names and aliases to implementation data. EVP convenience functions such as cipher and digest alias macros rely on this mechanism for legacy algorithm lookup.

### LHASH

`OPENSSL_LHASH`, `OPENSSL_LH_NODE`, `lhash_st`, and `lhash_node_st` define the dynamic hash-table foundation used by several registries, including error-string data. The API supports insertion, deletion, retrieval, iteration, load-factor control, item counting, and statistics output.

The type-safe wrapper macros generate compile-time-friendly adapters for hash and comparison callbacks. This avoids exposing the underlying generic `void *` interface to each typed consumer while preserving the common hash-table implementation.

## Protocol And Container Structures

### ESS Signing-Certificate Attributes

The ESS components model signing-certificate and signing-certificate-v2 attributes. `ESS_CERT_ID`, `ESS_CERT_ID_V2`, `ESS_ISSUER_SERIAL`, `ESS_SIGNING_CERT`, and `ESS_SIGNING_CERT_V2` support ASN.1 allocation, encoding, duplication, and certificate-chain validation. The initialization helpers build signing-certificate attributes from a signing certificate and optional chain, while the checking helper validates those attributes against a supplied chain.

### OCSP

The OCSP components model certificate-status requests and responses. They cover certificate identifiers, one-request entries, request metadata, signatures, response data, basic responses, single responses, revoked information, CRL identifiers, and service locations.

The public operations support creating certificate identifiers, adding requests and nonces, sending requests over BIO-backed HTTP, parsing responses, finding certificate status, checking validity windows, verifying signatures, and encoding or decoding ASN.1 objects. Status values distinguish good, revoked, and unknown certificates, while response status values describe transport and responder outcomes.

### PKCS7

The PKCS7 structures represent signed, enveloped, encrypted, digested, and signed-and-enveloped content. `PKCS7_SIGNER_INFO` and `PKCS7_RECIP_INFO` hold signer and recipient material; `PKCS7_ENC_CONTENT` carries encrypted content metadata; and `PKCS7` selects the content union by ASN.1 object type.

The API supports detached signatures, signer and recipient management, certificate and CRL attachment, BIO streaming, signing, verification, encryption, decryption, S/MIME serialization, and signed-attribute handling.

### PKCS12

The PKCS12 components model safe bags, authenticated safe content, MAC data, certificates, CRLs, private keys, and secrets. They provide bag creation and extraction, password-based encryption and decryption, PKCS12 key derivation, MAC generation and verification, friendly-name attributes, ASN.1 serialization, parsing, and password replacement.

PKCS12 operations rely on EVP ciphers and digests, ASN.1 structures, X509 objects, and PKCS7 containers. Password and salt handling must be treated as sensitive data, and callers must release returned keys, certificates, stacks, and container objects according to the ownership rules of each API.

## Algorithm Contexts And Modes

The module also exposes compatibility structures for legacy algorithms. These structures are primarily low-level contexts and are commonly consumed through EVP rather than directly:

- **Digest contexts**: MD2, MD4, MD5, MDC2, RIPEMD160, SHA-1, SHA-2, and SHA-5xx state structures.
- **Block and stream ciphers**: IDEA, RC2, RC4, RC5, SEED, and related key schedules.
- **RSA**: PSS parameter structures, padding controls, legacy RSA methods, and engine association.
- **Random generation**: the deprecated `rand_meth_st` method table alongside modern EVP RAND contexts.
- **Reusable modes**: CBC, CTR, OFB, CFB, CTS, GCM, CCM, XTS, OCB, and AES key-wrap helpers.

The modes interface separates mode processing from the block function supplied by an algorithm implementation. For authenticated encryption, GCM, CCM, and OCB contexts expose explicit nonce or IV setup, associated-data processing, encryption or decryption, tag generation, and tag verification.

## HPKE Support

The HPKE components define `OSSL_HPKE_SUITE`, `OSSL_HPKE_CTX`, and `ossl_hpke_ctx_st` for RFC 9180 hybrid public-key encryption. Suite identifiers combine a key encapsulation method, KDF, and AEAD. Supported constants include P-256, P-384, P-521, X25519, X448, HKDF-SHA-2 variants, AES-GCM, and ChaCha20-Poly1305.

The API supports context creation, key generation, encapsulation, decapsulation, sealing, opening, exporter secrets, authenticated keys, pre-shared keys, sequence numbers, suite parsing, and size calculation. HPKE is exposed through the modern OpenSSL interface and should not be confused with the deprecated ENGINE dispatch model.

## Configuration And Compatibility

Many declarations are conditional on feature macros such as `OPENSSL_NO_ENGINE`, `OPENSSL_NO_DEPRECATED_3_0`, algorithm-specific `OPENSSL_NO_*` switches, and `OPENSSL_NO_STDIO`. The effective API therefore depends on the build configuration.

Important compatibility characteristics include:

- ENGINE declarations disappear when `OPENSSL_NO_ENGINE` is enabled.
- Most direct ENGINE construction, registry, default-selection, and control functions are deprecated in OpenSSL 3.0.
- Legacy algorithm context types and direct algorithm functions are also commonly guarded by `OPENSSL_NO_DEPRECATED_3_0`.
- Provider-based EVP APIs may be available even when a legacy algorithm or ENGINE interface is disabled.
- C and C++ consumers receive `extern "C"` linkage around the public declarations.

## Ownership And Failure Rules

Engine integrations should follow these rules:

1. Treat a structural reference and a functional reference as different resources.
2. Do not call operational methods before successful `ENGINE_init`.
3. Release functional references with `ENGINE_finish` and structural references with `ENGINE_free`.
4. Check every operation that returns a status or pointer.
5. Drain or preserve the error queue before invoking unrelated OpenSSL operations that may overwrite diagnostics.
6. Respect ownership annotations implied by names such as `get0`, `get1`, `set0`, and `set1`.
7. Clean up private allocations when a dynamic `bind_engine` callback fails.
8. Avoid exposing or copying private key material unnecessarily.
9. Prefer EVP and provider interfaces for new code, using ENGINE only where compatibility or external implementations require it.

## Relationship To The Parent OpenSSL Module

Openssl Main Engine is a focused child module of the broader OpenSSL Main module. Its responsibility is the engine and compatibility boundary: it connects algorithm-neutral EVP operations, legacy method tables, dynamic loading, error reporting, and protocol containers. The sibling OpenSSL areas own other public surfaces such as AES, SSL, and X509v3 declarations; this document intentionally describes only the engine-centered component set supplied for this module.

## Core Component Inventory

The supplied core components are grouped by header as follows:

| Header | Main Responsibilities |
| --- | --- |
| `engine.h` | ENGINE lifecycle, registration, controls, callbacks, defaults, and dynamic loading |
| `err.h` | Error codes, error state, error strings, retrieval, and rendering |
| `evp.h` | Algorithm-neutral cipher, digest, key, MAC, RAND, and public-key operations |
| `ess.h` | ESS signing-certificate attributes and validation |
| `hpke.h` | HPKE suites, contexts, encapsulation, and authenticated encryption |
| `lhash.h` | Generic hash tables and type-safe wrappers |
| `modes.h` | Block-cipher modes and authenticated-encryption primitives |
| `objects.h` | Object identifiers, names, aliases, and algorithm lookup |
| `ocsp.h` | OCSP request, response, status, transport, and verification types |
| `pkcs7.h` | Signed, encrypted, enveloped, and S/MIME content |
| `pkcs12.h` | Safe bags, password-based encryption, MACs, and container parsing |
| `rand.h` | Random methods, DRBG access, seeding, and random providers |
| `rsa.h` | RSA parameters, padding, key generation, and legacy RSA methods |
| Legacy algorithm headers | Digest contexts and cipher key schedules for compatibility |

## Summary

Openssl Main Engine provides the compatibility machinery that lets MeshAgent interact with OpenSSL engines and the surrounding cryptographic object model. Its central design is a reference-counted engine registry with explicit method registration, control-command discovery, dynamic loading, and EVP integration. Error-state and registry primitives make those operations diagnosable and extensible, while protocol-format and algorithm headers supply the structures needed by real signing, encryption, certificate, and key-management workflows.
