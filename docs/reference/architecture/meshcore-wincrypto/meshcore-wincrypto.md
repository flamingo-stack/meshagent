# Meshcore Wincrypto

Meshcore Wincrypto provides the Windows cryptographic backend used by MeshAgent for persistent key management, certificate lifecycle operations, hashing, random-number generation, PKCS#7 signing, and PKCS#7 decryption. The module has two related implementations:

- `meshcore/wincrypto.cpp` supplies a per-context CNG implementation for TLS-enabled Windows builds.
- `meshcore/wincrypto-dualmode.cpp` supplies a dual-mode implementation that selects Windows CNG on 64-bit builds and legacy Windows CAPI on 32-bit builds.

Both implementations are compiled only for Windows when CAPI support is enabled. The dual-mode source also supports builds where TLS integration is not excluded.

## Purpose and Scope

Meshcore Wincrypto gives higher-level MeshAgent code a stable native interface while hiding the differences between Windows Cryptography API: Next Generation (CNG), legacy Cryptographic Application Programming Interface (CAPI), certificate stores, and Cryptographic Message Syntax (CMS) or PKCS#7 messages.

Its responsibilities are to:

- Open or create a persistent RSA identity and its self-signed root certificate.
- Store certificate and provider metadata in the Windows certificate store and MeshAgent registry location.
- Hash data with MD5, SHA-256, or SHA-384 where the selected implementation exposes those algorithms.
- Generate cryptographically secure random bytes.
- Sign data into a PKCS#7 signed message.
- Decrypt PKCS#7 content using the identity's private key.
- Export the active X.509 certificate and create password-protected PFX material for derived certificates.

The module does not define a network protocol or a standalone service. It is a platform adapter consumed by Windows-facing MeshAgent functionality.

## Architecture Overview

```mermaid
flowchart LR
    Caller["MeshAgent Caller"] --> API["Wincrypto API"]
    API --> Context["Crypto Context"]
    Context --> Provider["Windows CNG Provider"]
    Context --> Store["Windows MY Certificate Store"]
    Provider --> Key["Persistent RSA Private Key"]
    Store --> Cert["X.509 Certificate"]
    API --> Hash["Hash and Random Operations"]
    API --> CMS["PKCS#7 Sign and Decrypt"]
    Cert --> CMS
    Key --> CMS
    Registry["MeshAgent Registry Metadata"] --> Context
```

The common flow is:

1. A caller invokes `wincrypto_open` with a subject or, in the dual-mode API, a request to open or recreate the default identity.
2. The implementation selects a provider and opens the Windows `MY` certificate store.
3. It searches for a certificate by X.500 subject and verifies that a usable private key is attached.
4. If the identity is missing or invalid, it creates an RSA key, builds a self-signed certificate, and adds the certificate to the store.
5. Signing and decryption use the certificate context and the associated private key.
6. `wincrypto_close` releases certificate, provider, store, and context resources.

## Implementation Variants

The detailed implementation documents below are generated alongside this overview.

### Context-Based CNG Implementation

The [Wincrypto Context Implementation](meshcore-wincrypto/wincrypto_context/wincrypto_context.md) documents `meshcore/wincrypto.cpp`. It defines `meshagent.meshcore.wincrypto::wincrypto_data` and stores provider, certificate-store, and certificate-context handles in an allocated object represented externally as `wincrypto_object`.

This variant is designed for multiple independent crypto contexts. The caller passes the context to operations such as `wincrypto_isopen`, `wincrypto_sign`, `wincrypto_decrypt`, `wincrypto_getcert`, and `wincrypto_mkCert`.

### Dual-Mode Implementation

The [Wincrypto Dual-Mode Implementation](meshcore-wincrypto/wincrypto_dualmode/wincrypto_dualmode.md) documents `meshcore/wincrypto-dualmode.cpp`. It defines `meshagent.meshcore.wincrypto-dualmode::wincrypto_stream` and uses process-global provider, certificate-store, and certificate-context handles.

On 64-bit Windows it uses CNG and prefers the Microsoft Platform Crypto Provider before the Microsoft software key-storage provider. On 32-bit Windows it uses CAPI, attempts the configured Intel provider first, and falls back to RSA AES providers. This preserves compatibility with older Windows environments while allowing newer builds to use TPM-backed providers where available.

## Cryptographic Lifecycle

```mermaid
flowchart TD
    Start["Open Requested"] --> Provider["Select CNG or CAPI Provider"]
    Provider --> Store["Open MY Certificate Store"]
    Store --> Find["Find Certificate by Subject"]
    Find --> Valid{"Private Key Usable?"}
    Valid -->|"Yes"| Ready["Context Ready"]
    Valid -->|"No"| Replace["Delete Existing Certificate"]
    Replace --> Generate["Generate RSA Key Pair"]
    Generate --> SelfSign["Create Self-Signed Root Certificate"]
    SelfSign --> Persist["Persist Certificate and Metadata"]
    Persist --> Ready
    Ready --> Operate["Hash, Sign, Decrypt, or Export"]
    Operate --> Close["Release Native Handles"]
```

## Key Management and Certificate Policy

The implementations use RSA keys with a preferred length of 3072 bits and a fallback to 2048 bits when the selected provider cannot create a 3072-bit key. The root certificate is self-signed with SHA-384 and is valid from one year before the current time through thirty years after the current time.

The root certificate is marked as a certificate authority and includes key-usage flags for certificate signing and CRL signing. Derived certificates created by `wincrypto_mkCert` can receive enhanced key usages for:

- TLS server authentication.
- TLS client authentication.
- Intel AMT remote console, remote agent, and local console roles.

Derived private keys are placed in a temporary `MeshDummy` key container, associated with the generated certificate, and exported as a PFX blob when the operation succeeds.

## Persistence and Security Boundaries

The registry path is `Software\\Open Source\\MeshAgent2`. Windows service builds use `HKEY_LOCAL_MACHINE`; console builds use `HKEY_CURRENT_USER`. The selected provider name is stored under the `KeyStore` value.

The certificate store scope differs by implementation and build mode. Console builds generally use the current-user `MY` store. Service builds can use the machine key set and local-machine store in the dual-mode implementation. Key creation requests use silent-operation flags, so provider or policy restrictions can cause creation to fail rather than prompting interactively.

Private key handles are not returned as part of the public API. Callers receive certificate bytes, signatures, decrypted content, or exported PFX data. Buffers returned through output pointers are allocated by the implementation and must be released according to the owning MeshAgent API contract.

## Data and Error Handling

Most operations use a zero return value to indicate failure or unavailable context and return a positive byte count on success. Certificate and signature functions return encoded byte lengths. `wincrypto_getcert` returns a direct pointer into the certificate context, so the returned certificate bytes remain valid only while the context remains open.

Native resources are released on normal close paths and on most construction failures. The streaming PKCS#7 decrypt path allocates an output buffer sized to the encoded input and appends decoded chunks through `wincrypto_stream`. If decoding fails, that temporary buffer is freed and no decoded payload is returned.

## Component Inventory

| Component | Source | Responsibility |
| --- | --- | --- |
| `meshagent.meshcore.wincrypto::wincrypto_data` | `meshcore/wincrypto.cpp` | Holds the CNG provider handle, certificate-store handle, and certificate context for one crypto object. |
| `meshagent.meshcore.wincrypto::wincrypto_stream` | `meshcore/wincrypto.cpp` | Accumulates streamed PKCS#7 plaintext during decryption. |
| `meshagent.meshcore.wincrypto-dualmode::wincrypto_stream` | `meshcore/wincrypto-dualmode.cpp` | Accumulates streamed PKCS#7 plaintext for the global dual-mode implementation. |

## Operational Considerations

- Initialize a context before calling operations that require a certificate or private key.
- Keep the context alive while using the pointer returned by `wincrypto_getcert`.
- Treat PFX output and PKCS#7 signatures as sensitive binary data.
- Expect provider selection and key creation to vary by Windows architecture, service mode, account permissions, and TPM availability.
- Do not assume that a certificate found by subject is usable until its private key can be acquired.
- Use the matching implementation's ownership model: context-based callers must close the returned object, while dual-mode callers must close the global native state.

## Source Boundaries

The documented behavior is derived from the two supplied source files. The module tree identifies related cryptographic infrastructure such as `microstack-crypto`, but no additional source link was supplied for that module, so this document does not assert undocumented call relationships or link to unverified files.
