# Openssl Main Ssl

## Purpose

The Openssl Main Ssl module is the public SSL, TLS, DTLS, and QUIC interface exposed by the OpenSSL headers assembled in MeshAgent. It defines the opaque connection objects, protocol methods, session and cipher abstractions, certificate and trust configuration hooks, transport integration points, callbacks, error states, and compatibility APIs used by applications to establish and manage secure connections.

The module is centered on `openssl/include/openssl/ssl.h`. That header coordinates related interfaces from the stack, store, TLS, certificate, verification, user-interface, and ASN.1-oriented headers. The module contains 712 indexed core components, including public structures, opaque type declarations, protocol metadata, and the supporting types needed by SSL and certificate verification.

The module is an interface layer rather than a standalone application service. Its implementations are supplied by the OpenSSL library; the declarations documented here describe how MeshAgent code can create contexts, configure credentials and policy, drive handshakes, exchange application data, resume sessions, and inspect failures.

## Architectural Overview

Openssl Main Ssl separates reusable configuration from individual connections. An `SSL_CTX` stores shared policy, certificate material, verification settings, callbacks, cipher configuration, and session-cache behavior. An `SSL` object represents one connection or QUIC-related connection object created from a context. An `SSL_SESSION` captures resumable negotiated state. `BIO` objects or file descriptors provide the underlying transport.

Certificate verification is delegated to an `X509_STORE` and an `X509_STORE_CTX`. The store obtains certificates and CRLs through lookup methods or the URI-oriented `OSSL_STORE` layer. `EVP_PKEY`, `X509`, `X509_VERIFY_PARAM`, and related ASN.1 objects provide the cryptographic identity and validation data.

```mermaid
flowchart LR
    App["Application"] --> Init["OpenSSL Initialization"]
    App --> Ctx["SSL_CTX Shared Configuration"]
    Ctx --> Method["SSL_METHOD Protocol Selection"]
    Ctx --> Credentials["X509 Certificates and EVP_PKEY Keys"]
    Ctx --> Verify["X509_STORE Verification Policy"]
    Ctx --> SessionCache["SSL_SESSION Cache"]
    Ctx --> Connection["SSL Connection"]
    Connection --> Transport["BIO or File Descriptor"]
    Connection --> Handshake["TLS or DTLS Handshake"]
    Handshake --> Cipher["SSL_CIPHER Negotiation"]
    Handshake --> Verify
    Connection --> Data["Encrypted Application Data"]
    Verify --> Store["OSSL_STORE and X509 Lookup"]
```

## Module Boundaries

The supplied module tree places Openssl Main Ssl under the `openssl-main` family. Its neighboring OpenSSL modules provide adjacent functionality, but the current module owns the SSL-facing declarations listed below.

- **Protocol and connection API:** `SSL`, `SSL_CTX`, `SSL_METHOD`, and connection lifecycle functions.
- **Negotiation and protection:** `SSL_CIPHER`, protocol versions, cipher lists, signature algorithms, supported groups, record padding, and security levels.
- **Identity and trust:** certificate and private-key loading, peer-certificate access, hostname checks, DANE integration, certificate chains, and verification callbacks.
- **Session management:** `SSL_SESSION`, session identifiers, tickets, early data, session callbacks, and cache statistics.
- **Transport integration:** BIO attachment, socket file descriptors, nonblocking retry states, asynchronous operation, DTLS timers, and QUIC polling primitives.
- **Extensibility and diagnostics:** custom TLS extensions, ALPN, SNI, key logging, message tracing, client-hello callbacks, security callbacks, and configuration commands.
- **Supporting OpenSSL abstractions:** generic stacks, store loaders, UI prompts, timestamping structures, certificate structures, trust tables, text databases, and digest context declarations.

The module tree also lists `openssl-main-aes`, `openssl-main-engine`, and `openssl-main-x509v3` as siblings under `openssl-main`. They are not children of Openssl Main Ssl, so this document describes their relationship at the API boundary without creating unverified links to their documentation files.

## Core Components

### SSL Protocol Types

The SSL header exposes the following central component families:

- `meshagent.openssl.include.openssl.ssl::SSL_METHOD` describes a protocol-method implementation selected by `TLS_method()`, `TLS_client_method()`, `TLS_server_method()`, `DTLS_method()`, or their compatibility variants.
- `meshagent.openssl.include.openssl.ssl::ssl_ctx_st` and `meshagent.openssl.include.openssl.ssl::SSL_CONF_CTX` represent shared configuration and command-driven configuration state.
- `meshagent.openssl.include.openssl.ssl::ssl_st` represents an individual SSL or TLS connection.
- `meshagent.openssl.include.openssl.ssl::ssl_session_st` represents negotiated, resumable session state.
- `meshagent.openssl.include.openssl.ssl::ssl_cipher_st` and `meshagent.openssl.include.openssl.ssl::SSL_CIPHER` describe the selected or available cipher suite.
- `meshagent.openssl.include.openssl.ssl::TLS_SIGALGS` and `meshagent.openssl.include.openssl.ssl::tls_sigalgs_st` describe signature-algorithm preferences and negotiation metadata.
- `meshagent.openssl.include.openssl.ssl::SRTP_PROTECTION_PROFILE` and `meshagent.openssl.include.openssl.ssl::srtp_protection_profile_st` represent SRTP protection profiles for the `use_srtp` extension.
- `meshagent.openssl.include.openssl.ssl::TLS_SESSION_TICKET_EXT` and `meshagent.openssl.include.openssl.ssl::tls_session_ticket_ext_st` represent legacy session-ticket extension data.
- `meshagent.openssl.include.openssl.ssl::ssl_shutdown_ex_args_st` and `meshagent.openssl.include.openssl.ssl::ssl_stream_reset_args_st` carry extended QUIC shutdown and stream-reset information.
- `meshagent.openssl.include.openssl.ssl::ssl_conn_close_info_st` reports QUIC connection-close details.
- `meshagent.openssl.include.openssl.ssl::evp_pkey_st` exposes the SSL header's forward declaration of the key object used for private keys, peer keys, and temporary keys.
- `meshagent.openssl.include.openssl.ssl::timeval` supports event timeout and polling operations.

The corresponding aliases and declarations in `openssl/include/openssl/types.h` make these objects available without exposing their private implementation layouts.

### Generic Stack Support

`openssl/include/openssl/stack.h` provides the container API used throughout the SSL interface. `meshagent.openssl.include.openssl.stack::OPENSSL_STACK` and `meshagent.openssl.include.openssl.stack::stack_st` back typed stacks such as cipher lists, certificate chains, CA name lists, SRTP profiles, and verification objects.

The stack operations support creation, reservation, insertion, deletion, lookup, sorting, duplication, deep copying, and ownership-aware destruction. SSL-specific typed-stack macros in `ssl.h` convert those generic operations into type-checked APIs such as `sk_SSL_CIPHER_push()` and `sk_SRTP_PROTECTION_PROFILE_num()`.

### Store and Credential Loading

The store interface allows SSL configuration to load keys, certificates, and CRLs from URI-based resources:

- `meshagent.openssl.include.openssl.store::OSSL_STORE_CTX` is the channel used to open, load, search, and close a resource.
- `meshagent.openssl.include.openssl.store::OSSL_STORE_LOADER` identifies a loader for a URI scheme and provider.
- `meshagent.openssl.include.openssl.store::OSSL_STORE_LOADER_CTX` is the loader-specific context.
- `meshagent.openssl.include.openssl.store::ossl_store_ctx_st`, `ossl_store_loader_ctx_st`, and `ossl_store_loader_st` are the underlying opaque structures.

The normal flow is to open a URI with `OSSL_STORE_open()` or `OSSL_STORE_open_ex()`, optionally set an expected object type or search criterion, repeatedly call `OSSL_STORE_load()`, inspect the returned `OSSL_STORE_INFO`, and close the context. UI methods can provide passwords or PINs when the loader requires them.

```mermaid
flowchart TD
    Open["OSSL_STORE_open URI"] --> Loader["Fetch URI Scheme Loader"]
    Loader --> Load["OSSL_STORE_load"]
    Load --> Kind{{"Object Available?"}}
    Kind -->|"Certificate or Key"| Extract["Extract Typed OSSL_STORE_INFO Data"]
    Kind -->|"End of Input"| Close["OSSL_STORE_close"]
    Kind -->|"Error"| StoreError["Inspect OSSL_STORE_error"]
    Extract --> Configure["Configure SSL_CTX Credentials"]
    Configure --> Close
```

### TLS and DTLS Metadata

`openssl/include/openssl/tls1.h` supplies version constants, alert values, extension identifiers, signature and hash identifiers, cipher-suite identifiers, and the `tls_session_ticket_ext_st` structure. The SSL API uses these definitions to expose:

- TLS 1.2 and earlier cipher-list selection and TLS 1.3 ciphersuite selection.
- SNI through `SSL_set_tlsext_host_name()` and server-name callbacks.
- ALPN and legacy NPN negotiation.
- Supported groups, key shares, signature algorithms, certificate authorities, OCSP status, certificate compression, raw public keys, PSK, early data, and QUIC transport parameters.
- Exporter functions for connection-bound keying material.
- DTLS MTU, timeout, cookie, listen, and timer operations.

TLS methods negotiate the highest available protocol version by default. Applications can constrain the range with `SSL_CTX_set_min_proto_version()`, `SSL_CTX_set_max_proto_version()`, `SSL_set_min_proto_version()`, and `SSL_set_max_proto_version()`.

### Certificate and Verification Types

The SSL interface consumes certificate objects and verification policy from `openssl/include/openssl/x509.h` and `openssl/include/openssl/x509_vfy.h`.

- `X509`, `X509_NAME`, `X509_EXTENSION`, `X509_CRL`, `X509_REQ`, and related structures represent certificates, names, extensions, revocation lists, and requests.
- `X509_STORE` contains trusted certificates, CRLs, lookup methods, verification callbacks, and verification parameters.
- `X509_STORE_CTX` carries the state for one chain-validation operation.
- `X509_VERIFY_PARAM` captures purpose, trust, depth, authentication level, policies, time, and hostname, email, or IP constraints.
- `meshagent.openssl.include.openssl.x509_vfy::X509_TRUST` and `x509_trust_st` define the trust-checking table used for purposes such as SSL client, SSL server, OCSP signing, and timestamp authority validation.

SSL-level verification is configured with `SSL_CTX_set_verify()` or `SSL_set_verify()`. Certificate stores can be populated with default paths, files, directories, stores, or custom lookup methods. The connection exposes verification results and peer certificates for application-level decisions.

```mermaid
flowchart TD
    Context["SSL_CTX"] --> Store["X509_STORE Trusted Store"]
    Store --> Lookup["X509_LOOKUP Methods"]
    Store --> Params["X509_VERIFY_PARAM"]
    Connection["SSL Connection"] --> VerifyContext["X509_STORE_CTX"]
    VerifyContext --> Store
    VerifyContext --> Chain["Build and Verify Certificate Chain"]
    Chain --> Result["Verification Result"]
    Result --> Callback["SSL Verify Callback"]
```

### Timestamping Support

`openssl/include/openssl/ts.h` contributes timestamping objects that may be used alongside certificate and signature workflows. The component families include `TS_REQ`, `TS_MSG_IMPRINT`, `TS_RESP`, `TS_STATUS_INFO`, `TS_TST_INFO`, `TS_ACCURACY`, `TS_RESP_CTX`, and `TS_VERIFY_CTX`.

The API supports creating and encoding timestamp requests, generating signed responses with a configured signer certificate and key, setting policy and digest restrictions, adding accuracy and nonce information, and verifying response signatures, policy, imprint, nonce, signer, and TSA identity. Timestamping is a related cryptographic service exposed by the same OpenSSL include surface; it is not part of the TLS handshake state machine itself.

### User Interaction and Password Input

`openssl/include/openssl/ui.h` defines `UI_STRING` and `ui_string_st`, along with the `UI` and `UI_METHOD` APIs used by store loaders, PEM readers, and other operations that require passwords or interactive input.

A UI session can contain input, verification, Boolean, informational, and error strings. Applications can use the built-in OpenSSL method, a null method, or a custom method with opener, writer, flusher, reader, and closer callbacks. The UI layer allows password handling to be adapted to a service, terminal, GUI, or noninteractive secret provider without changing SSL configuration code.

### Legacy and Auxiliary Types

The module also indexes supporting declarations that remain part of the OpenSSL public ABI:

- `TXT_DB` and `txt_db_st` provide a simple text-database representation with indexed fields.
- `WHIRLPOOL_CTX` provides the deprecated Whirlpool digest context when the algorithm is enabled.
- The broad type set in `openssl/include/openssl/types.h` supplies opaque declarations for BIOs, EVP primitives, providers, engines, ASN.1 values, CT logs, OCSP objects, X509 objects, and store objects.
- X509 structures include password-based encryption parameter types such as `PBEPARAM`, `PBE2PARAM`, `PBKDF2PARAM`, `PBMAC1PARAM`, and optional `SCRYPT_PARAMS`.
- The X509-related component set also includes Netscape SPKI and certificate-sequence compatibility structures and attribute-certificate structures from `x509_acert.h`.

These types support ABI compatibility and cross-header composition. They should generally be manipulated through their public functions rather than by depending on private field layouts.

## Runtime Flows

### TLS Client Flow

1. Initialize the SSL library with `OPENSSL_init_ssl()` when application-controlled initialization is required.
2. Select a client-capable method with `TLS_client_method()` and create an `SSL_CTX` with `SSL_CTX_new()` or `SSL_CTX_new_ex()`.
3. Configure protocol bounds, cipher suites, security level, verification mode, trust store, SNI, ALPN, and client credentials.
4. Create an `SSL` object with `SSL_new()` and attach a BIO pair or file descriptors.
5. Set connection-specific options and call `SSL_connect()` or `SSL_do_handshake()`.
6. Handle nonblocking results such as `SSL_ERROR_WANT_READ`, `SSL_ERROR_WANT_WRITE`, certificate lookup, asynchronous jobs, or retry verification.
7. Exchange data with `SSL_read_ex()` and `SSL_write_ex()`.
8. Finish with `SSL_shutdown()` or the extended shutdown API, then release the `SSL` and `SSL_CTX` references.

### TLS Server Flow

1. Create a server `SSL_CTX` from `TLS_server_method()`.
2. Load a server certificate and matching private key with the `SSL_CTX_use_*` functions.
3. Configure client verification if mutual authentication is required.
4. Configure SNI, ALPN, session tickets, early-data policy, and any client-hello callback.
5. Create an `SSL` object, attach the accepted transport, and call `SSL_accept()`.
6. Inspect handshake and verification results before serving application data.
7. Read and write encrypted data, handling retry states for nonblocking transports.
8. Shut down the connection and release all owned objects.

### Session Resumption Flow

`SSL_SESSION` objects can be created, duplicated, serialized, inspected, inserted into an `SSL_CTX` cache, and removed through the session APIs. Session tickets and early-data limits are configurable at both context and connection scope. Applications that use external session storage can register new-session, remove-session, and get-session callbacks and can control whether internal lookup and storage are enabled.

```mermaid
sequenceDiagram
    participant App as "Application"
    participant Ctx as "SSL_CTX"
    participant Conn as "SSL Connection"
    participant Peer as "TLS Peer"
    participant Cache as "Session Cache"
    App->>Ctx: Configure methods, credentials, and verification
    App->>Conn: Create SSL and attach transport
    Conn->>Peer: ClientHello or ServerHello exchange
    Peer-->>Conn: Negotiated parameters and session state
    Conn->>Cache: Store resumable SSL_SESSION
    Conn-->>App: Handshake complete
    App->>Conn: Read and write protected data
    App->>Conn: Start a later connection
    Conn->>Cache: Look up session or ticket
    Cache-->>Conn: Resumption state
    Conn->>Peer: Abbreviated or TLS 1.3 resumed handshake
```

### QUIC Integration Flow

The QUIC-facing portion extends the traditional stream-oriented SSL model. `SSL` objects can represent connections, listeners, domains, and streams. The API exposes event handling, poll descriptors, blocking mode, stream creation and acceptance, stream state, stream reset, connection-close information, and QUIC TLS transport parameters.

Applications can query desired network read or write operations, obtain event timeouts, use `SSL_poll()`, inject datagrams when enabled, and supply QUIC TLS callbacks through `SSL_set_quic_tls_cbs()`. This interface leaves packet scheduling and transport ownership to the application or QUIC implementation while OpenSSL provides the TLS protection and handshake machinery.

## Error Handling and Nonblocking Operation

Most SSL operations return a success indicator or a nonnegative byte count on success. When an operation fails or must be retried, applications should pass the return code to `SSL_get_error()` and branch on the resulting `SSL_ERROR_*` value.

Important categories include:

- `SSL_ERROR_WANT_READ` and `SSL_ERROR_WANT_WRITE` for nonblocking transport progress.
- `SSL_ERROR_WANT_X509_LOOKUP` for deferred certificate lookup.
- `SSL_ERROR_WANT_ASYNC` and `SSL_ERROR_WANT_ASYNC_JOB` for asynchronous cryptographic execution.
- `SSL_ERROR_WANT_CLIENT_HELLO_CB` for client-hello callback decisions.
- `SSL_ERROR_WANT_RETRY_VERIFY` for deferred verification.
- `SSL_ERROR_ZERO_RETURN` for a clean protocol shutdown.
- `SSL_ERROR_SYSCALL` and `SSL_ERROR_SSL` for transport or protocol failures that require the OpenSSL error stack and, where applicable, the system error indicator.

The `SSL_want_*` macros expose the corresponding desired operation. Handshake state inspection is available through `SSL_get_state()`, `SSL_state_string()`, and `SSL_state_string_long()`.

## Configuration and Security Controls

### Protocol and Cipher Policy

Applications can configure legacy TLS 1.2-and-earlier cipher lists with `SSL_CTX_set_cipher_list()` and TLS 1.3 ciphersuites with `SSL_CTX_set_ciphersuites()`. Connection-level equivalents are available. Protocol versions, supported groups, signature algorithms, certificate types, record padding, maximum fragments, and pipeline counts can be configured through the context and connection APIs.

The header includes compatibility names for older protocols and cipher notation, but deprecated methods and algorithms should not be selected for new deployments. The default security level is defined by the TLS configuration, and security callbacks can impose application-specific decisions for ciphers, curves, keys, certificates, versions, tickets, and signature algorithms.

### Certificate Verification

Use `SSL_CTX_set_verify()` or `SSL_set_verify()` to select peer verification behavior. Use the certificate-store loading functions to establish trusted roots and CRLs. Hostname validation can be configured with `SSL_set1_host()` and related functions, while DANE support can be enabled when DNSSEC-backed TLSA policy is part of the deployment.

The verification callback is an observation and policy extension point, not a replacement for understanding the default verification result. Applications should preserve strong defaults and make explicit, narrowly scoped exceptions.

### Diagnostics

The module provides several diagnostics hooks:

- Key logging through `SSL_CTX_set_keylog_callback()` for controlled debugging and protocol analysis.
- Message callbacks and optional `SSL_trace()` support for handshake and record inspection.
- Information callbacks for lifecycle and handshake state transitions.
- Cipher and protocol accessors for negotiated-parameter reporting.
- Session printing and key-log serialization for session diagnostics.

Key material and private credentials are sensitive. Diagnostic callbacks should be disabled or protected in production environments unless their handling and retention are explicitly controlled.

## Ownership and Lifetime Rules

The API uses OpenSSL reference counting and ownership-transfer conventions. The following rules are especially important:

- An `SSL_CTX` must remain alive while connections created from it still depend on shared configuration.
- `SSL_new()` creates a connection reference; call `SSL_free()` when the connection is no longer needed.
- `SSL_SESSION` objects may be reference-counted, duplicated, cached, serialized, and explicitly freed.
- Functions named `get0` generally return borrowed pointers. Functions named `get1` generally return a new reference that the caller must release.
- Functions with `set0` commonly transfer ownership to the destination; functions with `set1` commonly retain or duplicate the supplied object according to the API contract.
- Typed stacks may own their elements when released with a `*_pop_free` operation. The element ownership policy must be established before inserting certificates, keys, or other objects.
- Store loaders and UI data can invoke callbacks during loading, so callback userdata must remain valid for the entire operation.

## Compatibility and Deprecation Notes

The headers preserve many OpenSSL 1.1.x names and structures behind deprecation guards. Examples include older protocol-method constructors, legacy RSA and temporary-key APIs, old session-time functions, generic control macros, and compatibility aliases such as `SSLv23_method` mapped to `TLS_method()`.

New code should prefer the current context and connection APIs, provider-aware `*_ex` variants where available, `EVP_PKEY` instead of algorithm-specific key structures, and `time_t`-based session-time functions. Build-time feature macros such as `OPENSSL_NO_DEPRECATED_3_0`, `OPENSSL_NO_QUIC`, `OPENSSL_NO_DTLS1_METHOD`, and `OPENSSL_NO_TS` can remove portions of the surface, so portable code should account for the configured feature set.

## Source Headers

The primary source headers represented by this module are:

- [`ssl.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/ssl.h) — SSL, TLS, DTLS, QUIC, session, cipher, callback, and configuration APIs.
- [`stack.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/stack.h) — generic OpenSSL stack operations.
- [`store.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/store.h) — URI-based key, certificate, and CRL loading.
- [`tls1.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/tls1.h) — TLS extensions, versions, alerts, and cipher identifiers.
- [`types.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/types.h) — shared opaque type declarations.
- [`x509.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/x509.h) — certificate, request, CRL, key-container, and ASN.1-facing types.
- [`x509_vfy.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/x509_vfy.h) — trust stores, lookup methods, verification contexts, and trust tables.
- [`ui.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/ui.h) — password prompts and custom UI methods.
- [`ts.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/ts.h) — timestamp request, response, generation, and verification APIs.
- [`x509_acert.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/x509_acert.h) — attribute-certificate structures and operations.
- [`txt_db.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/txt_db.h) — text-database structures and indexes.
- [`whrlpool.h`](https://github.com/flamingo-stack/meshagent/blob/main/openssl/include/openssl/whrlpool.h) — deprecated Whirlpool digest context and functions.

## Summary

Openssl Main Ssl is the secure-transport contract joining application code to OpenSSL's TLS, DTLS, and QUIC implementations. Its most important design distinction is between shared `SSL_CTX` policy and per-connection `SSL` state. Around that core, the module integrates cipher negotiation, certificate and trust validation, URI-based credential loading, session resumption, nonblocking transports, callbacks, diagnostics, and compatibility interfaces.

A maintainer working in this area should treat the public headers as an ABI boundary: preserve opaque-object lifetime rules, distinguish borrowed and owned references, check feature and deprecation guards, use `SSL_get_error()` for retryable operations, and keep certificate verification and diagnostic behavior explicit.
