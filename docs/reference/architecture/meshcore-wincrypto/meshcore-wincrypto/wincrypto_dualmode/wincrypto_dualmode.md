# Wincrypto Dual-Mode Implementation

The Wincrypto Dual-Mode Implementation is the compatibility-oriented implementation in `meshcore/wincrypto-dualmode.cpp`. It exposes process-global crypto state and selects the Windows cryptographic API according to architecture.

## Core Component

`meshagent.meshcore.wincrypto-dualmode::wincrypto_stream` is the streaming output accumulator used while decrypting PKCS#7 content. It stores a byte buffer, its capacity, and the current write position. The callback rejects an output chunk when it would exceed the allocated capacity.

The source also maintains global provider, certificate-store, and certificate-context handles. These globals are managed by `wincrypto_open`, `wincrypto_isopen`, and `wincrypto_close`.

## Architecture Selection

```mermaid
flowchart LR
    Build["Windows Build"] --> Bitness{"Target Architecture"}
    Bitness -->|"64-bit"| CNG["Windows CNG"]
    Bitness -->|"32-bit"| CAPI["Windows CAPI"]
    CNG --> Provider["Platform Crypto Provider, then Software Provider"]
    CAPI --> Legacy["Intel Provider, then RSA AES Provider"]
    Provider --> Store["Certificate Store and RSA Identity"]
    Legacy --> Store
```

On 64-bit builds, the module opens CNG and prefers `Microsoft Platform Crypto Provider`, followed by `MS_KEY_STORAGE_PROVIDER`. It creates a persisted RSA key with a preferred length of 3072 bits and falls back to 2048 bits.

On 32-bit builds, it uses CAPI and attempts the configured Intel provider before RSA AES providers. It opens or creates the `MeshAgentContainer` key container and uses `CryptAcquireContext`, `CryptGenKey`, and `CryptReleaseContext` for lifecycle management. The implementation retains compatibility with Windows XP-era CAPI environments.

## Identity Lifecycle

`wincrypto_open(int newcert)` closes any previous global state, selects the provider, encodes the fixed MeshAgent subject, and opens the current-user or local-machine `MY` store depending on console or service build flags. It searches for the subject certificate and checks that its private key can be acquired.

If an existing certificate is usable and replacement was not requested, the function reuses it. Otherwise it deletes the old certificate, generates an RSA key pair, and creates a self-signed SHA-384 certificate. The root certificate is valid for a thirty-year period with a one-year backdate and carries CA key-usage and basic-constraints extensions.

The selected provider is persisted under `Software\\Open Source\\MeshAgent2` with the value name `KeyStore`. Service builds use the machine registry hive and machine key set; console builds use the current-user hive and key set.

## Public Operations

### Randomness and Hashing

`wincrypto_random` uses CNG's random provider on 64-bit builds and `CryptGenRandom` through the active CAPI provider on 32-bit builds. The hash wrappers provide MD5, SHA-256, and SHA-384. The 64-bit hash implementation delegates to a CNG algorithm-provider helper, while the 32-bit implementation uses `CryptCreateHash`, `CryptHashData`, and `CryptGetHashParam`.

### Signing and Decryption

`wincrypto_sign` creates a CMS signed message with the active certificate and SHA-384 RSA signing. The 64-bit path acquires the certificate's CNG private key and the 32-bit path uses the active CAPI provider. The returned buffer contains the encoded PKCS#7 message.

`wincrypto_decrypt` uses `CryptMsgOpenToDecode` and `CryptMsgControl` with the active certificate private key. Plaintext is emitted through the `wincrypto_stream` callback and returned as a newly allocated buffer on success.

### Certificate Export and Derived Certificates

`wincrypto_getcert` returns the active encoded X.509 certificate without copying it. `wincrypto_mkCert` creates a temporary exportable RSA key, constructs a certificate signed by the MeshAgent root, associates the key with the certificate, and exports a password-protected PFX package.

The derived certificate can be configured for TLS server or client usage. Client usage also includes Intel AMT console, agent, and setup object identifiers. Certificate construction uses SHA-384 and produces long-lived validity dates consistent with the root-certificate workflow.

## Resource Management

`wincrypto_isopen` reports whether provider, certificate-store, and certificate-context globals are all populated. `wincrypto_close` frees the certificate context, releases the CNG or CAPI provider handle according to architecture, and closes the certificate store.

Callers must not retain the pointer returned by `wincrypto_getcert` after `wincrypto_close`. Signature, decryption, and PFX buffers are allocated during the operation and must be released by the caller using the module's surrounding ownership convention.

## Compatibility Notes

- The source is excluded when `_NOCAPI`, non-Windows compilation, or the relevant TLS exclusion is active.
- Provider availability and permissions affect whether persisted keys can be created silently.
- CNG can use TPM-backed storage through the platform provider; CAPI relies on the selected legacy provider.
- The source contains separate architecture-specific handle types and cleanup paths, so changes to provider acquisition must be mirrored in signing, decryption, and close logic.
