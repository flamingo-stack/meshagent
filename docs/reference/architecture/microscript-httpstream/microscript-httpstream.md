# Microscript Httpstream

The Microscript Httpstream module provides the HTTP, HTTPS, HTTP-stream, connection-agent, server-response, incoming-message, and WebSocket-stream bindings exposed to the Duktape-based Microscript runtime. It adapts MicroStack sockets and the native web client and web server parsers into JavaScript-compatible event emitters and duplex streams.

The module is implemented in `microscript/ILibDuktape_HttpStream.c`. Its public surface is registered by `ILibDuktape_HttpStream_Init`, which installs the `http` and `https` module handlers.

## Responsibilities

- Create outbound HTTP and HTTPS requests from URI strings or option objects.
- Manage reusable connections through HTTP agents, request queues, socket pools, and keep-alive timers.
- Parse inbound HTTP messages and expose request or response bodies as readable streams.
- Create HTTP and HTTPS servers on top of the Microscript `net` and `tls` modules.
- Produce server responses with explicit or implicit headers, content lengths, chunked transfer encoding, and backpressure handling.
- Upgrade HTTP connections to WebSocket streams, including fragmentation, masking, control frames, and optional `permessage-deflate` compression.
- Provide HTTP Digest authentication helpers for challenges, nonce validation, username extraction, QOP inspection, and password verification.
- Keep Duktape callbacks on the correct MicroStack chain thread and preserve unconsumed parser bytes.

## Architecture Overview

The module is a bridge between JavaScript-facing objects and native transport components. Duktape objects hold pointers, buffers, and private association properties that connect requests, streams, sockets, agents, and responses without exposing native implementation details to scripts.

```mermaid
flowchart LR
    Script["Microscript Application"] --> Modules["http and https Module Bindings"]
    Modules --> Request["Client Request"]
    Modules --> Server["HTTP or HTTPS Server"]
    Modules --> WebSocket["WebSocket Stream"]
    Request --> Agent["Connection Agent"]
    Agent --> Socket["net or tls Socket"]
    Server --> Socket
    Socket --> HttpStream["HTTP Stream"]
    HttpStream --> WebClient["MicroStack Web Client Parser"]
    HttpStream --> EventEmitter["Duktape Event Emitter"]
    HttpStream --> Duplex["Duktape Duplex Streams"]
    WebSocket --> Duplex
```

## Runtime Integration

`ILibDuktape_HttpStream_Init` registers two module names:

- `http` is backed by the common HTTP implementation.
- `https` reuses the same implementation and sets the read-only `isHTTPS` property, causing TLS connections and HTTPS object identifiers to be selected.

The module exports the following constructors and helpers through the registered object:

| API | Purpose |
| --- | --- |
| `request` | Creates a client request from options or delegates URI input to `get`. |
| `get` | Creates a GET request and automatically calls `end`. |
| `createServer` | Creates an HTTP or HTTPS server backed by `net` or `tls`. |
| `createStream` | Creates a native HTTP parsing and streaming object. |
| `Agent` | Creates a connection pool and request scheduler. |
| `parseUri` | Converts a URI into request options. |
| `webSocketStream` | Creates paired encoded and decoded WebSocket streams. |
| `generateNonce` | Generates random text of a requested length within the scratch-buffer limit. |
| `resolve` | Evaluates a runtime resolver expression for the supplied name. |

## Core State Objects

### HTTP Stream Data

`ILibDuktape_HttpStream_Data` is the native state associated with an HTTP stream. It tracks:

- The owning duplex stream and current body stream.
- Bytes returned to the readable side with `unshift`.
- The native web-client data object and MicroStack chain.
- Whether the connection must close and whether a content length was specified.
- The maximum accepted header size, defaulting to 4096 bytes.
- An MD5 context and finalized entity digest for the current message body.

The HTTP stream also exposes a computed `connectionCloseSpecified` property and creates events for `end`, `error`, `parseError`, `continue`, `response`, `upgrade`, `checkContinue`, `checkExpectation`, `clientError`, `request`, `connect`, and `write`.

### Client Request Write State

`ILibDuktape_Http_ClientRequest_WriteData` stores the request body accumulated by the transform layer. It records whether headers have finished, whether a content length exists, whether a retry is needed, retry count, and the buffered body range. This state allows a failed socket to retry a request up to three times while reconstructing the headers and body framing.

### Server Response State

`ILibDuktape_HttpStream_ServerResponse_State` connects a JavaScript server response to its upstream writable stream. It records the Duktape context, chain, response object, native writable stream when available, implicit-header status, chunk support, and content-length status.

`ILibDuktape_HttpStream_ServerResponse_BufferedImplicit_State` temporarily owns response bytes when implicit headers must be generated on a different thread or before the first body write can proceed.

### WebSocket State

`ILibDuktape_WebSocket_State` owns two duplex streams:

- `encoded` carries WebSocket frames to and from the socket.
- `decoded` carries application payloads as text or binary data.

The state tracks masking, fragmentation, compression negotiation, close state, pause and resume behavior, compression counters, fragment buffers, and sent or received byte counters.

## Client Request Flow

A request accepts either a URI string or an option object. URI input is parsed into protocol, host, port, path, and method fields. Option input is normalized with a `Host` header and validated so an `Expect` header is accompanied by either `Content-Length` or `Transfer-Encoding`.

```mermaid
sequenceDiagram
    participant App as "Microscript Application"
    participant Http as "HTTP Binding"
    participant Agent as "Connection Agent"
    participant Socket as "net or tls Socket"
    participant Stream as "HTTP Stream"
    participant Parser as "MicroStack Web Client"
    App->>Http: "request(options) or get(uri)"
    Http->>Agent: "Select or queue connection"
    Agent->>Socket: "Create or reuse socket"
    Socket-->>Http: "connect or error"
    Http->>Stream: "Create HTTP stream"
    Http->>Stream: "Write request line and headers"
    Stream->>Parser: "Parse response bytes"
    Parser-->>Stream: "Response headers and body"
    Stream-->>App: "response, continue, upgrade, and end events"
```

### Request Header And Body Encoding

The request transform writes headers first. The first body write selects one of two framing modes:

- With a completed writer, it emits `Content-Length` and the body.
- With an open writer, it emits `Transfer-Encoding: chunked`, followed by hexadecimal chunk sizes, payloads, and terminators.

Subsequent writes are chunked when necessary. The transform also buffers body bytes so a premature socket close can reconstruct the request during retry.

### Connection Pooling And Retry

An agent derives a pool key from host, port, and local address. It maintains `freeSockets`, active `sockets`, and pending `requests` tables. A request reuses a free socket when possible, otherwise it queues and creates a socket if `maxSockets` permits.

When a socket closes before the response is complete, the request is placed back at the front of its queue. Its body buffer and framing state are reset for replay. After three failed attempts, the request emits an `error` event with a too-many-failed-attempts failure.

A completed response returns a reusable socket to the agent unless the response or protocol requires connection closure. `keepAliveMsecs` controls idle socket expiration, while `keepAlive` determines whether the socket is retained.

## Server Flow

`createServer` creates a JavaScript server object and a native `net` or `tls` server. The native server connection callback creates a server-mode HTTP stream, pipes socket bytes into it, and forwards lifecycle events such as `request`, `connect`, `upgrade`, `clientError`, `checkContinue`, and `checkExpectation`.

```mermaid
flowchart TD
    Listen["server.listen(options)"] --> Native["net or tls Server"]
    Native --> Connection["Incoming Socket"]
    Connection --> HttpStream["Server HTTP Stream"]
    HttpStream --> Parse["Parse Request Headers"]
    Parse --> Request["Incoming Message"]
    Parse --> Response["Server Response"]
    Request --> Body["Readable Request Body"]
    Response --> Headers["writeHead or Implicit Headers"]
    Headers --> Write["Writable Response Body"]
    Write --> Chunk["Content-Length or Chunked Encoding"]
    Chunk --> Socket["Socket"]
```

The server supports `listen`, `address`, `setTimeout`, and `close`. `setTimeout` defaults to 120000 milliseconds. If a timeout callback is not supplied, the timed-out socket is ended; otherwise the callback receives the socket and must decide how to handle it.

## Incoming Messages

`ILibDuktape_HttpStream_IncomingMessage_PUSH` exposes a parsed native header as a JavaScript incoming-message object. It supplies:

- `headers`, copied from native header fields.
- `httpVersion`.
- `method` and `url` for requests, or `statusCode` and `statusMessage` for responses.
- A read-only `socket` property.
- Digest authentication methods.
- A body stream associated with the current HTTP stream.

The body stream supports pause, resume, and unshift integration. If the application unshifts bytes, the parser advances by the number of bytes accepted so those bytes are not processed twice.

## Server Response Semantics

A response starts in implicit-header mode with status `200 OK`. Applications may configure headers with `setHeader` and `removeHeader`, or send explicit headers with `writeHead`.

The first body write causes implicit headers to be generated. If the upstream protocol supports chunking and no content length was supplied, body writes are encoded as chunks. HTTP/1.0 responses do not use chunked encoding; the connection is ended when the response finishes.

Backpressure is propagated through native writable callbacks or JavaScript `drain` events. When a write cannot complete immediately, the module switches back to the Duktape event loop and marks the writable stream ready only after the destination drains.

Ending a response sends a zero-size chunk when chunked encoding is active. Otherwise it closes the upstream stream when required. The HTTP stream and body state are then reset so a keep-alive connection can process another message.

## HTTP Event And Error Handling

The parser reports malformed or unsafe input through `parseError`:

| Condition | Status supplied to the handler |
| --- | --- |
| Header size reaches the configured limit before completion | `431 Headers too large` |
| Invalid request syntax | `400 Bad Request` |
| Invalid content length | `400 Invalid content-length specified` |

If a server receives `Expect: 100-Continue`, it emits `checkContinue` when a listener exists. Without a listener, it automatically sends `100 Continue` and proceeds as a normal request. Upgrade and CONNECT requests require an appropriate listener; otherwise the module schedules a forced disconnect.

Client responses emit `continue` for status 100, `upgrade` for status 101, and `response` for ordinary status codes. Response bodies are delivered through readable streams and are ended when the native web client reports completion.

## WebSocket Upgrades

### Client Upgrade

For `ws:` and `wss:` requests, the module adds the WebSocket upgrade headers, including a random `Sec-WebSocket-Key`, WebSocket version 13, and optional `permessage-deflate` negotiation. After a valid upgrade response, it detaches the HTTP stream from the readable pipeline, creates a WebSocket stream, and emits `upgrade` on the client request.

### Server Upgrade

For an HTTP request containing an `Upgrade` header, the server emits `upgrade` with an incoming message, server response, and socket. The `upgradeWebSocket` helper validates the request key flow by generating `Sec-WebSocket-Accept` from the WebSocket GUID, writes the 101 response, and attaches the encoded WebSocket stream to the socket.

### Frame Processing

The encoded stream parses frame headers, extended payload lengths, masking keys, RSV flags, opcodes, and fragmentation. It rejects reserved flags unless compression was negotiated and rejects payload lengths that cannot fit the implementation's signed 32-bit limit.

Data frames are forwarded directly when complete or accumulated in a growable fragment buffer until FIN is received. Control frames have dedicated behavior:

- Close ends the decoded stream and initiates stream cleanup.
- Ping emits `ping` and sends a Pong frame.
- Pong emits `pong`.

The decoded stream writes application data as text or binary frames and sends a Close frame when ended. Server output is unmasked, while client output is masked as required by WebSocket framing rules.

### Compression And Metrics

When `permessage-deflate` is enabled, payloads above the configured threshold may be compressed. The state uses skip counters to avoid repeatedly attempting compression for data that does not compress effectively. Incoming compressed frames are passed through a decompressor configured for raw WebSocket deflate data.

The decoded stream exposes counters for uncompressed and actual bytes sent or received, plus send and receive compression ratios. Counters are returned through the runtime big-number helper to preserve 64-bit values.

## Digest Authentication

Server responses can call `Digest_writeUnauthorized` to create a 401 response with a realm, expiring nonce, opaque value, optional QOP, and optional HTML body. Nonces incorporate expiration and the HTTP object identity and are protected with an MD5-derived value.

Incoming messages expose:

- `Digest_IsAuthenticated(realm)` to validate realm, opaque expiration, and nonce.
- `Digest_GetUsername()` to extract the username.
- `Digest_GetQOP()` to retrieve the negotiated quality-of-protection value.
- `Digest_ValidatePassword(password)` to calculate and compare the RFC 7616 digest response, including `auth-int` entity-body hashing.

The entity body MD5 is updated while bytes are delivered and is available through the incoming message `md5` property.

## Threading And Buffering

Native callbacks can arrive off the Duktape chain thread. The module therefore:

1. Copies incoming bytes when a context switch is required.
2. Schedules JavaScript event dispatch with `Duktape_RunOnEventLoop`.
3. Uses `DynamicBuffer` to accumulate parser input when a native callback is outside the chain thread.
4. Unshifts parser bytes that belong to the next protocol layer or message.
5. Defers stream readiness until native or JavaScript destinations signal drain.

This design prevents JavaScript heap access from arbitrary native threads while preserving byte ordering and stream backpressure.

## Lifecycle And Cleanup

Finalizers remove private associations and destroy native web-client state. HTTP response finalization detaches the response from its HTTP stream. WebSocket finalization unpipes the encoded stream and removes encoded and decoded associations. Agent socket cleanup removes closed sockets from active and free tables and starts queued requests when capacity becomes available.

Applications should end or abort requests explicitly, consume or end response bodies, and remove long-lived listeners when a connection is no longer needed. The module's infrastructure listeners perform additional cleanup for socket closure, response completion, stream unpipe, and object finalization.

## Operational Considerations

- Keep header sizes within the 4096-byte default unless the native structure is configured differently.
- Supply `Content-Length` when a request body must not be chunked or when using `Expect`.
- Treat `upgrade`, `connect`, and `clientError` as explicit protocol paths rather than ordinary request handling.
- Configure agent limits for the target workload; the default maximum socket count is one and the default maximum free-socket count is 32.
- Use HTTPS or WSS options when transport confidentiality and peer verification are required; the module selects `tls` for `https:` and `wss:` protocols.
- Avoid assuming that a response body is complete until its readable stream emits its terminal event.
- Account for WebSocket compression CPU cost and inspect actual versus uncompressed byte counters when tuning thresholds.

## Component Relationship Summary

```mermaid
flowchart TD
    HttpData["HttpStream Data"] --> Duplex["Duplex Stream"]
    HttpData --> WebClient["ILibWebClient Data Object"]
    Duplex --> Readable["Readable Body Stream"]
    Duplex --> Writable["Writable Request or Response Stream"]
    ClientState["Client Request Write Data"] --> Transform["Request Transform"]
    Transform --> Agent["HTTP Agent"]
    Agent --> Socket["Native Socket"]
    ResponseState["Server Response State"] --> Writable
    WebState["WebSocket State"] --> Encoded["Encoded Stream"]
    WebState --> Decoded["Decoded Stream"]
    Encoded --> Socket
    Incoming["Incoming Message"] --> Readable
    Incoming --> Digest["Digest Helpers"]
```

## Source Scope

The documented behavior is derived from the provided core component set in `microscript/ILibDuktape_HttpStream.c`, including `ILibDuktape_HttpStream_Data`, request and response state structures, `ILibDuktape_Http_Server`, `ILibDuktape_WebSocket_State`, the stream adapters, the agent implementation, incoming-message helpers, and module registration functions.