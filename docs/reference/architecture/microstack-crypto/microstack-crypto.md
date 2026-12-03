# Microstack Crypto

Microstack Crypto is the cryptographic utility layer used by MeshAgent's Microstack components. It provides digest and encoding helpers, random-data generation, file helpers, certificate conversion and inspection, digital signatures, public-key encryption, and platform-specific cryptographic backends.

The module is implemented by `microstack/ILibCrypto.h`. Its public surface is C-oriented and is designed to be consumed by networking, TLS, WebRTC, and agent components without exposing backend-specific details at each call site.

## Purpose and Scope

Microstack Crypto has two related responsibilities:

- **Portable utility operations:** hashing, hexadecimal conversion, random-data generation, and file operations.
- **TLS-backed certificate and public-key operations:** certificate parsing, certificate generation, certificate and key fingerprints, signing, verification, encryption, decryption, and optional TLS-key export.

The exact cryptographic implementation depends on compile-time configuration. TLS-enabled builds use OpenSSL types and APIs. Builds compiled with `MICROSTACK_NOTLS` use either Windows BCrypt or the bundled `microstack/nossl` digest implementation for the hash APIs exposed by this header.

## Architectural Overview

```mermaid
flowchart TD
    Consumers["Microstack and MeshAgent Consumers"] --> Crypto["Microstack Crypto"]
    Crypto --> Digest["Digest and Encoding Utilities"]
    Crypto --> Files["File and Random Utilities"]
    Crypto --> Backend{"TLS Backend Enabled?"}
    Backend -->|"Yes"| OpenSSL["OpenSSL Certificate and Public-Key Operations"]
    Backend -->|"No, Windows"| BCrypt["Windows BCrypt Hash Operations"]
    Backend -->|"No, Non-Windows"| NoTLS["Bundled No-TLS Digest Operations"]
    OpenSSL --> Certs["X.509 and EVP Objects"]
    BCrypt --> Hashes["Streaming Hash Contexts"]
    NoTLS --> Hashes
```

The module is primarily an adapter. Callers use functions such as `util_sha256`, `util_sign`, or `util_from_pem_string`; conditional compilation selects the implementation available in the target build.

## Module Structure

The header exposes two principal data structures:

- `BCRYPT_CTX`, available for Windows no-TLS builds, stores BCrypt algorithm and hash handles plus hash-buffer metadata.
- `util_cert`, available when TLS is enabled, groups an OpenSSL `X509` certificate, its `EVP_PKEY`, and ownership or status flags.

The module also defines digest sizes for callers that allocate output buffers:

| Constant | Size in bytes | Digest |
| --- | ---: | --- |
| `UTIL_MD5_HASHSIZE` | 16 | MD5 |
| `UTIL_SHA1_HASHSIZE` | 20 | SHA-1 |
| `UTIL_SHA256_HASHSIZE` | 32 | SHA-256 |
| `UTIL_SHA384_HASHSIZE` | 48 | SHA-384 |
| `UTIL_SHA512_HASHSIZE` | 64 | SHA-512 |

## Build-Time Backend Selection

### TLS-Enabled Builds

When `MICROSTACK_NOTLS` is not defined, the header includes OpenSSL SSL, MD5, SHA, and error interfaces. The `util_cert` structure and certificate, signature, encryption, and decryption functions are available in this mode.

OpenSSL initialization is explicit through `util_openssl_init` and `util_openssl_uninit`. Code that owns certificate objects must release them with `util_freecert` when they are no longer needed.

### Windows No-TLS Builds

When `MICROSTACK_NOTLS` and `WIN32` are both defined, `BCRYPT_CTX` represents the streaming context for MD5, SHA-1, SHA-256, SHA-384, and SHA-512. The `BCRYPT_INIT`, `BCRYPT_UPDATE`, and `BCRYPT_FINAL` functions are mapped to the corresponding digest-specific macros.

This path uses Windows BCrypt algorithm identifiers and handles, while preserving the common hash-call shape used by callers.

### Non-Windows No-TLS Builds

When `MICROSTACK_NOTLS` is defined on a non-Windows platform, the module includes the bundled MD5, SHA, and SHA-1 headers from `microstack/nossl`. SHA-256, SHA-384, and SHA-512 contexts are mapped to the corresponding bundled context types, and the standard-looking initialization, update, and finalization macros map to the bundled reset, input, and result functions.

## Digest and Encoding Utilities

The one-shot digest functions accept a byte buffer, its length, and caller-provided output storage:

```c
void util_md5(char* data, size_t datalen, char* result);
void util_sha1(char* data, size_t datalen, char* result);
void util_sha256(char* data, size_t datalen, char* result);
void util_sha384(char* data, size_t datalen, char* result);
int util_sha384file(char* filename, char* result);
```

The header also provides hexadecimal conversion helpers:

- `util_tohex` and `util_tohex2` convert binary data to hexadecimal text using caller-provided output storage.
- `util_tohex_lower` produces lowercase hexadecimal text.
- `util_hexToint` converts a hexadecimal string to an integer.
- `util_hexToBuf` decodes hexadecimal text into a binary buffer.

Callers should size output buffers using the documented digest constants and the required textual expansion. Hash functions do not communicate an output-buffer length in their signatures, so buffer ownership and sizing remain the caller's responsibility.

## File and Random Utilities

The file helpers provide basic binary-oriented operations:

| Function | Responsibility |
| --- | --- |
| `util_writefile` | Writes a buffer to a named file. |
| `util_appendfile` | Appends a buffer to a named file. |
| `util_readfile` | Reads a file into allocated or caller-managed output represented by `char**`. |
| `util_deletefile` | Deletes a named file. |

Windows builds additionally expose `util_crc`, `util_MoveFile`, and `util_CopyFile`.

Random-data helpers are available on all configurations:

- `util_random` generates a binary buffer of the requested length.
- `util_randomtext` generates random text of the requested length.

The header does not specify an encoding, character set, or error contract for the random-text output. Consumers should treat the result according to the implementation and avoid assuming that it is suitable as a password or key unless the implementation's entropy and encoding guarantees have been independently established.

## Certificate Model

TLS-enabled builds represent certificates with `util_cert`:

```c
typedef struct util_cert
{
    X509 *x509;
    EVP_PKEY *pkey;
    int flags;
} util_cert;
```

The `CERTIFICATE_TYPES` enumeration identifies the intended certificate role:

- `CERTIFICATE_ROOT`
- `CERTIFICATE_TLS_SERVER`
- `CERTIFICATE_TLS_CLIENT`

`ILibCrypto_Cert_Ownership_Other` is a flag used to describe ownership of certificate-related resources. Because `util_cert` contains OpenSSL pointers, callers should establish ownership before passing objects between subsystems and should use `util_freecert` for cleanup where appropriate.

## Certificate Import and Export Flow

Certificates can be loaded from files or memory and serialized into common formats.

```mermaid
flowchart LR
    Input["Certificate Input"] --> Choice{"Input Format"}
    Choice -->|"PEM File"| PemFile["util_from_pem"]
    Choice -->|"PEM Text"| PemString["util_from_pem_string"]
    Choice -->|"PKCS#12 Bytes"| P12In["util_from_p12"]
    Choice -->|"DER Certificate Bytes"| CerIn["util_from_cer"]
    Choice -->|"PKCS#7 Bytes"| Pkcs7["util_from_pkcs7b_string"]
    PemFile --> Cert["util_cert"]
    PemString --> Cert
    P12In --> Cert
    CerIn --> Cert
    Cert --> P12Out["util_to_p12"]
    Cert --> CerOut["util_to_cer"]
    Cert --> Print["util_printcert or util_printcert_pk"]
```

Supported conversion and loading functions include:

- `util_from_pem` and `util_from_pem_string` load certificates from a file or in-memory PEM data.
- `util_from_p12` imports a password-protected PKCS#12 representation.
- `util_from_cer` imports certificate bytes.
- `util_from_pkcs7b_string` extracts or processes PKCS#7 certificate data into caller-provided output.
- `util_to_p12` and `util_to_cer` serialize a certificate into PKCS#12 or certificate-byte output.
- `util_printcert` and `util_printcert_pk` display certificate and public-key information for diagnostics.

The conversion functions return integer status or length values. Callers should check those values before using output pointers, and should release output allocated by the crypto layer with `util_free` when the API contract indicates ownership transfer.

## Certificate Creation and Fingerprints

`util_mkCertEx` creates a certificate using a root certificate, requested key size, validity duration, subject name, certificate type, and optional initial certificate. The convenience macro `util_mkCert` calls `util_mkCertEx` with `noUsages` set to zero.

```c
int util_mkCertEx(
    struct util_cert* rootcert,
    struct util_cert* cert,
    int bits,
    int days,
    char* name,
    enum CERTIFICATE_TYPES certtype,
    struct util_cert* initialcert,
    int noUsages);
```

Fingerprint functions distinguish between certificate and public-key identity:

- `util_certhash` and `util_certhash2` hash an X.509 certificate.
- `util_keyhash` and `util_keyhash2` hash the public key associated with a certificate.

The `2` variants accept an OpenSSL `X509*` directly, while the other variants accept `util_cert` values.

## Signing, Verification, and Encryption

The cryptographic data flow is divided into signing and confidentiality operations.

```mermaid
sequenceDiagram
    participant Caller
    participant Crypto as Microstack Crypto
    participant Cert as Certificate and Key
    Caller->>Crypto: Load or construct util_cert
    Caller->>Crypto: Sign data or encrypt data
    Crypto->>Cert: Use private or public key material
    Cert-->>Crypto: Signature or ciphertext
    Crypto-->>Caller: Output buffer and status
    Caller->>Crypto: Verify or decrypt output
    Crypto->>Cert: Validate signature or unwrap ciphertext
    Cert-->>Crypto: Plaintext or verification result
    Crypto-->>Caller: Result
```

The public-key operations are:

- `util_sign` signs a byte buffer using a certificate's private key.
- `util_verify` verifies a signature and returns the associated data through an output pointer.
- `util_encrypt` encrypts data using a certificate.
- `util_encrypt2` encrypts data for a stack of certificates.
- `util_decrypt` decrypts data using a `util_cert`.
- `util_rsaencrypt` and `util_rsadecrypt` expose direct RSA encryption and decryption forms.
- `util_rsaverify` verifies an RSA signature against an X.509 certificate.

These APIs use pointer-to-pointer output parameters for several operations. A successful call may transfer ownership of an allocated signature, ciphertext, plaintext, or decoded data buffer to the caller. Consumers must check the return value, track ownership, and use the module's release function when required.

## Optional TLS Key Export

When `_SSL_KEYS_EXPORTABLE` is defined, `util_exportkeys` can export key material from an OpenSSL `SSL*` into a caller-provided buffer. This is a sensitive diagnostic or integration capability and should only be enabled and used under an explicit security policy.

In `_DEBUG` builds, `util_savekeys` is also declared. Debug key persistence should not be enabled in production images because saved key material can compromise encrypted sessions.

## Component Responsibilities

### `BCRYPT_CTX`

`BCRYPT_CTX` stores the state needed by Windows BCrypt hashing. Its fields include the algorithm handle, hash handle, data and hash sizes, hash-object size, and hash-object memory pointer. It is an implementation context rather than a portable certificate abstraction.

### `util_cert`

`util_cert` is the TLS-enabled certificate container. It binds an X.509 object to an EVP public or private key and carries flags used by the surrounding implementation for ownership or lifecycle decisions.

## Integration With the MeshAgent Runtime

Microstack Crypto is a foundational utility module rather than a standalone service. Its interfaces are suitable for use by:

- TLS and web-client code that imports certificates or validates peer identity.
- WebRTC and signaling code that needs certificate-backed identity or secure transport support.
- Agent and script infrastructure that needs digest, random-data, or file helpers.
- Platform-specific code that must use BCrypt, OpenSSL, or the bundled no-TLS digest implementation without changing higher-level call sites.

The module itself does not define network endpoints, event-loop ownership, or a persistent data model. Those concerns remain with the consumers that invoke these functions.

## Typical Operation Flows

### Hashing Data

```mermaid
flowchart TD
    Start["Input Bytes"] --> Select["Select Digest"]
    Select --> Hash["Run One-Shot Hash"]
    Hash --> Binary["Binary Digest"]
    Binary --> Encode["Optional Hex Encoding"]
    Encode --> Result["Digest Result"]
```

1. Select a digest function and determine the required binary output size.
2. Allocate output storage owned by the caller.
3. Pass the input pointer and exact byte length to the digest function.
4. Optionally convert the binary result with a hexadecimal helper.

### Loading and Verifying a Certificate

1. Initialize the OpenSSL integration when required by the application lifecycle.
2. Load certificate material with the format-specific import function.
3. Check the returned status before reading the `util_cert` fields.
4. Use certificate or key hashing when a stable identity representation is required.
5. Verify signatures or perform the required public-key operation.
6. Release the certificate and any output buffers when ownership ends.
7. Uninitialize OpenSSL only after all dependent crypto objects have been released.

## Error Handling and Ownership

The header uses a mixture of `void`, integer status, size, and pointer-returning functions. There is no single error convention for the complete module. Integrators should therefore:

- Check integer return values before consuming output pointers.
- Treat a zero, negative, or otherwise unsuccessful result according to the specific implementation contract.
- Initialize output pointers before calls that may allocate them.
- Distinguish byte lengths from text lengths, especially for hexadecimal and certificate formats.
- Keep certificate and key lifetimes explicit.
- Free module-owned allocations with `util_free` when required, and release certificate objects with `util_freecert`.

## Security Considerations

Microstack Crypto exposes low-level primitives and does not, in this header, enforce a complete application security policy. Consumers remain responsible for:

- Selecting modern digest and signature algorithms for new protocols.
- Avoiding MD5 and SHA-1 for collision-sensitive security decisions.
- Validating certificate chains, names, usage constraints, and validity periods at the protocol layer.
- Protecting passwords passed to PKCS#12 import and export operations.
- Clearing sensitive plaintext, private-key buffers, and temporary allocations where appropriate.
- Preventing debug or export configurations from leaking TLS key material.
- Checking all input lengths and avoiding integer truncation when converting between `size_t`, `int`, and file or network lengths.

## API Inventory

### Always-Declared Functions

- `util_md5`, `util_md5hex`
- `util_sha1`, `util_sha256`, `util_sha384`, `util_sha384file`
- `util_tohex`, `util_tohex2`, `util_tohex_lower`
- `util_hexToint`, `util_hexToBuf`
- `util_writefile`, `util_appendfile`, `util_readfile`, `util_deletefile`
- `util_random`, `util_randomtext`

### Windows-Only Functions

- `util_crc`
- `util_MoveFile`
- `util_CopyFile`

### TLS-Enabled Functions

- `util_openssl_init`, `util_openssl_uninit`, `util_free`
- `util_freecert`
- `util_to_p12`, `util_from_p12`
- `util_to_cer`, `util_from_cer`
- `util_from_pem`, `util_from_pem_string`, `util_from_pkcs7b_string`
- `util_mkCertEx` and the `util_mkCert` macro
- `util_printcert`, `util_printcert_pk`
- `util_certhash`, `util_certhash2`, `util_keyhash`, `util_keyhash2`
- `util_sign`, `util_verify`
- `util_encrypt`, `util_encrypt2`, `util_decrypt`
- `util_rsaencrypt`, `util_rsadecrypt`, `util_rsaverify`

### Optional Key-Export Functions

- `util_exportkeys` when `_SSL_KEYS_EXPORTABLE` is defined.
- `util_savekeys` in `_DEBUG` builds.

## Maintenance Notes

Changes to this module should be reviewed across all supported compilation modes. In particular, a change to a digest declaration or macro should be checked against:

- TLS-enabled OpenSSL builds.
- Windows no-TLS BCrypt builds.
- Non-Windows no-TLS builds using bundled digest implementations.
- Callers that depend on output lengths, pointer ownership, or certificate lifetime.

Because the public API uses C pointers and conditional declarations, preserving ABI-compatible structure layouts and consistent status behavior is important for consumers compiled against different platform configurations.
