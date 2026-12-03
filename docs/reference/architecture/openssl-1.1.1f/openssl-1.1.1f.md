# Openssl 1.1.1F

## Overview

Openssl 1.1.1F provides the OpenSSL 1.1.1F header and API surface used by MeshAgent for cryptographic operations, secure transport integration, certificate handling, serialization, and supporting runtime services. The module is primarily a compatibility boundary: it declares public types, constants, structures, function signatures, and feature guards consumed by the agent and related components.

The module contains **535 indexed components** under `openssl-1.1.1f/include/openssl`. Its two documented core areas are:

- **AES:** 373 components covering AES primitives, block-cipher modes, EVP integration, ASN.1 support, BIO interfaces, and encrypted container formats.
- **RSA:** 162 components covering RSA key operations, padding, signing, verification, encryption, decryption, blinding, serialization, and RSA method integration.

## Repository Structure

| Module | Path | Components |
| --- | --- | ---: |
| Openssl 1.1.1F | `openssl-1.1.1f/include/openssl` | 535 |
| Openssl 1.1.1F Aes | `openssl-1.1.1f/include/openssl` | 373 |
| Openssl 1.1.1F Rsa | `openssl-1.1.1f/include/openssl` | 162 |

The module is header-oriented. Its declarations describe the integration contracts used by implementations and callers; enabled algorithms and optional features depend on the build configuration and feature guards.

## Architecture Overview

```mermaid
flowchart TD
    App["MeshAgent callers"] --> EVP["EVP cryptographic abstraction"]
    App --> Direct["Direct AES and RSA APIs"]
    EVP --> AES["AES key schedules and block operations"]
    EVP --> RSA["RSA key and signature operations"]
    Direct --> AES
    Direct --> RSA
    AES --> Modes["Cipher modes and AEAD contexts"]
    RSA --> Padding["OAEP, PSS, and padding controls"]
    EVP --> ASN1["ASN.1 serialization"]
    EVP --> BIO["BIO I/O and buffering"]
    ASN1 --> Certs["X.509 and certificate structures"]
    ASN1 --> Containers["CMS, PKCS7, and PKCS12 structures"]
    Config["Configuration and ENGINE selection"] --> EVP
    Errors["Error queue and diagnostics"] --> EVP
    Errors --> ASN1
    Memory["Memory and thread services"] --> AES
    Memory --> RSA
```

## Cryptographic Data Flow

```mermaid
sequenceDiagram
    participant Caller as MeshAgent Caller
    participant EVP as EVP Layer
    participant Primitive as AES or RSA Primitive
    participant Encode as ASN.1 and BIO Services
    participant Result as Protected Data or Signature

    Caller->>EVP: Submit keys, parameters, and input
    EVP->>Primitive: Select operation and algorithm
    Primitive->>Encode: Serialize or read cryptographic objects
    Encode-->>Primitive: Encoded object or input stream
    Primitive-->>EVP: Return ciphertext, plaintext, or signature
    EVP-->>Result: Expose the operation result
```

## Core Components

### AES Core Components

The AES area is centered on low-level key-schedule and block operations. Those primitives connect to reusable cipher modes, including authenticated-encryption contexts, and are exposed through the EVP abstraction for higher-level callers.

Related responsibilities include:

- AES keys, contexts, and block operations.
- GCM, CCM, OCB, and XTS-related mode contexts.
- EVP cipher registration and dispatch.
- BIO-based streaming and buffering.
- ASN.1 templates used to represent cryptographic objects.
- CMS, PKCS7, and PKCS12 structures for protected containers.
- Configuration, error handling, memory, and optional ENGINE integration.

See the [AES header area](https://github.com/flamingo-stack/meshagent/tree/main/openssl-1.1.1f/include/openssl) for the source declarations and the generated **Openssl 1.1.1F Aes** component documentation for the detailed API inventory.

### RSA Core Components

The RSA area defines the structures and control points required for public-key cryptography. Its API supports key management, padding configuration, encryption and decryption, signing and verification, blinding, ASN.1 conversion, and pluggable RSA methods.

Related responsibilities include:

- RSA key and method abstractions.
- OAEP and PSS parameter structures.
- Padding, digest, and signature integration.
- RSA encryption, decryption, signing, and verification contracts.
- Key serialization through ASN.1.
- Certificate and TLS integration.
- Error reporting and secure memory services.

See [`rsa.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl-1.1.1f/include/openssl/rsa.h) for the primary RSA declarations and the generated **Openssl 1.1.1F Rsa** component documentation for the broader inventory of related structures.

## Integration Boundaries

Openssl 1.1.1F serves as a shared cryptographic foundation for MeshAgent components that require:

- Secure transport and TLS data structures.
- Certificate and X.509 processing.
- Symmetric and public-key encryption.
- Signature generation and verification.
- Encoded key and certificate storage.
- Standardized error reporting and buffered I/O.

The module should be treated as an API compatibility layer. Algorithm availability, optional subsystems, and platform-specific behavior are determined by the surrounding build configuration rather than by the header inventory alone.