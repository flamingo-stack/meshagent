# Openssl Main Aes

## Purpose and Scope

The Openssl Main Aes module is the AES-oriented slice of the `openssl-main` public interface. Its core component set contains 373 symbols, primarily public C structures, opaque handles, compatibility types, ASN.1 template types, and supporting interfaces declared under `openssl/include/openssl`.

Despite its name, the module is broader than the AES primitive alone. The supplied component set includes the AES key schedule as well as the data structures required to express, serialize, transport, configure, and integrate cryptographic objects throughout OpenSSL. AES is the central low-level cipher surface, while ASN.1, BIO, CMS, CRMF, provider, encoder, decoder, and library-context types form the surrounding integration boundary.

The module is a header-level API contract. The supplied files declare types and functions; they do not demonstrate a complete runtime implementation or a MeshAgent-specific wrapper. Consumers should therefore treat the declarations as compatibility and integration surfaces supplied by the OpenSSL portion of MeshAgent.

## Architectural Position

The module belongs to `openssl-main` and is a sibling of the engine, SSL, and X509v3 slices. It shares foundational types with the wider OpenSSL API and is conceptually consumed by higher-level protocol and certificate modules.

```mermaid
flowchart TD
    Application["Application or MeshAgent Consumer"] --> EVP["OpenSSL EVP and Provider Boundary"]
    EVP --> AES["AES Key Schedule and Block Cipher API"]
    EVP --> ASN1["ASN.1 Types and Templates"]
    ASN1 --> BIO["BIO I/O and Streaming"]
    ASN1 --> CMS["CMS and S/MIME Structures"]
    ASN1 --> CRMF["CRMF Certificate Request Structures"]
    EVP --> Context["Library Context and Parameters"]
    Context --> Provider["Provider Dispatch and Core Handles"]
    CMS --> AES
    CRMF --> CMS
```

### Relationship to the Parent Module

`openssl-main` is the parent module and contains the complete public OpenSSL header surface. Openssl Main Aes isolates the AES-centered portion of that surface for focused navigation and analysis. The sibling slices represent related concerns:

- `openssl-main-engine` covers engine-oriented declarations and legacy integration structures.
- `openssl-main-ssl` covers TLS, SSL connection, session, and store structures.
- `openssl-main-x509v3` covers certificate-extension and general-name structures.

These sibling names are part of the supplied module tree. Their files are not generated as part of this documentation run, so this document describes their relationship without linking to unverified files.

## Core Responsibilities

### AES Primitive Surface

The AES declarations in `openssl/include/openssl/aes.h` define the low-level block-cipher contract:

- `AES_KEY` and `aes_key_st` represent the expanded key schedule and round count.
- `AES_BLOCK_SIZE` is 16 bytes.
- `AES_MAXNR` is 14 rounds, matching the largest supported AES key size.
- `AES_set_encrypt_key` and `AES_set_decrypt_key` expand caller-provided keys.
- `AES_encrypt` and `AES_decrypt` operate on one block.
- ECB, CBC, CFB, OFB, IGE, and key-wrap entry points expose legacy mode-specific operations.
- The `AES_ENCRYPT` and `AES_DECRYPT` constants select direction for mode APIs.

The low-level AES functions are marked deprecated for OpenSSL 3.0 compatibility. New code should normally use the provider-aware EVP cipher interface rather than directly depending on `AES_KEY` or the AES mode functions.

### ASN.1 Representation and Serialization

The `asn1.h` and `asn1t.h` declarations provide the object model used to represent cryptographic metadata and protocol messages:

- `ASN1_VALUE` is the opaque value base used by generic item operations.
- `ASN1_TEMPLATE` describes a field, its offset, tag, flags, and referenced item.
- `ASN1_ITEM` describes primitive, sequence, choice, external, mult-string, and NDEF-sequence types.
- `ASN1_TLC` caches tag and length information during decoding.
- `ASN1_AUX`, `ASN1_EXTERN_FUNCS`, and `ASN1_PRIMITIVE_FUNCS` attach callbacks and custom lifecycle behavior.
- `ASN1_ENCODING` preserves received DER encoding when signature-sensitive structures need the original representation.
- `ASN1_TYPE`, `ASN1_STRING`, `BIT_STRING_BITNAME`, and related structures represent dynamically typed values and string forms.

The template macros define the declarative schema language used by OpenSSL headers and implementations. They support optional fields, implicit and explicit tags, `SEQUENCE OF`, `SET OF`, application and context-specific classes, and `ANY DEFINED BY` dispatch tables.

```mermaid
flowchart LR
    Item["ASN1_ITEM"] --> Template["ASN1_TEMPLATE Array"]
    Template --> Sequence["SEQUENCE or CHOICE Layout"]
    Template --> ADB["ASN1_ADB Selector Table"]
    Item --> Encode["i2d Encoding"]
    Item --> Decode["d2i Decoding"]
    Encode --> DER["DER Bytes"]
    Decode --> Value["ASN1_VALUE"]
    Value --> Preserve["ASN1_ENCODING Preservation"]
```

### BIO and Streaming I/O

`bio.h` defines the I/O abstraction used by ASN.1, CMS, configuration, and diagnostic paths:

- `BIO_METHOD` describes a source, sink, filter, or custom BIO implementation.
- `BIO_ADDRINFO`, `BIO_MSG`, and `BIO_POLL_DESCRIPTOR` support address resolution, batched datagram operations, and polling.
- BIO types cover memory, file, socket, datagram, buffer, cipher, ASN.1, compression, and provider-core adapters.
- `BIO_push`, `BIO_pop`, and `BIO_free_all` model filter chains.
- `BIO_read_ex`, `BIO_write_ex`, `BIO_ctrl`, and retry flags provide the common operational interface.
- ASN.1-specific BIO helpers support prefixes, suffixes, streaming boundaries, and DER output.

`buffer.h` supplies `buf_mem_st`, the growable memory buffer behind memory BIO operations. Its secure flag allows callers to request protected buffer handling where supported.

### Cryptographic Algorithm Compatibility Types

The component set also includes declarations for older algorithm families. These types are not AES implementations, but they are part of the public header dependency surface represented by this module:

- `BF_KEY` and `bf_key_st` for Blowfish.
- `CAMELLIA_KEY` and `camellia_key_st` for Camellia.
- `CAST_KEY` and `cast_key_st` for CAST.
- `DES_key_schedule` and `DES_ks` for DES.
- `CMAC_CTX` and `CMAC_CTX_st` for legacy CMAC context management.

These APIs are generally guarded by algorithm-availability and deprecation macros. Their presence in the header graph does not mean that every build enables them.

### CMS and Certificate-Management Structures

`cms.h` exposes the Cryptographic Message Syntax object model, including signed and enveloped content:

- `CMS_ContentInfo` is the outer content container.
- `CMS_SignedData` and `CMS_SignerInfo` model signatures and signer metadata.
- `CMS_EnvelopedData`, `CMS_RecipientInfo`, and `CMS_RecipientEncryptedKey` model encrypted content and recipient key transport or agreement.
- Certificate and revocation choice structures carry supporting validation material.
- CMS operations use BIO streams and EVP ciphers, allowing AES to serve as the content-encryption primitive without exposing the low-level AES schedule to the caller.

Important declared flows include CMS signing and verification, content encryption and decryption, recipient setup, detached-content processing, streaming, and S/MIME serialization.

`cmp.h` and `crmf.h` extend the same object and serialization foundation to certificate-management protocols. CMP context and message types carry request state, authentication material, certificate responses, status information, and transport settings. CRMF types model certificate requests, proof of possession, encrypted values, and certificate templates.

```mermaid
sequenceDiagram
    participant Caller as "Caller"
    participant CMS as "CMS Layer"
    participant EVP as "EVP Cipher Layer"
    participant ASN1 as "ASN.1 Encoder"
    participant BIO as "BIO Stream"

    Caller->>CMS: Create or load content
    CMS->>EVP: Select AES cipher and initialize context
    Caller->>CMS: Supply plaintext through BIO
    CMS->>EVP: Encrypt content and wrap recipient keys
    CMS->>ASN1: Build CMS structures
    ASN1->>BIO: Write DER or S/MIME output
    BIO-->>Caller: Encoded message
```

### Configuration, Core, and Runtime Context

The module includes the types needed to make cryptographic operations configurable and provider-aware:

- `CONF_VALUE`, `CONF_MODULE`, `CONF_IMODULE`, `conf_st`, and `conf_method_st` represent configuration sections, values, and module lifecycle hooks.
- `OSSL_LIB_CTX` and `OPENSSL_CORE_CTX` separate algorithm and configuration state between library contexts.
- `OSSL_PARAM` provides typed parameter exchange without exposing provider-internal object layouts.
- `OSSL_DISPATCH`, `OSSL_ITEM`, and `OSSL_ALGORITHM` describe provider function tables and algorithm registrations.
- `OSSL_CORE_HANDLE` and `OSSL_CORE_BIO` are opaque handles used at the core-provider boundary.
- `ASYNC_JOB` and `ASYNC_WAIT_CTX` support pausable asynchronous cryptographic work.

The provider boundary is especially important for AES. A caller can select an implementation by algorithm name, library context, and property query, while the provider owns the implementation details. The legacy `AES_KEY` interface remains available only for compatibility builds that retain the deprecated declarations.

### Encoder and Decoder Integration

`encoder.h` and `decoder.h` define provider-aware conversion pipelines for keys and other cryptographic objects:

- Fetch operations select encoders or decoders by name and properties.
- Context objects hold selection, input or output type, structure, passphrase, and callback configuration.
- BIO, file, and memory entry points move encoded data across the boundary.
- Construct and cleanup callbacks allow callers to receive or supply provider-neutral objects.
- Key-specific constructors connect the pipeline to `EVP_PKEY` objects.

These interfaces let applications avoid direct manipulation of algorithm-specific structures while still encoding keys and parameters used by AES-based CMS or protocol flows.

## Public Type Families

| Header | Representative Core Types | Responsibility |
| --- | --- | --- |
| `aes.h` | `AES_KEY`, `aes_key_st` | AES key schedule and legacy block/mode operations |
| `asn1.h` | `ASN1_VALUE`, `ASN1_ENCODING`, `ASN1_TEMPLATE` | Generic values, DER preservation, and schema declarations |
| `asn1t.h` | `ASN1_ITEM_st`, `ASN1_ADB`, `ASN1_AUX` | ASN.1 template execution and callbacks |
| `async.h` | `ASYNC_JOB`, `ASYNC_WAIT_CTX` | Pausable asynchronous operations |
| `bio.h` | `BIO_METHOD`, `BIO_MSG`, `BIO_POLL_DESCRIPTOR` | I/O abstraction, filters, and polling |
| `buffer.h` | `buf_mem_st` | Growable memory buffers |
| `cms.h` | `CMS_ContentInfo`, `CMS_EnvelopedData`, `CMS_SignerInfo` | CMS content, encryption, and signatures |
| `cmp.h` | `OSSL_CMP_CTX`, `OSSL_CMP_PKIHEADER` | Certificate-management protocol state |
| `conf.h` | `CONF_VALUE`, `CONF_MODULE` | Configuration parsing and module loading |
| `core.h` | `OSSL_PARAM`, `OSSL_DISPATCH`, `OSSL_ALGORITHM` | Core-provider communication |
| `crmf.h` | `OSSL_CRMF_MSG`, `OSSL_CRMF_ENCRYPTEDVALUE` | Certificate request and proof-of-possession structures |
| `crypto.h` | `CRYPTO_RWLOCK`, `crypto_ex_data_st` | Allocation, locking, secure memory, and context data |
| `encoder.h` | `OSSL_ENCODER_INSTANCE` | Provider-aware object encoding |
| `decoder.h` | `OSSL_DECODER_INSTANCE` | Provider-aware object decoding |
| `ec.h`, `dsa.h` | Signature and key parameter types | Algorithm-independent key and signature interoperability |

## Data and Control Flow

A typical AES-backed message path is represented below. The exact implementation path depends on the selected provider, enabled algorithms, and whether the caller uses legacy or EVP APIs.

```mermaid
flowchart TD
    Input["Plaintext Input"] --> Stream["BIO Stream"]
    Stream --> Operation["CMS or EVP Operation"]
    Operation --> Select["Cipher and Provider Selection"]
    Select --> Params["OSSL_PARAM and Library Context"]
    Params --> Cipher["AES Cipher Implementation"]
    Cipher --> Encoded["ASN.1 or CMS Structure"]
    Encoded --> Output["DER, S/MIME, or Application Buffer"]
    Operation --> Error["OpenSSL Error Queue"]
    Cipher --> Error
    Encoded --> Error
```

The principal stages are:

1. The caller creates or receives a BIO, memory buffer, or provider-neutral object.
2. A CMS, EVP, or protocol layer selects an AES cipher and associated properties.
3. The selected implementation receives key material, IV or nonce data, and operation parameters through the appropriate API.
4. The result is passed through ASN.1 templates when it belongs to a serialized protocol object.
5. BIO filters stream, buffer, or emit the result.
6. Failures are reported through return values and the OpenSSL error subsystem; callers should inspect both rather than assuming that a false return has one cause.

## Compatibility and Build Controls

The headers use compile-time feature controls extensively:

- `OPENSSL_NO_DEPRECATED_3_0` removes many low-level algorithm structures and functions.
- `OPENSSL_NO_CMS`, `OPENSSL_NO_CRMF`, `OPENSSL_NO_CMP`, `OPENSSL_NO_EC`, and related macros remove optional protocol or algorithm surfaces.
- `OPENSSL_NO_STDIO` removes file-pointer interfaces while leaving BIO-based interfaces available.
- `OPENSSL_NO_SOCK`, `OPENSSL_NO_DGRAM`, and `OPENSSL_NO_SCTP` narrow network BIO support.
- `OPENSSL_BUILD_SHLIBCRYPTO` changes export declarations for shared-library builds.
- C++ consumers receive `extern "C"` linkage around the public declarations.

A build must therefore be documented and tested with the same feature macros used to compile the library. Code that assumes every listed type exists can fail to compile in a reduced configuration.

## Ownership and Memory Rules

The declarations use several ownership conventions that maintainers must preserve when using this interface:

- Functions named `get0` generally return borrowed pointers owned by the enclosing object.
- Functions named `set0` commonly transfer ownership of the supplied pointer.
- Functions named `set1`, `add1`, or `get1` generally copy or increase references according to the owning type.
- ASN.1 and CMS objects must be released with their matching library free functions.
- BIO chains should normally be released with `BIO_free_all` when filters or next BIOs are attached.
- Key material and plaintext should be cleared or placed in secure allocations where their lifetime and sensitivity require it.
- Low-level mode APIs may update IV, feedback, or counter state in caller-owned buffers; callers must follow each function's contract and not reuse state accidentally.

The header declarations alone do not establish thread safety for mutable objects. Separate contexts and synchronization are required when an object or BIO is shared across threads.

## Security Considerations

- Prefer provider-aware EVP cipher operations over deprecated direct `AES_KEY` calls.
- Use authenticated encryption modes where the application protocol requires confidentiality and integrity; encryption alone does not authenticate ciphertext.
- Never reuse an IV or nonce with the same key where the selected mode forbids reuse.
- Validate DER and protocol structures through the provided decoding and verification APIs instead of treating serialized data as trusted memory.
- Keep private keys, passphrases, and intermediate plaintext out of ordinary diagnostic output and non-secure buffers where feasible.
- Treat deprecation and feature guards as security-relevant signals: a compatibility API may not receive the same modernization path as provider-based APIs.
- Check all allocation, initialization, encoding, decoding, and cryptographic return values.

## Maintenance Guidance

When changing this module's public declarations or their use:

1. Identify whether the change affects the low-level AES schedule, the EVP/provider boundary, or a serialization and transport layer.
2. Preserve ABI-sensitive structure layout for non-opaque compatibility types.
3. Update feature guards consistently so disabled configurations remain compilable.
4. Verify ownership behavior for every `set0`, `set1`, `get0`, and `get1` path.
5. Exercise both memory BIO and streaming BIO paths when changing ASN.1 or CMS integration.
6. Test with deprecation controls enabled and disabled where the supported build matrix requires both.
7. Confirm that error paths cleanse sensitive temporary data and release partially constructed ASN.1, CMS, BIO, and provider objects.

## Summary

Openssl Main Aes is best understood as an AES-centered public cryptographic integration boundary rather than a single cipher implementation. `AES_KEY` and its legacy operations provide the direct AES surface, while ASN.1 templates, BIO streams, CMS and certificate-management structures, provider dispatch, library contexts, and encoder or decoder pipelines make the cipher usable in real protocol flows. The preferred modern path is provider-aware and EVP-based; the low-level declarations remain important for compatibility, ABI analysis, and understanding how the surrounding OpenSSL object model is assembled.
