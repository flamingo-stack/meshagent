# Openssl Main X509V3

## Overview

The Openssl Main X509V3 module is the public C interface for creating, encoding, decoding, inspecting, printing, and validating X.509 version 3 certificate extensions. It is implemented as the generated `openssl/include/openssl/x509v3.h` header and exposes 712 indexed core components, including extension descriptors, ASN.1 data structures, configuration adapters, certificate-purpose checks, name matching, policy models, and RFC 3779 resource-set utilities.

The module is an API boundary rather than a standalone service. It relies on OpenSSL primitives for ASN.1 values, certificates, certificate requests, certificate revocation lists, configuration values, BIO output, keys, and verification contexts. Its declarations are consumed by the broader `openssl-main` area and related AES, engine, and SSL interfaces when certificate metadata must be represented or validated.

> The header begins with a generated-file warning. Changes should be made in the corresponding OpenSSL template or build inputs, not directly in the generated header.

Source: [`openssl/include/openssl/x509v3.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/x509v3.h)

## Module Responsibilities

Openssl Main X509V3 groups the following responsibilities behind one consistent extension API:

- **Extension registration:** Describes extension implementations through `X509V3_EXT_METHOD`, registers methods, supports aliases, and provides cleanup.
- **ASN.1 conversion:** Converts extension values between typed structures, DER-compatible representations, configuration values, strings, and human-readable output.
- **Context and configuration:** Carries issuer, subject, request, CRL, database, and issuer-key context through `X509V3_CTX`.
- **Certificate metadata:** Represents basic constraints, key usage, extended key usage, authority and subject identifiers, distribution points, policies, and general names.
- **Certificate validation:** Checks certificate purposes, CA capability, issuer relationships, authority key identifiers, host names, email addresses, IP addresses, name constraints, and policy-related state.
- **Structured extension families:** Defines ASN.1 models for proxy certificates, strong extranet identifiers, RFC 3779 autonomous-system and IP-address resources, admissions, role specifications, attribute mappings, and time restrictions.
- **Collection management:** Supplies typed OpenSSL stack macros for the many sequence-of structures used by extension values.

## Architectural Position

The module sits between low-level OpenSSL primitives and certificate consumers. It does not perform transport encryption itself; instead, it supplies certificate semantics that can be used by TLS, certificate stores, request generation, CRL handling, and application-level identity checks.

```mermaid
flowchart TD
    Primitives["ASN.1, X.509, CONF, BIO, EVP"] --> Context["X509V3 Context"]
    Context --> Conversion["Extension Conversion"]
    Conversion --> Models["X509V3 Data Models"]
    Models --> Validation["Certificate Validation"]
    Models --> Printing["Inspection and Printing"]
    Validation --> Consumers["TLS, Stores, Requests, CRLs"]
    Printing --> Consumers
```

The module tree places Openssl Main X509V3 under the `openssl-main` family. The sibling `openssl-main-ssl` area provides TLS-facing structures, while `openssl-main-engine` and `openssl-main-aes` cover engine and symmetric-crypto declarations. Those relationships are conceptual API boundaries; this module itself is focused on X.509 extension data and checks.

## Header Dependencies

The header includes the following OpenSSL interfaces:

| Header | Role In Openssl Main X509V3 |
| --- | --- |
| `openssl/macros.h` | Feature and compatibility macros. |
| `openssl/bio.h` | BIO-based extension and general-name printing. |
| `openssl/x509.h` | Certificates, requests, CRLs, names, extensions, policies, and store contexts. |
| `openssl/conf.h` | Configuration sections and `CONF_VALUE` lists used by text-to-extension conversion. |
| `openssl/x509v3err.h` | X.509 v3 error definitions. |
| `stdio.h` | Optional file-stream printing when standard I/O is enabled. |

The public structures also refer to ASN.1, EVP, and OpenSSL stack types supplied through those OpenSSL interfaces and their transitive declarations.

## Extension Method Architecture

`X509V3_EXT_METHOD` is the central plug-in descriptor for an extension type. It identifies an extension with an integer NID and provides one of several conversion families:

- ASN.1 item-based conversion through `it`.
- Legacy typed allocation, free, DER decode, and DER encode callbacks.
- Scalar string conversion through `i2s` and `s2i`.
- Multi-valued configuration conversion through `i2v` and `v2i`.
- Raw textual rendering and parsing through `i2r` and `r2i`.
- Optional extension-specific data through `usr_data`.

The `ext_flags` field supports dynamic extensions, context-dependent extensions, and multiline output. Standard descriptors such as `EXT_BITSTRING`, `EXT_IA5STRING`, and `EXT_UTF8STRING` provide reusable initialization patterns, while `EXT_END` terminates descriptor tables.

```mermaid
flowchart LR
    Name["Extension NID or Name"] --> Lookup["X509V3_EXT_get or X509V3_EXT_get_nid"]
    Lookup --> Method["X509V3_EXT_METHOD"]
    Method --> Decode["DER to Typed Value"]
    Method --> Encode["Typed Value to DER"]
    Method --> Config["Configuration to Typed Value"]
    Method --> Text["Typed Value to Text"]
```

### Registration And Lookup

The registration API includes:

- `X509V3_EXT_add` and `X509V3_EXT_add_list` for adding descriptors.
- `X509V3_EXT_add_alias` for mapping one NID to another.
- `X509V3_add_standard_extensions` for loading the standard set.
- `X509V3_EXT_get` and `X509V3_EXT_get_nid` for resolving a descriptor.
- `X509V3_EXT_cleanup` for releasing extension registration state.

Unknown extensions can be handled by `X509V3_EXT_print` according to `X509V3_EXT_DEFAULT`, `X509V3_EXT_ERROR_UNKNOWN`, `X509V3_EXT_PARSE_UNKNOWN`, or `X509V3_EXT_DUMP_UNKNOWN`.

## Context And Configuration Flow

`X509V3_CTX` carries the objects needed when an extension depends on certificate context. It can reference an issuer certificate, subject certificate, certificate request, CRL, configuration database methods, database state, and issuer private-key abstraction. Its flags include test mode and replacement behavior.

Configuration access is abstracted by `X509V3_CONF_METHOD`, which supplies callbacks for retrieving and freeing individual strings and configuration sections. The module can bind a context to a `CONF` object or a configuration hash through `X509V3_set_nconf` and `X509V3_set_conf_lhash`.

```mermaid
sequenceDiagram
    participant Caller
    participant Context as X509V3_CTX
    participant Config as Configuration
    participant Method as Extension Method
    participant Extension as X509 Extension
    Caller->>Context: Set issuer, subject, request, CRL, and flags
    Caller->>Config: Provide named section and values
    Caller->>Method: Resolve extension descriptor
    Method->>Config: Read scalar or section values
    Method->>Extension: Build typed value and encode ASN.1
    Extension-->>Caller: Return X509_EXTENSION
```

The main configuration entry points are:

- `X509V3_EXT_nconf_nid` and `X509V3_EXT_nconf` to construct one extension from a `CONF` object.
- `X509V3_EXT_add_nconf` and related functions to add extensions to certificates, requests, or CRLs.
- `X509V3_EXT_conf_nid` and `X509V3_EXT_conf` for hash-based configuration input.
- `X509V3_parse_list` for parsing a delimited configuration value list.
- `X509V3_add_value*`, `X509V3_get_value_bool`, and `X509V3_get_value_int` for configuration value manipulation.

## Core Data Models

### General Names And Access Locations

`GENERAL_NAME` is a tagged union representing identity and location forms used throughout X.509 extensions. Supported tags include:

- `GEN_OTHERNAME` for application-defined object identifiers and values.
- `GEN_EMAIL` for RFC 822 names.
- `GEN_DNS` for DNS names.
- `GEN_X400` for X.400 addresses.
- `GEN_DIRNAME` for distinguished names.
- `GEN_EDIPARTY` for EDI party names.
- `GEN_URI` for uniform resource identifiers.
- `GEN_IPADD` for IP addresses.
- `GEN_RID` for registered identifiers.

`GENERAL_NAMES` is a typed stack of these values. `ACCESS_DESCRIPTION` pairs an access-method object identifier with a `GENERAL_NAME`, and `AUTHORITY_INFO_ACCESS` is a stack of access descriptions. Helpers provide construction, comparison, ownership transfer, extraction, configuration conversion, and BIO printing.

### Constraints And Key Usage

The module defines the structures used to constrain certificate behavior:

- `BASIC_CONSTRAINTS` identifies CA certificates and an optional path length.
- `OSSL_BASIC_ATTR_CONSTRAINTS` expresses authority and path-length constraints for attribute-oriented certificates.
- `PKEY_USAGE_PERIOD` carries optional `notBefore` and `notAfter` generalized times.
- Key-usage and extended-key-usage constants describe permitted cryptographic and application purposes.
- `NAME_CONSTRAINTS` contains permitted and excluded `GENERAL_SUBTREE` collections.
- `POLICY_CONSTRAINTS` controls explicit policy requirements and policy mapping.

`NAME_CONSTRAINTS_check` and `NAME_CONSTRAINTS_check_CN` apply constraints to certificates. Host, email, and IP checks are exposed separately through `X509_check_host`, `X509_check_email`, `X509_check_ip`, and `X509_check_ip_asc`, with flags controlling wildcard and subject-name behavior.

### Policies And Distribution Points

Certificate policy models are represented by:

- `POLICYINFO`, which contains a policy object identifier and qualifiers.
- `POLICYQUALINFO`, which supports CPS URIs, user notices, or other ASN.1 values.
- `USERNOTICE` and `NOTICEREF` for structured policy notices.
- `POLICY_MAPPING` and `POLICY_MAPPINGS` for issuer-to-subject policy relationships.
- `CERTIFICATEPOLICIES` as the collection of policy information.

CRL distribution data uses `DIST_POINT_NAME`, `DIST_POINT`, `CRL_DIST_POINTS`, and `ISSUING_DIST_POINT`. Reason constants identify events such as key compromise, CA compromise, supersession, certificate hold, and privilege withdrawal. Authority key identity is represented by `AUTHORITY_KEYID`, which can carry a key identifier, issuer names, and a serial number.

### Proxy And Strong Extranet Structures

Proxy certificate support is modeled by `PROXY_POLICY` and `PROXY_CERT_INFO_EXTENSION`, including a policy language, policy bytes, and a path-length constraint.

The strong extranet structures `SXNET`, `SXNETID`, and `ISSUER_SIGN_TOOL` support zone-based identifiers and issuer-signing metadata. The `SXNET_add_id_*` and `SXNET_get_id_*` functions provide conversions between textual zones, unsigned-long zones, ASN.1 integer zones, and user values.

### RFC 3779 Resources

When RFC 3779 support is enabled, the module models delegated resources in two domains:

- **Autonomous system resources:** `ASRange`, `ASIdOrRange`, `ASIdentifierChoice`, and `ASIdentifiers`.
- **IP address resources:** `IPAddressRange`, `IPAddressOrRange`, `IPAddressChoice`, `IPAddressFamily`, and `IPAddrBlocks`.

The API can add inherited values, identifiers, ranges, and prefixes; extract AFI and ranges; canonicalize sets; test inheritance and subset relationships; and validate nesting across certificate chains. `X509v3_asid_validate_path` and `X509v3_addr_validate_path` integrate these checks with an `X509_STORE_CTX`.

```mermaid
flowchart TD
    Resource["RFC 3779 Resource Extension"] --> Canonical["Canonicalize Resource Set"]
    Canonical --> Subset["Check Inheritance and Subset"]
    Subset --> Chain["Validate Certificate Chain"]
    Chain --> Result["Accept or Reject Resource Delegation"]
```

### Admissions, Roles, And Attribute Mappings

The admissions model represents professional or role-related certificate data through `NAMING_AUTHORITY`, `PROFESSION_INFO`, `ADMISSIONS`, and `ADMISSION_SYNTAX`. Accessors and setters expose authority identifiers, URLs, text, profession items, profession OIDs, registration numbers, and additional profession information.

Additional OpenSSL-defined models cover:

- Role-specific certificate identifiers with `OSSL_ROLE_SPEC_CERT_ID`.
- Hash and pointer-based information syntax with `OSSL_HASH`, `OSSL_INFO_SYNTAX`, and `OSSL_INFO_SYNTAX_POINTER`.
- Privilege policy descriptions with `OSSL_PRIVILEGE_POLICY_ID` and `OSSL_ATTRIBUTE_DESCRIPTOR`.
- Attribute type and value mappings with `OSSL_ATAV`, `OSSL_ATTRIBUTE_TYPE_MAPPING`, `OSSL_ATTRIBUTE_VALUE_MAPPING`, and `OSSL_ATTRIBUTE_MAPPING`.
- Allowed attribute choices and holders with `OSSL_ALLOWED_ATTRIBUTES_CHOICE` and `OSSL_ALLOWED_ATTRIBUTES_ITEM`.
- Attribute and user-notice syntax aliases for ASN.1 stacks.

### Time Specifications

The time-restriction structures describe absolute or periodic validity windows. `OSSL_TIME_SPEC` selects a time form and can mark a period as excluded. Periodic schedules are composed from day-time bands, named days, day-of-month choices, weeks, months, and years. The `OSSL_TIME_SPEC_*` constants distinguish integer, bit-string, all-values, and positional alternatives.

These structures are deliberately layered so ASN.1 encoding can preserve the selected choice while callers can represent schedules at the appropriate level of precision.

## Encoding, Decoding, And Printing

The conversion lifecycle is organized around three representations:

1. **Typed representation:** One of the public structures such as `GENERAL_NAMES`, `BASIC_CONSTRAINTS`, or `CERTIFICATEPOLICIES`.
2. **ASN.1 representation:** DER-oriented values held by `X509_EXTENSION` and generated through `X509V3_EXT_i2d` or decoded through `X509V3_EXT_d2i` and `X509V3_get_d2i`.
3. **Configuration or display representation:** `CONF_VALUE` lists, scalar strings, or BIO output.

`X509V3_add1_i2d` adds a typed value to an extension stack and supports append, replace, keep, delete, and silent operation flags. `X509V3_EXT_print`, `X509V3_extensions_print`, and `X509V3_EXT_val_prn` provide formatted output. The optional `X509V3_EXT_print_fp` variant writes to a standard C file stream.

```mermaid
flowchart LR
    ConfigValue["Configuration Values"] --> V2I["v2i or s2i"]
    V2I --> Typed["Typed Extension Structure"]
    Typed --> I2D["X509V3_EXT_i2d"]
    I2D --> Encoded["X509_EXTENSION"]
    Encoded --> D2I["X509V3_EXT_d2i or X509V3_get_d2i"]
    D2I --> Typed
    Typed --> I2V["i2v or i2s"]
    I2V --> Output["Configuration or BIO Output"]
```

## Certificate Validation And Purpose Checking

The validation surface includes:

- `X509_check_ca` to classify CA capability.
- `X509_check_purpose` to test a certificate against a purpose and CA mode.
- `X509_supported_extension` to identify supported extension forms.
- `X509_check_issued` to compare issuer and subject relationships.
- `X509_check_akid` to compare an issuer against an authority key identifier.
- `X509_get_extension_flags`, `X509_get_key_usage`, and `X509_get_extended_key_usage` to retrieve computed certificate metadata.
- Accessors for subject key identifiers, authority key identifiers, authority issuer names, and authority serial numbers.
- Proxy flag and path-length helpers for proxy certificates.

`X509_PURPOSE` describes a purpose with a numeric ID, default trust ID, flags, checking callback, display name, short name, and user data. Built-in purpose IDs cover SSL client, SSL server, S/MIME, CRL signing, OCSP helper, timestamp signing, code signing, and unrestricted validation. Applications can query, add, set, and clean up purpose definitions.

## Typed Stack Conventions

Many public types are represented as `STACK_OF(...)` collections. For each exposed collection, the header generates a consistent family of macros for:

- Creation, including null and reserve-capacity variants.
- Length and indexed access.
- Push, unshift, insert, set, pop, and shift.
- Delete by index or pointer.
- Search, sort, and sorted-state checks.
- Shallow duplication and deep copying.
- Destruction, including element-aware `pop_free`.

Examples include stacks of `GENERAL_NAME`, `ACCESS_DESCRIPTION`, `DIST_POINT`, `POLICYINFO`, `POLICYQUALINFO`, `GENERAL_SUBTREE`, `X509_PURPOSE`, `PROFESSION_INFO`, `OSSL_TIME_PERIOD`, and RFC 3779 range types. Ownership remains important: callers should use the matching OpenSSL allocation and free routines and select deep-copy or element-aware cleanup when nested structures are owned.

## Typical Processing Paths

### Add An Extension From Configuration

1. Initialize `X509V3_CTX` with issuer, subject, request, CRL, and flags.
2. Bind configuration access with `X509V3_set_nconf` or `X509V3_set_conf_lhash`.
3. Resolve the extension by name or NID.
4. Parse scalar or section values into a typed structure.
5. Encode the structure into an `X509_EXTENSION`.
6. Add the extension to a certificate, request, CRL, or extension stack.
7. Release temporary configuration values and typed structures using the matching OpenSSL ownership rules.

### Inspect An Existing Extension

1. Locate the extension by NID with `X509V3_get_d2i` or obtain its method with `X509V3_EXT_get`.
2. Decode the extension into its typed structure.
3. Read fields and nested stacks through the public structures or accessors.
4. Print a human-readable form with a BIO if required.
5. Free the decoded structure with its ASN.1 cleanup routine.

### Validate Certificate Identity

1. Obtain the certificate and its subject alternative names.
2. Use `X509_check_host`, `X509_check_email`, or `X509_check_ip` for the reference identity.
3. Select wildcard and subject fallback behavior with the documented `X509_CHECK_FLAG_*` flags.
4. Treat a successful match as one input to the larger certificate-chain and trust decision rather than as a complete trust result.

## Compatibility And Build Behavior

The header contains feature guards that affect the visible API:

- `OPENSSL_NO_DEPRECATED_3_0` controls legacy header aliases such as `HEADER_X509V3_H` and `CTX_TEST`.
- `OPENSSL_NO_STDIO` removes the file-stream printing declaration.
- `OPENSSL_NO_RFC3779` removes autonomous-system and IP-resource structures and validation functions.
- `OPENSSL_CONF_H` controls declarations that depend directly on configuration types.
- `OPENSSL_NO_DEPRECATED_1_1_0` controls compatibility aliases for hexadecimal conversion helpers.

Consumers should compile against the same feature configuration used to build the OpenSSL library. A declaration being visible in a particular build does not guarantee that deprecated or optional functionality is available in every build.

## Operational Considerations

- Treat decoded ASN.1 pointers and `get0` accessors as borrowed unless the corresponding API explicitly documents ownership transfer.
- Use `set0` functions only when transferring ownership of the supplied object is intended.
- Keep extension context accurate: issuer, subject, request, CRL, and issuer key can change how an extension is generated or validated.
- Canonicalize RFC 3779 resource sets before comparing them when input may use different but equivalent encodings.
- Apply name-check flags deliberately. Wildcard permissiveness and subject-name fallback materially change identity matching behavior.
- Handle unknown extensions according to the caller's policy instead of assuming that every extension has a registered decoder.
- Remember that extension validity, certificate purpose, chain validation, and application authorization are distinct decisions.

## API Inventory By Concern

| Concern | Representative Types And Functions |
| --- | --- |
| Extension descriptors | `X509V3_EXT_METHOD`, `X509V3_EXT_add`, `X509V3_EXT_get` |
| Context | `X509V3_CTX`, `X509V3_CONF_METHOD`, `X509V3_set_ctx` |
| General names | `GENERAL_NAME`, `GENERAL_NAMES`, `GENERAL_NAME_print` |
| Constraints | `BASIC_CONSTRAINTS`, `NAME_CONSTRAINTS`, `NAME_CONSTRAINTS_check` |
| Policies | `POLICYINFO`, `POLICYQUALINFO`, `POLICY_MAPPING`, `CERTIFICATEPOLICIES` |
| Revocation metadata | `DIST_POINT`, `CRL_DIST_POINTS`, `ISSUING_DIST_POINT`, `AUTHORITY_KEYID` |
| Identity checks | `X509_check_host`, `X509_check_email`, `X509_check_ip` |
| Purpose checks | `X509_PURPOSE`, `X509_check_purpose`, `X509_PURPOSE_add` |
| Proxy certificates | `PROXY_POLICY`, `PROXY_CERT_INFO_EXTENSION` |
| RFC 3779 | `ASIdentifiers`, `IPAddrBlocks`, `X509v3_asid_validate_path`, `X509v3_addr_validate_path` |
| Admissions and roles | `ADMISSION_SYNTAX`, `PROFESSION_INFO`, `OSSL_ROLE_SPEC_CERT_ID` |
| Time restrictions | `OSSL_TIME_SPEC`, `OSSL_TIME_PERIOD`, `OSSL_TIME_SPEC_DAY` |
| Attribute mappings | `OSSL_ATTRIBUTE_MAPPING`, `OSSL_ALLOWED_ATTRIBUTES_ITEM` |

## Summary

Openssl Main X509V3 is the certificate-extension contract for the OpenSSL portion of MeshAgent. It combines generic extension dispatch with strongly typed ASN.1 models and validation helpers. The most important integration pattern is to establish a correct `X509V3_CTX`, select an extension method, convert between configuration, typed, and encoded forms, and then apply the appropriate certificate or identity checks. Its broad structure allows standard X.509 extensions and specialized policy, resource, admissions, and scheduling models to share the same encoding, configuration, stack, and output conventions.
