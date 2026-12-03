# Openssl Main

## Purpose

Openssl Main is the primary OpenSSL header module embedded in MeshAgent. It provides the public C interfaces, opaque types, compatibility structures, cryptographic objects, protocol definitions, and supporting APIs used by the repository’s OpenSSL-based functionality.

The module is located at `openssl/include/openssl` and contains 712 indexed components. It serves as a shared API boundary rather than a standalone service. Implementations are supplied by the OpenSSL library, while MeshAgent consumes these declarations to support cryptography, secure communications, certificate processing, and legacy engine integration.

## Repository Structure

The module is organized into the following core component areas:

- **Openssl Main Aes** — 140 components covering AES-related interfaces and supporting cryptographic types.
- **Openssl Main Engine** — 135 components covering legacy engine registration, dispatch, configuration, and integration.
- **Openssl Main Ssl** — 339 components covering SSL, TLS, DTLS, QUIC, sessions, connections, transport integration, and verification hooks.
- **Openssl Main X509V3** — 98 components covering X.509 version 3 certificate extensions, policies, names, and resource sets.

The source headers are under [`openssl/include/openssl`](https://github.com/flamingo-stack/meshagent/tree/main/openssl/include/openssl). The X.509 version 3 interface is documented in [`x509v3.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/x509v3.h).

## Architecture Overview

Openssl Main groups low-level cryptographic primitives, protocol APIs, certificate processing, and legacy integration behind a common header surface. Applications typically use SSL or EVP-facing interfaces, which then rely on AES, X.509, ASN.1, BIO, provider, and engine-related types.

```mermaid
flowchart TD
    Consumer["MeshAgent Consumer"] --> SSL["Openssl Main Ssl"]
    Consumer --> AES["Openssl Main Aes"]
    Consumer --> X509["Openssl Main X509V3"]
    Consumer --> Engine["Openssl Main Engine"]
    SSL --> Crypto["Cryptographic and EVP Interfaces"]
    SSL --> X509
    X509 --> ASN1["ASN.1 and Certificate Structures"]
    AES --> Crypto
    Engine --> Crypto
    Crypto --> OpenSSL["OpenSSL Library Implementations"]
```

## Secure Connection Flow

The SSL component uses shared context configuration to create and manage secure connections. Certificate and trust objects support peer verification, while cryptographic interfaces provide algorithm and key operations.

```mermaid
sequenceDiagram
    participant App as MeshAgent Consumer
    participant Ctx as SSL Context
    participant Conn as SSL Connection
    participant Cert as X509 Verification
    participant Crypto as Cryptographic Interfaces

    App->>Ctx: Configure policy and credentials
    App->>Conn: Create connection from context
    Conn->>Cert: Validate peer certificate
    Cert->>Crypto: Use keys and verification algorithms
    Crypto-->>Cert: Return verification result
    Cert-->>Conn: Accept or reject peer
    Conn-->>App: Complete handshake and exchange data
```

## Core Component Documentation

- **Openssl Main Aes** defines the AES-oriented portion of the module and the supporting types required to represent and integrate cryptographic operations.
- **Openssl Main Engine** provides the legacy ENGINE API surface for dynamically registered algorithms, hardware accelerators, and external key stores. New integrations should prefer provider-based EVP interfaces where supported.
- **Openssl Main Ssl** defines the SSL, TLS, DTLS, and QUIC connection model, including contexts, sessions, certificates, callbacks, transports, and error handling.
- **Openssl Main X509V3** defines interfaces for creating, encoding, decoding, inspecting, and validating X.509 version 3 certificate extensions.