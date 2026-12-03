# Microstack Webclient

The Microstack Webclient module is the asynchronous HTTP and WebSocket client layer in MeshAgent's MicroStack networking stack. It turns HTTP requests into queued, non-blocking socket operations, manages reusable connections, parses response headers and bodies, and reports progress through callbacks. The same state machinery also supports streamed request bodies, HTTPS, proxy routing when compiled with proxy support, HTTP Digest authentication, range parsing, and WebSocket upgrades.

The implementation is provided by `microstack/ILibWebClient.c` and its public declarations are in `microstack/ILibWebClient.h`.

## Module Role

Microstack Webclient sits between application code and the lower-level asynchronous networking modules. Applications submit a packet or raw HTTP buffers to a request manager and receive an opaque request token. The module schedules the request on a socket pool, associates it with a per-connection state object, parses incoming bytes, and invokes the application's response callback as data becomes available.

The module is designed for an event-driven chain rather than a blocking call stack. `ILibCreateWebClient` adds the manager to an existing chain, and the manager's pre-select handler assigns queued sessions to available asynchronous sockets.

## Architecture Overview

```mermaid
flowchart LR
    App["Application"] --> Manager["ILibWebClient Manager"]
    Manager --> Queue["Backlog And Request Queues"]
    Manager --> Pool["Async Socket Pool"]
    Pool --> Parser["HTTP Header And Body Parser"]
    Parser --> Callback["OnResponse Callback"]
    Parser --> Stream["Chunked Or Streamed Body Handling"]
    Pool --> TLS["Optional TLS Context"]
    Pool --> WebSocket["Optional WebSocket Framing"]
    Queue --> Reuse["Idle Connection Reuse"]
    Reuse --> Pool
```

## Core Data Model

### `ILibWebClientManager`

`ILibWebClientManager` is the module-wide coordinator. It owns:

- The chain link used for destruction and pre-select processing.
- A pool of asynchronous socket modules and its configured pool size.
- The backlog queue for sessions waiting for a socket.
- The data table that maps a remote endpoint and connection index to a client state object.
- The idle table used to retain reusable connections temporarily.
- A timer, idle-session count, and queue spin lock.
- The maximum number of concurrent connections permitted for one server.
- Optional TLS state and HTTPS verification callbacks.

The manager also stores an opaque application value set with `ILibWebClient_SetUser` and retrieved with `ILibWebClient_GetUser`.

### `ILibWebClientDataObject`

`ILibWebClientDataObject` represents one logical client connection or server-side web session. It tracks the remote and local addresses, socket, request queue, parser state, connection lifecycle flags, response headers, content-length accounting, chunked-transfer state, pause state, and optional TLS or WebSocket information.

The object distinguishes ordinary HTTP clients from server-created objects with its `Server` field. It also records whether a connection is idle, closing, orphaned after a WebSocket upgrade, or waiting for a close-delimited body.

### `ILibWebRequest`

`ILibWebRequest` is the queued request record. It stores one or two outbound buffers, their lengths and memory-ownership flags, user callback objects, connection callbacks, the response callback, and the request token. Streamed requests additionally carry `ILibWebClient_StreamedRequestState` and may accumulate outbound chunks in `ILibWebRequest_buffer` until a socket is available.

### `ILibWebClient_PipelineRequestToken`

The request token connects public request operations to their owning request and connection. It contains the associated `ILibWebClientDataObject`, timer, WebSocket handshake information, host storage, and the parent `ILibWebRequest`. Applications use the token to cancel a request, obtain its state object, update user objects, configure HTTPS or SNI, and register connection handlers.

### `ILibWebClient_ChunkData`

`ILibWebClient_ChunkData` is the incremental state machine for HTTP chunked transfer encoding. It tracks the current chunk phase, decoded bytes, buffer growth, unread offsets, remaining bytes, and completion. The phases represented by the implementation are chunk header, chunk data, post-data delimiter, and trailer or completion processing.

### `ILibWebClient_StreamedRequestState`

This state holds the outbound streaming queue, the `OnSendOK` callback, cancellation and completion flags, and optional idle-send timeout configuration. It allows callers to submit request-body pieces after the request headers have been queued.

### `ILibWebClient_WebSocketState`

After a successful HTTP 101 handshake, this state stores fragmentation flags, the current data-frame type, an optional reassembly buffer and its maximum size, ping and pong handlers, and the WebSocket send-completion callback.

## Request Lifecycle

```mermaid
sequenceDiagram
    participant App as Application
    participant Wcm as Webclient Manager
    participant Sock as Async Socket
    participant Peer as HTTP Peer

    App->>Wcm: Create manager and queue request
    Wcm->>Wcm: Select or create connection state
    Wcm->>Sock: Assign available pooled socket
    Sock->>Peer: Send HTTP headers and optional body
    Peer-->>Sock: Return headers and response bytes
    Sock->>Wcm: Dispatch OnData
    Wcm->>App: Invoke OnResponse with progress
    Wcm->>Wcm: Finish request and reuse or close connection
```

### 1. Manager Creation

`ILibCreateWebClient` requires a non-null chain and a socket pool size. It creates the manager, initializes its queues and hash tables, registers chain callbacks, creates asynchronous sockets, and registers a buffer-reallocation notification callback. The manager is ready to accept requests once the chain is running.

`ILibCreateWebClientEx` creates a server-side state object around an existing socket and response callback. This path is used when the web client parser is shared with server-side handling.

### 2. Request Submission

The normal entry points are:

- `ILibWebClient_PipelineRequest` for a parsed `packetheader`.
- `ILibWebClient_PipelineRequestEx` for caller-provided header and body buffers.
- `ILibWebClient_PipelineStreamedRequest` for a chunked request whose body is supplied incrementally.

A request is identified by a compact endpoint token derived from the remote address and a connection index. If a suitable connection already exists, the request is appended to that connection's queue. Otherwise, a new connection state is added to the manager's data table and placed on the backlog queue.

When multiple connections per server are enabled with `ILibWebClient_SetMaxConcurrentSessionsToServer`, the manager selects a free connection slot or the connection with the shortest request queue.

### 3. Connection Scheduling

`ILibWebClient_PreProcess` runs as part of the chain's event cycle. It takes queued connection states from the backlog and assigns them to free sockets. With `MICROSTACK_PROXY`, the scheduler can connect directly or use the configured proxy endpoint and credentials. When TLS is enabled and the request is marked for HTTPS, the socket receives the configured SSL context and SNI host.

`ILibWebClient_OnConnect` records the socket descriptor, invokes the request's connection callback, sends the initial buffers, and starts streamed-send handling when applicable. A failed connection is removed from the active tables and the associated state is destroyed after the retry path has been evaluated.

### 4. HTTP Parsing

`ILibWebClient_OnData` is the main receive callback. It processes bytes in the following order:

1. Locate the header terminator.
2. Parse the header with the parser support supplied by `ILibParsers`.
3. Determine body framing from `Content-Length`, `Transfer-Encoding: chunked`, `Connection: close`, HTTP version, status code, and request type.
4. Deliver complete or partial body data through `ILibWebClient_OnResponse`.
5. Preserve parser state when the receive buffer ends in the middle of a header or body.
6. Finish the request and either reuse the connection or close it.

The parser recognizes bodyless responses such as status 204 and 304, informational responses, HEAD requests, and close-delimited bodies. It returns `ILibWebClient_DataResults_InvalidRequest` for an invalid server-side response direction and `ILibWebClient_DataResults_InvalidContentLength` for a negative content length.

Response callbacks receive an `ILibWebClient_ReceiveStatus` value. `MoreDataToBeReceived` indicates an incomplete body, `Complete` indicates the final body delivery, `Connection_Established` reports an informational or upgrade establishment event, and `Partial` or `LastPartial` are used for WebSocket fragments.

### 5. Response Completion And Reuse

`ILibWebClient_FinishedResponse` removes the completed request from its connection queue, releases its buffers and token, and schedules an idle timer when no requests remain. Persistent connections may immediately send the next queued request. Connections that specify close semantics or do not support persistence are disconnected.

After `HTTP_SESSION_IDLE_TIMEOUT`, an unused connection is moved into the idle table or evicted when the idle limit is exceeded. A later request can remove an idle state from that table and reuse it.

### 6. Disconnect And Cleanup

`ILibWebClient_OnDisconnectSink` handles remote closes, close-delimited response completion, pending-request retry, and disconnect callbacks. `ILibWebClient_CancelRequest` removes a selected request and interrupts the active socket when the canceled request is at the head of the queue. `ILibWebClient_DeleteRequests` removes all requests associated with an endpoint.

`ILibWebClient_DestroyWebRequest` releases request buffers, streamed queues, timers, and token memory. `ILibWebClient_DestroyWebClientDataObject` releases connection-level parser and request-queue state. `ILibDestroyWebClient` releases manager tables, sockets, queues, and the optional TLS context.

## Streaming Request Bodies

`ILibWebClient_PipelineStreamedRequest` adds `Transfer-Encoding: chunked` and returns a request token. The caller sends body pieces with `ILibWebClient_StreamRequestBody`.

Each non-empty body piece is encoded as:

```text
hexadecimal-length CRLF
body-bytes CRLF
```

Passing a nonzero `done` value appends the terminating zero-length chunk. If a connection is not ready, or another request is ahead of the streamed request, encoded pieces are buffered in `ILibWebRequest_buffer`. `ILibWebClient_OnSendOK` notifies the caller when queued writes have completed and when more streamed data can be submitted.

The callback's pause flag provides receive-side flow control. `ILibWebClient_Pause` marks the state paused, while `ILibWebClient_Resume` clears the flag and resumes the underlying socket.

## WebSocket Support

WebSocket support begins with `ILibWebClient_AddWebSocketRequestHeaders`, which adds the Upgrade headers and stores the requested reassembly size and send callback in the packet stash. `ILibWebClient_PipelineRequest` recognizes the WebSocket key, computes the expected accept value, and retains handshake state in the request token.

A successful HTTP 101 response changes the connection into WebSocket mode. The connection becomes an orphan of the ordinary HTTP endpoint table so that future HTTP requests do not reuse it. `ILibWebClient_ProcessWebSocketData` then parses frame length, masking, opcodes, fragmentation, close frames, ping frames, and pong frames.

Applications send text, binary, ping, and pong frames through `ILibWebClient_WebSocket_Send` or the ping and pong convenience macros. Outbound payloads are framed, masked, split at `WEBSOCKET_MAX_OUTPUT_FRAMESIZE`, and sent under the socket spin lock. Applications can either receive fragments directly or request automatic reassembly up to the configured maximum buffer size.

## HTTPS And TLS

TLS support is compiled out when `MICROSTACK_NOTLS` is defined. Otherwise, callers can:

- Supply an existing context with `ILibWebClient_SetTLS`.
- Create and configure a client context with `ILibWebClient_EnableHTTPS`.
- Replace certificate verification with `ILibWebClient_SetCertVerify`.
- Mark an individual request for HTTPS with `ILibWebClient_Request_SetHTTPS`.
- Set the TLS Server Name Indication value with `ILibWebClient_Request_SetSNI`.
- Inspect peer certificates through `ILibWebClient_SslGetCert` and `ILibWebClient_SslGetCerts`.

The HTTPS verification callback receives the request token, verification result, certificate chain, and remote address. Mesh-specific certificate metadata is exposed through the certificate-hash accessors on the state object.

## Authentication And Proxy Features

The module supports HTTP Digest authentication helpers. `ILibWebClient_Digest_NeedAuthenticate` detects a 401 response with a `WWW-Authenticate` header, `ILibWebClient_Digest_GetRealm` extracts the realm, and `ILibWebClient_GenerateAuthenticationHeader` creates an Authorization header using the server challenge and supplied credentials.

When compiled with `MICROSTACK_PROXY`, `ILibWebClient_SetProxy`, `ILibWebClient_SetProxy2`, and `ILibWebClient_SetProxyEx` configure the proxy address, optional credentials, and optional remote host and port representation. The scheduler applies these settings when opening the connection.

## Range And Content-Range Helpers

`ILibWebClient_Parse_Range` parses byte range requests and returns a start offset and length relative to a known total length. It distinguishes valid ranges, malformed requests, and ranges outside the available content.

`ILibWebClient_Parse_ContentRange` parses a response value in the form `bytes start-end/total`. It returns negative values for all outputs when the input is malformed or uses an unsupported wildcard total.

## Concurrency And Ownership

The manager protects connection tables and request queues with `ILibSpinLock`. Queue operations, connection reuse, cancellation, and request completion must therefore remain consistent with the chain thread and the module's callback model.

Request buffers carry explicit memory-ownership flags. The module copies user-owned buffers when necessary so queued operations remain valid after the caller returns. Buffers marked as chain-owned are released during request destruction. Applications must not reuse or free a buffer in a way that conflicts with the ownership value passed to the request API.

Response body buffers are transient unless the callback copies them. The callback's begin pointer indicates how much data it consumed, and the pause output can stop further reads while the application drains or processes retained data.

## Operational Constants

| Constant | Meaning |
| --- | --- |
| `INITIAL_BUFFER_SIZE` | Initial asynchronous receive-buffer size, 65,535 bytes. |
| `HTTP_SESSION_IDLE_TIMEOUT` | Idle connection retention timeout, 10 seconds. |
| `HTTP_CONNECT_RETRY_COUNT` | Declared connection retry count used by the connection retry design. |
| `HTTP_MAX_HEADER_SIZE` | Public maximum-header constant, 4,096 bytes. |
| `WEBSOCKET_MAX_OUTPUT_FRAMESIZE` | Maximum payload segment emitted by one WebSocket send loop, 4,096 bytes. |
| `WEBCLIENT_DESTROYED` | Interrupt code indicating that the client object was destroyed. |
| `WEBCLIENT_DELETED` | Interrupt code indicating that requests were deleted explicitly. |

## Integration Boundaries

Microstack Webclient relies on the following capabilities visible in the source:

- `ILibAsyncSocket` supplies pooled sockets, connection callbacks, asynchronous sends, timeouts, pause and resume, TLS attachment, and buffer-reallocation notifications.
- `ILibParsers` supplies HTTP packet representation, header parsing, queues, hash trees, timers, and chain integration.
- `ILibCrypto` supplies hashing, random values, Base64 encoding, certificate helpers, and authentication support.
- `ILibWebServer` supplies shared WebSocket header creation and Digest challenge parsing.
- `ILibRemoteLogging` reports TLS and proxy configuration failures through the chain logger.

## Failure And Edge-Case Behavior

Important behaviors for maintainers include:

- A response may be delivered in multiple callbacks, including when headers and body bytes arrive in the same socket buffer.
- A response without a content length may be completed only when the peer closes the connection.
- A request cancellation can close and recreate a connection because the underlying protocol does not provide a general per-request interrupt for an in-flight HTTP exchange.
- WebSocket frames larger than the configured reassembly limit are exposed as partial data rather than being allowed to grow without bound.
- A malformed or oversized HTTP header is not treated as a normal successful response; the receive path reports an appropriate data result or limits parsing according to the configured header-size policy.
- Destruction drains pending requests and reports an interrupted completion to their response callbacks before releasing request state.

## Recommended Usage Sequence

1. Add an event chain and create an `ILibWebClient` manager with a socket-pool size appropriate for expected concurrency.
2. Build an HTTP packet with the parser APIs or prepare owned header and body buffers.
3. Queue the request and retain its request token while the operation is active.
4. Implement `ILibWebClient_OnResponse` to consume body bytes, inspect headers, and honor the pause flag.
5. Use streamed-request APIs for large or incrementally produced bodies.
6. Configure HTTPS, proxy, Digest authentication, or WebSocket options before the connection is established.
7. Cancel individual requests with their tokens, or delete all requests for an endpoint when shutting down a target session.
8. Destroy the manager only as part of chain teardown so queued callbacks and socket resources are released in the expected order.
