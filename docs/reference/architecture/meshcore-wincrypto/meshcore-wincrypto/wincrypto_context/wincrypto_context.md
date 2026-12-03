# Wincrypto Context Implementation

The Wincrypto Context Implementation is the CNG-backed implementation in `meshcore/wincrypto.cpp`. It is compiled for Windows builds that enable TLS and exposes crypto state through an opaque `wincrypto_object`.

## Core Component

`meshagent.meshcore.wincrypto::wincrypto_data` contains three native resources:

- `hProv`: the selected CNG storage-provider handle.
- `hCertStore`: the current-user `MY` certificate-store handle.
- `certCtx`: the active certificate context.

The structure is allocated with the MeshAgent smart allocator and is released by `wincrypto_close`.

## Context Initialization

`wincrypto_open(int newcert, char *rootSubject)` validates that the subject is non-null and no longer than 64 characters, derives a private-key container name by appending `_privatekey`, and converts that name to wide characters. It then:

1. Allocates a `wincrypto_data` context.
2. Tries the Microsoft Platform Crypto Provider and then the Microsoft software key-storage provider.
3. Encodes the requested X.500 subject.
4. Opens the current-user `MY` certificate store.
5. Finds a certificate with the requested subject.
6. Verifies that the certificate has a CNG private key.
7. Reuses the certificate when valid and `newcert` is false.
8. Otherwise deletes the old certificate, creates a persistent RSA key, and creates a self-signed root certificate.

The preferred RSA length is 3072 bits, with a 2048-bit fallback. The certificate uses SHA-384, CA basic constraints, and key-usage flags for certificate and CRL signing. The selected provider is saved as `KeyStore` under `Software\\Open Source\\MeshAgent2`.

```mermaid
flowchart TD
    Open["wincrypto_open"] --> Validate["Validate Root Subject"]
    Validate --> Provider["Open CNG Provider"]
    Provider --> Store["Open Current-User MY Store"]
    Store --> Search["Find Subject Certificate"]
    Search --> Private["Acquire CNG Private Key"]
    Private --> Reuse{"Reuse Existing Certificate?"}
    Reuse -->|"Yes"| Ready["Return Context"]
    Reuse -->|"No"| Key["Create Persistent RSA Key"]
    Key --> Root["Create Self-Signed Root"]
    Root --> Save["Store Certificate and Provider Metadata"]
    Save --> Ready
```

## Cryptographic Operations

### Hashing and Randomness

`wincrypto_random` uses the CNG random-number provider and writes the requested number of bytes to the caller's buffer. `wincrypto_hash` opens the requested CNG algorithm, allocates the provider's hash object, hashes the input, and writes the finished digest. The public wrappers provide MD5, SHA-256, and SHA-384.

### PKCS#7 Signing

`wincrypto_sign` requires an open context, acquires the certificate's private key, and builds a CMS signed message containing the certificate and the input content. SHA-384 with RSA is used as the signing algorithm. The function first calculates the encoded length, allocates the output, streams the input into `CryptMsgUpdate`, and returns the encoded PKCS#7 length.

### PKCS#7 Decryption

`wincrypto_decrypt` opens a streaming decode message and supplies `wincrypto_stream` to the CMS output callback. The callback appends each plaintext chunk to the caller-owned accumulation buffer and rejects writes that exceed its capacity. The certificate's private key is then supplied to `CryptMsgControl` for decryption.

`wincrypto_stream` is defined as `meshagent.meshcore.wincrypto::wincrypto_stream` and contains `buf`, `buflen`, and `ptr` fields. The returned plaintext buffer is detached from the temporary stream state only after successful decryption.

### Certificate Access and PFX Creation

`wincrypto_getcert` returns the encoded X.509 certificate directly from the active certificate context. `wincrypto_mkCert` creates a temporary 3072-bit, exportable RSA key, builds a derived certificate signed by the context's root key, attaches provider metadata, and exports the certificate and private key as a PFX blob protected by the supplied password.

Certificate type selection is represented by the `certtype` argument. The implementation applies TLS server usage for type 1 and TLS client plus Intel AMT usages for type 2; other values produce a certificate without enhanced key usages.

## Cleanup and Failure Behavior

`wincrypto_close` releases the certificate context, CNG provider, certificate store, and allocated context object. `wincrypto_isopen` checks that all three native handles are present. Operations return zero when the context is not open or when a Windows cryptographic operation fails.

The implementation uses silent CNG operations. Creation can therefore fail when the account lacks permission to create persisted keys or when the provider cannot satisfy the requested key policy. Temporary encoded names, certificate blobs, hash objects, message handles, and PFX stores are cleaned up on their respective exit paths.
