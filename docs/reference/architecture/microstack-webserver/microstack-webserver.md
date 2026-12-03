# Microstack Webserver

The Microstack Webserver module provides the event-driven HTTP/1.1 server used by MeshAgent. It owns listening sockets, creates and tracks HTTP sessions, parses requests through the Microstack WebClient engine, dispatches requests to application callbacks, and sends buffered or streamed responses. The same session can be upgraded to a WebSocket connection or protected with TLS and HTTP Digest authentication.

The module is implemented by `microstack/ILibWebServer.h` and `microstack/ILibWebServer.c`. It is a transport-layer component built on the Microstack chain, parser, asynchronous server socket, asynchronous socket, WebClient, crypto, and remote logging facilities.

## Purpose And Scope

Microstack Webserver is responsible for:

- Creating an HTTP listener with a configurable port, connection limit, bind mode, and session callback.
- Representing each accepted connection as an `ILibWebServer_Session`.
- Translating raw socket data into HTTP headers and body buffers through the WebClient parser.
- Routing requests to a default receive callback or a registered virtual directory callback.
- Managing HTTP/1.0 close-delimited responses and HTTP/1.1 persistent, chunked responses.
- Supporting raw sends, packet sends, header and body streaming, asynchronous file streaming, pause and resume, and disconnect operations.
- Upgrading HTTP sessions to WebSockets, including frame parsing, masking, fragmentation, ping, pong, and close handling.
- Optionally enabling HTTPS and client-certificate verification when TLS support is compiled in.
- Providing Digest authentication helpers and cross-site request detection.

The module does not provide application routes by itself. Applications register callbacks and use the session APIs to decide how requests are authenticated, processed, and answered.

## Architecture Overview

```mermaid
flowchart LR
    Chain["Microstack Chain"] --> WebServer["Microstack Webserver"]
    WebServer --> AsyncServer["Async Server Socket"]
    AsyncServer --> Session["HTTP Session"]
    Session --> WebClient["WebClient Parser"]
    WebClient --> Dispatch["Request Dispatch"]
    Dispatch --> DefaultHandler["Session Receive Handler"]
    Dispatch --> VirtualDirectory["Virtual Directory Handler"]
    Session --> Response["HTTP Response Pipeline"]
    Response --> AsyncServer
    Session --> WebSocket["WebSocket Framing"]
    Session --> TLS["TLS Context"]
    WebServer --> Logging["Remote Logging"]
    WebClient --> Parsers["Microstack Parsers"]
    Response --> Crypto["Crypto Utilities"]
```

### Main Runtime Objects

`ILibWebServer_StateModule` is the server-level state object. It stores the chain link, underlying asynchronous server socket, lifetime timer, application user pointer, optional tag, virtual-directory table, Digest nonce duration, optional TLS state, and the new-session callback.

`ILibWebServer_Session` is the public session object supplied to application callbacks. It contains the transport metadata, receive, disconnect, and send-complete callbacks, application-owned user fields, certificate identity storage, receive-buffer state, and interruption state.

`ILibWebServer_Session_SystemData` is private per-session state allocated immediately after the public session structure. It connects the session to the asynchronous server socket and WebClient object, tracks request and response state, owns the reference counter and lock, stores virtual-directory routing state, and maintains WebSocket and Digest authentication state.

`ILibWebServer_VirDir_Data` stores a virtual-directory callback and its associated user pointer in the server's hash table.

## Request Lifecycle

A request moves through the following stages:

```mermaid
sequenceDiagram
    participant Client
    participant Socket as "Async Server Socket"
    participant Server as "Microstack Webserver"
    participant Parser as "WebClient Parser"
    participant Handler as "Application Handler"

    Client->>Socket: Connect and send HTTP request
    Socket->>Server: Create session and receive bytes
    Server->>Parser: Parse headers and body
    Parser-->>Server: Header, body buffer, and receive status
    Server->>Server: Validate host, classify WebSocket, and select route
    Server->>Handler: Invoke receive or virtual directory callback
    Handler->>Server: Send or stream response
    Server->>Socket: Queue response bytes
    Socket-->>Server: Send queue drained
    Server->>Server: Finish request and select close or keep-alive
    Server-->>Client: HTTP response
```

### Session Creation

`ILibWebServer_CreateEx` and `ILibWebServer_CreateEx2` allocate the server state, create an underlying `ILibAsyncServerSocket`, register the connection callbacks, attach the state object as the socket module tag, obtain the chain lifetime timer, and add the server to the chain. A port of zero delegates port selection to the underlying socket module.

When a connection arrives, `ILibWebServer_OnConnect` allocates the combined public and private session container, creates the WebClient data object, initializes the session lock and reference count, installs buffer-reallocation notifications, schedules an idle timeout, and invokes the configured `OnSession` callback.

### Request Parsing And Routing

`ILibWebServer_OnReceive` sends normal HTTP bytes to `ILibWebClient_OnData`. The parser reports malformed requests and invalid content lengths, which cause a `400 Bad Request` response and a close. Oversized headers can produce a `431 Header size too big` response. Configured maximum packet or header limits can also produce `413 Request Too Big` responses.

Once a complete request is available, `ILibWebServer_OnResponse`:

1. Exposes the body buffer and receive status on the session.
2. Removes the session's idle timer while a request is active.
3. Requires a `Host` header for HTTP versions newer than 1.0.
4. Detects an initial `Sec-WebSocket-Key` header.
5. Selects a registered virtual directory by the first path segment.
6. Invokes the selected virtual-directory callback or the session's default receive callback.
7. Pauses the WebClient parser if a complete request has not yet been answered.

Virtual-directory selection is cached for the current request. It is cleared when the response is completed, so the next request on a persistent connection is routed independently.

## Response Processing

### Packet And Raw Responses

`ILibWebServer_Send` serializes a `packetheader` and queues it through the asynchronous server socket. `ILibWebServer_Send_Raw` sends caller-provided bytes directly and accepts an ownership flag so buffers can be static, caller-owned, or transferred to the chain.

A completed send invokes the request-completion logic. The return status distinguishes complete sends, queued sends, invalid sessions, closed sockets, and sends that caused a disconnect.

### Streaming Responses

`ILibWebServer_StreamHeader` serializes a response header and automatically configures transfer behavior. For HTTP/1.1, it removes `Content-Length` and adds `Transfer-Encoding: chunked`. For HTTP/1.0, a missing content length causes the server to close the connection when the body is complete.

`ILibWebServer_StreamHeader_Raw` builds a status line and sends additional raw headers. It also adds chunked transfer encoding for HTTP/1.1 and validates or fragments long custom header input before transmission.

`ILibWebServer_StreamBody` sends an HTTP/1.1 chunk, its payload, and the terminating CRLF. A final `0` chunk completes the response unless the request is a `HEAD` request. HTTP/1.0 bodies are sent without chunk framing and rely on content length or connection close semantics.

`ILibWebServer_StreamFile` attaches an `OnSendOK` callback and reads the supplied file incrementally into the shared scratch buffer. It continues only when pending output has drained, which prevents an entire file from being buffered in memory.

### Persistent Connections And Completion

`ILibWebServer_RequestAnswered` examines the request version and `Connection` header. HTTP/1.1 requests remain persistent unless the client requests `Connection: close` or the server set a close override. Persistent sessions return to the WebClient parser and receive a new idle timer. Non-persistent sessions are disconnected through the chain lifetime mechanism.

`OnSendOK` completes deferred request processing and then forwards the notification to the application callback when the session remains valid.

## WebSocket Support

An application calls `ILibWebServer_UpgradeWebSocket` after validating the HTTP upgrade request. The module calculates the WebSocket accept value from the client key and the standard WebSocket GUID, sends a `101 Switching Protocols` response, preserves a copy of the upgrade request, and changes the session transport flags and send and close functions to WebSocket-aware implementations.

```mermaid
flowchart TD
    Request["HTTP Upgrade Request"] --> Validate["Read Sec-WebSocket-Key"]
    Validate --> Accept["Calculate SHA-1 Accept Value"]
    Accept --> Switching["Send 101 Switching Protocols"]
    Switching --> Mode["Switch Session Transport Mode"]
    Mode --> Frames["Parse WebSocket Frames"]
    Frames --> Data["Deliver Text or Binary Data"]
    Frames --> Control["Handle Ping, Pong, or Close"]
    Data --> Application["Application Receive Handler"]
    Application --> Send["Send Framed Response"]
```

Incoming frames are parsed by `ILibWebServer_ProcessWebSocketData`. Client masking keys are applied in place, payload lengths use the short, 16-bit extended, or 64-bit extended forms, and values too large for the implementation's signed 32-bit payload representation cause a disconnect.

Applications can either receive fragments directly or request automatic reassembly by passing a maximum reassembly buffer size. The module reports `REQUEST`, `TEXT`, `BINARY`, and continuation data types through `ILibWebServer_WebSocket_GetDataType`. `ILibWebServer_WebSocket_Send` creates frames, fragments large output, serializes concurrent sends under the session lock, and honors buffer ownership. Ping frames receive automatic pong responses, and close frames are echoed once before the session is disconnected.

## Security Features

### HTTPS And TLS

When TLS support is enabled, `ILibWebServer_EnableHTTPS` creates an OpenSSL server context, installs the leaf certificate and private key, optionally adds a non-leaf certificate, and configures the asynchronous server socket. If client certificates are requested, the module invokes the application verification callback with the verification result, certificate chain, and remote address.

`ILibWebServer_Session_SslGetCert` and `ILibWebServer_Session_SslGetCerts` expose the peer certificate and certificate chain for the active session. `ILibWebServer_SetTLS` supports installing an externally created TLS context, with optional TLS detection when that build feature is enabled.

The `util_cert` component is the certificate representation consumed by the HTTPS setup path. TLS transport behavior is supplied by the asynchronous server socket and crypto layers rather than implemented as a separate socket loop in this module.

### HTTP Digest Authentication

The Digest helpers parse the `Authorization` header into a temporary case-insensitive hash table, validate realm and time-limited nonce values, expose the username, and verify the response using MD5 calculations over the username, realm, password, method, URI, and nonce.

`ILibWebServer_Digest_SendUnauthorized` emits a `401 Unauthorized` response with a realm, generated nonce, opaque expiration value, and optional HTML body. Applications should call `ILibWebServer_Digest_IsAuthenticated` once per request, obtain the username with `ILibWebServer_Digest_GetUsername`, and validate the supplied password with `ILibWebServer_Digest_ValidatePassword`.

### Cross-Site Request Detection

`ILibWebServer_IsCrossSiteRequest` compares the host extracted from the `Host` header with the host extracted from `Origin`. It returns the origin when the values differ and `NULL` when no cross-site origin is detected or the relevant headers are absent.

## Flow Control And Lifetime

`ILibWebServer_Pause` and `ILibWebServer_Resume` delegate to the WebClient parser and control whether additional request bytes are consumed. Pausing is intended for receive or virtual-directory callbacks while application code waits for a resource or controls backpressure.

`ILibWebServer_Session_GetPendingBytesToSend` reports queued output. The session also exposes total-byte counters through the asynchronous server socket transport. `ILibWebServer_AddRef` and `ILibWebServer_Release` protect asynchronous work that retains a session beyond the callback that received it.

When a socket disconnects, `ILibWebServer_OnDisconnect` removes lifetime timers, reports a pending WebSocket request if needed, invokes the application disconnect callback, and releases the session. Final release destroys the WebClient object, Digest table, WebSocket fragment buffer, and saved upgrade packet.

## Public Component Inventory

The module's public and implementation components are grouped below.

### Session And Transport Types

- `ILibWebServer_Session`
- `ILibWebServer_Session_SystemData`
- `sockaddr`
- `sockaddr_in6`
- `ILibWebServer_StateModule`

### HTTP Parsing And Routing Types

- `packetheader`
- `packetheader_field_node`
- `parser_result`
- `parser_result_field`
- `ILibWebServer_VirDir_Data`

### Security And Certificate Types

- `util_cert`

These structures rely on parser and socket primitives from the Microstack Parsers, Async Server Socket, Async Socket, WebClient, and Crypto modules. The current module tree does not define child documentation modules for Microstack Webserver, so this document keeps the behavior and component relationships in one parent file.

## Operational Considerations

- Create the server while the Microstack chain is stopped, then add or register application handlers before starting the chain.
- Answer every complete HTTP request. The server pauses request parsing when a request has been received but no response method has been called.
- Use the returned send status and `OnSendOK` callback to handle backpressure and deferred output.
- Treat session user fields as application state and protect retained sessions with `ILibWebServer_AddRef` and `ILibWebServer_Release`.
- Do not send HTTP packet or streaming responses after upgrading a session to WebSocket; use the WebSocket send API instead.
- Configure a maximum WebSocket reassembly size when handlers need complete messages rather than fragments.
- Supply a content length for HTTP/1.0 responses when keeping the connection open is important; otherwise the module must close the connection to delimit the body.
- Enable TLS and client-certificate verification only with certificate material and verification policy appropriate for the deployment.
- Treat Digest authentication as a compatibility mechanism and use TLS when credentials and request contents require confidentiality.

## Summary

Microstack Webserver is the HTTP boundary between MeshAgent's event chain and application protocols. Its asynchronous socket integration provides connection management, the WebClient parser provides HTTP message handling, the session object provides callback and lifetime control, and the response pipeline implements HTTP persistence and streaming. Optional TLS, Digest authentication, WebSockets, virtual directories, and file streaming extend the same session model without requiring applications to manage raw sockets directly.
