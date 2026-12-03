# Openssl 1.1.1F Rsa

## Overview

The Openssl 1.1.1F Rsa module is the RSA-centered portion of the OpenSSL 1.1.1F cryptographic and protocol headers included in MeshAgent. Its primary contract is declared by `include/openssl/rsa.h`, while the supplied component set also contains the digest, certificate, TLS, SRP, timestamp, storage, stack, user-interface, and legacy cipher structures that RSA operations depend on or expose through adjacent OpenSSL APIs.

This document describes the public data structures, control points, encoding boundaries, and protocol relationships represented by the supplied headers. The component inventory contains declarations and type definitions rather than implementation bodies, so algorithmic behavior that is not visible in these declarations is described as an API responsibility rather than as an inferred implementation detail.

## Scope And Component Inventory

The module contains **535 indexed core components** under the `openssl-1.1.1f` tree. The supplied component groups are:

- **RSA primitives:** `rsa_oaep_params_st` and `rsa_pss_params_st` in `include/openssl/rsa.h`.
- **Symmetric and digest support:** `SEED_KEY_SCHEDULE`, `seed_key_st`, `SHA_CTX`, `SHA256_CTX`, and `SHA512_CTX`.
- **Authentication and transport integration:** SRP records, SSL and TLS records, cipher metadata, session state, signature-algorithm metadata, and session-ticket state.
- **Object and collection infrastructure:** OpenSSL stack records, OSSL_STORE loader records, text database records, and UI prompt records.
- **Certificate and policy integration:** X.509 objects, X.509v3 extension records, timestamping structures, and certificate-signing interfaces.

The RSA header is the authoritative entry point for RSA key management, padding, signing, verification, encryption, decryption, blinding, ASN.1 serialization, and pluggable RSA methods.

## Architecture Overview

```mermaid
flowchart TD
    App["MeshAgent or OpenSSL Application"] --> EVP["EVP_PKEY Context Controls"]
    App --> RSA["RSA Public API"]
    RSA --> Key["RSA Key Material and Method"]
    RSA --> Pad["Padding and Mask Generation"]
    RSA --> Sign["Signing and Verification"]
    RSA --> Encode["ASN.1 and X.509 Encoding"]
    EVP --> RSA
    Pad --> Digest["SHA Digest Contexts"]
    Sign --> Digest
    Encode --> Cert["X.509 and X.509v3 Objects"]
    RSA --> TLS["SSL and TLS Certificate Operations"]
    TLS --> SRP["SRP Handshake Structures"]
    TLS --> Cipher["Cipher and Session Metadata"]
    RSA --> Store["OSSL_STORE Key and Certificate Loading"]
    Store --> UI["UI Password and PIN Input"]
```

## RSA Public Contract

### Key Lifecycle And Representation

`RSA_new` and `RSA_new_method` allocate RSA objects, optionally selecting an engine-backed method. `RSA_free` releases an object, while `RSA_up_ref` increments its reference count. The accessor and mutator family separates the key into logical groups:

- `RSA_set0_key` and `RSA_get0_key` manage the modulus and public and private exponents.
- `RSA_set0_factors` and `RSA_get0_factors` manage the prime factors.
- `RSA_set0_crt_params` and `RSA_get0_crt_params` manage the Chinese Remainder Theorem parameters.
- Multi-prime accessors expose additional factors, exponents, and coefficients.
- Individual getters such as `RSA_get0_n`, `RSA_get0_e`, and `RSA_get0_d` provide read-only views into common key fields.

The `set0` naming indicates ownership-sensitive APIs: callers must follow the ownership rules of the OpenSSL 1.1.1F ABI when transferring `BIGNUM` values into an RSA object. The getters return pointers owned by the RSA object and must not be freed by the caller.

The header exposes size and strength queries through `RSA_bits`, `RSA_size`, and `RSA_security_bits`. It also defines limits and policy constants, including a maximum modulus size of 16384 bits, a FIPS minimum modulus size of 1024 bits, and the conventional public exponents `RSA_3` and `RSA_F4`.

### Key Generation And Validation

The preferred generation APIs are `RSA_generate_key_ex` for two-prime keys and `RSA_generate_multi_prime_key` for multi-prime keys. Both accept a `BIGNUM` public exponent and an optional generation callback. The older `RSA_generate_key` interface is retained as deprecated compatibility API.

`RSA_check_key` and `RSA_check_key_ex` validate private-key consistency. X9.31-specific generation and derivation are exposed through `RSA_X931_generate_key_ex` and `RSA_X931_derive_ex`.

### Encryption And Decryption

The low-level RSA operations are divided by key direction:

- `RSA_public_encrypt` and `RSA_public_decrypt` use the public operation.
- `RSA_private_encrypt` and `RSA_private_decrypt` use the private operation.

Each accepts an explicit padding mode. The declared modes include PKCS#1 type 1 and type 2 padding, OAEP, X9.31, no padding, and the EVP-only PSS mode. The padding helpers are separately available for callers that need to construct or validate encoded messages before the modular RSA operation.

OAEP support includes configurable message and MGF1 digests and an optional label through `RSA_padding_add_PKCS1_OAEP_mgf1`, `RSA_padding_check_PKCS1_OAEP_mgf1`, and the corresponding EVP context controls. `PKCS1_MGF1` provides the mask-generation primitive used by OAEP and PSS encodings.

`RSA_SSLV23_PADDING` and the SSLv23 padding helpers remain part of the compatibility surface. New protocol designs should select padding according to the negotiated protocol and its security requirements rather than treating every declared compatibility mode as interchangeable.

### Signing And Verification

`RSA_sign` and `RSA_verify` operate on digest identifiers and digest bytes, producing or checking PKCS#1 signatures. The ASN.1 octet-string variants, `RSA_sign_ASN1_OCTET_STRING` and `RSA_verify_ASN1_OCTET_STRING`, support the corresponding legacy encoding form.

PSS operations are exposed through `RSA_padding_add_PKCS1_PSS`, `RSA_verify_PKCS1_PSS`, and their MGF1 variants. The EVP controls define PSS salt-length policies:

- `RSA_PSS_SALTLEN_DIGEST` matches the digest length.
- `RSA_PSS_SALTLEN_AUTO` allows automatic detection during verification.
- `RSA_PSS_SALTLEN_MAX` selects the maximum possible salt length.
- `RSA_PSS_SALTLEN_MAX_SIGN` preserves the older signing convention.

### Blinding And Side-Channel Controls

The RSA API exposes `RSA_blinding_on`, `RSA_blinding_off`, and `RSA_setup_blinding`. RSA flags include public and private caching, blinding, thread safety, external private-key handling, disabling blinding, FIPS method marking, and application-confirmed key generation.

The built-in implementation is documented in the header as using blinding by default and constant-time behavior for secret exponentiation. Applications or custom methods must preserve the security properties expected by their deployment. `RSA_FLAG_EXT_PKEY` supports private operations whose key components are held by external hardware or another provider-specific mechanism.

## EVP Context Controls

`RSA_pkey_ctx_ctrl` is the RSA-specific bridge from the generic `EVP_PKEY_CTX` abstraction to RSA parameters. The macros in `rsa.h` configure and query:

- RSA padding mode.
- PSS salt length and PSS key-generation salt length.
- RSA key-generation modulus size, public exponent, and prime count.
- MGF1 digest.
- OAEP digest and OAEP label.
- PSS key-generation digest.

The macros distinguish operation classes such as key generation, signing, verification, and encryption. This lets higher-level EVP code select RSA behavior without directly depending on RSA object internals.

```mermaid
sequenceDiagram
    participant Caller as "Application"
    participant Context as "EVP_PKEY_CTX"
    participant RSAApi as "RSA Context Control"
    participant Method as "RSA Method"
    participant Digest as "Digest Implementation"

    Caller->>Context: Configure padding and digest
    Context->>RSAApi: RSA_pkey_ctx_ctrl
    RSAApi->>Method: Select operation and implementation
    Method->>Digest: Hash or expand mask when required
    Digest-->>Method: Digest or mask bytes
    Method-->>Context: Operation result
    Context-->>Caller: Ciphertext or signature status
```

## Padding And Parameter Structures

`rsa_pss_params_st` models the ASN.1 PSS parameter set. It carries the hash algorithm, MGF algorithm, salt length, trailer field, and a decoded MGF hash reference. `rsa_oaep_params_st` similarly carries the OAEP hash, MGF, source function, and decoded MGF hash.

These structures connect the RSA encoding layer to `X509_ALGOR` and `ASN1_INTEGER` objects. They are used when RSA parameters must be represented in certificates, public-key structures, signed data, or other ASN.1 containers.

## Digest Support

The supplied SHA structures provide state for the hash functions used by RSA padding, signatures, certificates, and TLS:

- `SHA_CTX` stores SHA-1 state and a 20-byte digest contract.
- `SHA256_CTX` stores SHA-224 and SHA-256 state, including the selected digest length.
- `SHA512_CTX` stores SHA-384 and SHA-512 state with 64-bit chaining words.

Each family exposes `Init`, `Update`, `Final`, one-shot digest functions, and a transform function where applicable. The RSA module does not select a digest implicitly at the low-level API boundary; callers or EVP contexts supply the digest choice.

The same component set declares the SEED block-cipher schedule and ECB, CBC, CFB, and OFB operations. SEED is adjacent protocol support rather than an RSA primitive, but its key schedule and TLS cipher-suite identifiers are part of the dependency closure represented by this module.

## Certificate And ASN.1 Integration

The RSA API declares ASN.1 encode and decode functions for public and private RSA keys. The X.509 header adds RSA-specific DER and BIO or file interfaces, including `i2d_RSA_PUBKEY`, `d2i_RSA_PUBKEY`, `i2d_RSAPrivateKey`, and `d2i_RSAPrivateKey`.

Certificate signing and verification use the generic `EVP_PKEY` interface through functions such as `X509_sign`, `X509_sign_ctx`, `X509_verify`, and `X509_check_private_key`. X.509v3 structures provide key-usage, extended-key-usage, purpose, trust, and extension processing needed to decide whether an RSA key is suitable for a certificate operation.

The practical boundary is:

1. RSA owns the key operation and signature encoding.
2. EVP supplies digest and key abstraction.
3. ASN.1 supplies DER representation.
4. X.509 and X.509v3 supply certificate semantics and policy checks.
5. SSL and TLS consume the resulting certificate and private-key objects.

## SSL, TLS, And SRP Relationships

The SSL declarations expose RSA private-key installation through `SSL_use_RSAPrivateKey`, `SSL_CTX_use_RSAPrivateKey`, and their file and ASN.1 variants. Generic `EVP_PKEY` installation is also available and is the broader abstraction used by modern SSL code.

The TLS declarations associate RSA with:

- RSA-authenticated TLS 1.2 cipher suites.
- RSA-PSS and RSA signature-algorithm negotiation.
- Certificate key usage and signature checks.
- Session and cipher metadata.
- TLS session tickets and extension state.
- SRP cipher-suite and handshake support.

The SRP structures represent verifier databases, user credentials, cached group parameters, and the `N` and `g` group values. SRP is not RSA, but the SSL header exposes both authentication families in the same protocol surface and the TLS header defines SRP cipher-suite identifiers alongside RSA suites.

TLS version constants in the supplied declarations range from TLS 1.0 through TLS 1.3. RSA key exchange and RSA-authenticated suites are legacy TLS capabilities, while TLS 1.3 uses signature algorithms and key exchange rules that are negotiated separately from the older RSA key-transport suites.

## Key And Certificate Loading

The OSSL_STORE API provides a URI-oriented loading channel for keys, certificates, and CRLs. Its flow is:

1. `OSSL_STORE_open` creates a loader context for a URI.
2. `OSSL_STORE_expect` optionally restricts the expected object type.
3. `OSSL_STORE_load` returns one `OSSL_STORE_INFO` item at a time.
4. Typed accessors retrieve parameters, keys, certificates, or CRLs.
5. `OSSL_STORE_eof`, `OSSL_STORE_error`, and `OSSL_STORE_close` finish the operation.

Loader callbacks and `OSSL_STORE_LOADER` registration allow scheme-specific backends. The UI API supplies password or PIN interaction through `UI_METHOD`, `UI_STRING`, and `UI_process`, which is relevant when an encrypted RSA private key or protected external key store requires user input.

`TXT_DB` supplies a simple indexed text-database abstraction. In the provided dependency set it is relevant to file-backed records such as certificate or SRP-related databases, but the declarations alone do not establish which runtime database is used by a particular MeshAgent call path.

## Stack And Ownership Patterns

OpenSSL stack functions provide the generic collection operations used by certificates, cipher lists, SRP users, timestamp objects, extensions, and store results. The API includes creation, insertion, deletion, lookup, duplication, sorting, and destruction operations.

Many public OpenSSL APIs use ownership-qualified naming:

- `get0` generally returns a borrowed pointer.
- `get1` generally returns a referenced or copied object that the caller releases.
- `set0` commonly transfers ownership into the destination object.
- `set1` commonly increments a reference or copies the supplied value.

Callers integrating RSA with X.509, SSL, OSSL_STORE, or timestamping should preserve these conventions to avoid leaks, double frees, and use-after-free defects.

## Timestamping Relationship

The timestamping declarations use RSA through `EVP_PKEY` and include `rsa.h` directly. Timestamp requests contain a message imprint, policy identifier, nonce, and certificate-request flag. Timestamp responses contain status information and signed timestamp data.

`TS_RESP_CTX` configures the signer certificate, signer key, signer digest, accepted policies and digests, accuracy, serial callback, time callback, and extension callback. Verification contexts can verify the signature, policy, imprint or supplied data, nonce, signer, and TSA name. RSA therefore participates in timestamping as one possible signing-key implementation, while timestamping owns the protocol-level request and response semantics.

## Custom RSA Methods

`RSA_METHOD` is a pluggable operation table. The API supports creating, duplicating, naming, flagging, and freeing methods, then installing callbacks for:

- Public encryption and decryption.
- Private encryption and decryption.
- Modular exponentiation.
- Initialization and finalization.
- Signing and verification.
- Two-prime and multi-prime key generation.

`RSA_PKCS1_OpenSSL` exposes the standard OpenSSL method. `RSA_set_default_method`, `RSA_get_default_method`, `RSA_get_method`, and `RSA_set_method` control method selection. Custom methods must correctly implement the ownership, error, padding, blinding, and constant-time expectations of the surrounding RSA and EVP APIs.

## Configuration And Build-Time Availability

Most headers use feature guards such as `OPENSSL_NO_RSA`, `OPENSSL_NO_SEED`, `OPENSSL_NO_SRP`, `OPENSSL_NO_RSA`, and `OPENSSL_NO_STDIO`. A build can therefore expose a smaller API surface than the declarations suggest. Applications should compile against the configured headers and check return values rather than assuming optional algorithms or file interfaces are present.

`OPENSSL_API_COMPAT` also controls compatibility declarations. Several older names and APIs remain conditionally visible for source compatibility, including the deprecated RSA key-generation function and legacy SSL method names.

## Error Handling And Operational Guidance

RSA functions commonly return `1` for success and `0` or a negative value for failure, depending on the specific API. Encryption and decryption functions are documented as returning `-1` on error. SSL functions use their own return conventions and require `SSL_get_error` for detailed status, especially for non-blocking I/O.

Recommended integration practices are:

- Prefer EVP key and digest contexts for new code.
- Use OAEP for RSA encryption where RSA encryption is required.
- Use PSS for new RSA signatures where protocol compatibility permits it.
- Validate private keys with `RSA_check_key_ex` or the corresponding EVP checks before use.
- Keep blinding enabled unless a validated custom method has an explicit reason to differ.
- Check certificate key usage, extended key usage, trust, and signature-algorithm compatibility before installing a key into SSL.
- Treat `get0` results as borrowed and release `get1` results according to their ownership contract.
- Do not infer support for a feature that is disabled by an `OPENSSL_NO_*` build flag.

## Source Areas Covered

The supplied core components come from these OpenSSL 1.1.1F headers:

- `openssl-1.1.1f/include/openssl/rsa.h`
- `openssl-1.1.1f/include/openssl/seed.h`
- `openssl-1.1.1f/include/openssl/sha.h`
- `openssl-1.1.1f/include/openssl/srp.h`
- `openssl-1.1.1f/include/openssl/ssl.h`
- `openssl-1.1.1f/include/openssl/stack.h`
- `openssl-1.1.1f/include/openssl/store.h`
- `openssl-1.1.1f/include/openssl/tls1.h`
- `openssl-1.1.1f/include/openssl/ts.h`
- `openssl-1.1.1f/include/openssl/txt_db.h`
- `openssl-1.1.1f/include/openssl/ui.h`
- `openssl-1.1.1f/include/openssl/whrlpool.h`
- `openssl-1.1.1f/include/openssl/x509.h`
- `openssl-1.1.1f/include/openssl/x509v3.h`

The OpenSSL headers identify the OpenSSL license text at https://www.openssl.org/source/license.html. Runtime behavior beyond these declarations should be verified against the corresponding OpenSSL 1.1.1F implementation sources and the MeshAgent build configuration.
