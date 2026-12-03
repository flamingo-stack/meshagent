# Microstack Asyncserversocket

## Purpose

The Microstack Asyncserversocket module provides event-driven TCP server functionality for the MicroStack chain. It creates a non-blocking listening socket, accepts inbound connections, assigns each connection an `ILibAsyncSocket` session from a bounded socket pool, and exposes callbacks for connection lifecycle, received data, interrupted sessions, and completed asynchronous sends.

The module supports IPv4, IPv6, and, on POSIX platforms, Unix-domain stream sockets. Optional TLS integration allows accepted sessions to be upgraded through an OpenSSL server context. The module is implemented by the `meshagent.microstack.ILibAsyncServerSocket` components in `microstack/ILibAsyncServerSocket.c` and `microstack/ILibAsyncServerSocket.h`.

## Architectural Role

Microstack Asyncserversocket is a server-side adapter around the asynchronous socket and chain primitives. The server owns the listening socket and a fixed-size pool of connection modules, while the underlying asynchronous socket implementation owns per-connection I/O state and send buffering.

```mermaid
flowchart LR
    Chain["MicroStack Chain"] --> Server["ILibAsyncServerSocketModule"]
    Server --> Listener["Non-Blocking Listen Socket"]
    Server --> Pool["Connection Socket Pool"]
    Pool --> AsyncSocket["ILibAsyncSocket Session"]
    AsyncSocket --> Receive["OnReceive Callback"]
    AsyncSocket --> Lifecycle["Connect, Disconnect, Interrupt, SendOK"]
    Server --> Address["IPv4, IPv6, or Unix Address"]
    Server --> TLS["Optional TLS Context"]
```

### Main Components

| Component | Responsibility |
| --- | --- |
| `meshagent.microstack.ILibAsyncServerSocket::ILibAsyncServerSocketModule` | Stores the chain link, listener, connection capacity, socket pool, address state, callback functions, tags, and optional TLS configuration. |
| `meshagent.microstack.ILibAsyncServerSocket::ILibAsyncServerSocket_Data` | Associates one accepted connection with its parent server, user state, and buffer-reallocation callback. |
| `meshagent.microstack.ILibAsyncServerSocket::sockaddr` | Generic socket-address representation used by the public address APIs and platform socket calls. |
| `meshagent.microstack.ILibAsyncServerSocket::sockaddr_in` | IPv4 address representation used when binding or querying an IPv4 listener. |
| `meshagent.microstack.ILibAsyncServerSocket::sockaddr_in6` | IPv6 address representation used for IPv6 listeners and dual-stack setup. |
| `meshagent.microstack.ILibAsyncServerSocket::sockaddr_un` | POSIX Unix-domain address representation for local IPC sockets. |

## Lifecycle And Event Processing

The server module is added to an existing chain during construction. Its chain handlers participate in the chain's select loop: `PreSelect` adds the listener to the read set only when a connection slot is available, and `PostSelect` accepts pending connections and assigns them to the first free session module.

```mermaid
sequenceDiagram
    participant App as "Application"
    participant Server as "Async Server"
    participant Chain as "MicroStack Chain"
    participant Socket as "Async Socket Session"

    App->>Server: Create module and register callbacks
    Server->>Chain: Add server and connection modules
    Chain->>Server: PreSelect
    Server->>Chain: Add listener when capacity exists
    Chain->>Server: PostSelect after listener readiness
    Server->>Server: Accept connection and configure non-blocking mode
    Server->>Socket: Assign accepted descriptor
    Socket-->>App: OnConnect or OnSSL callback
    Socket-->>App: OnReceive for incoming bytes
    Socket-->>App: OnSendOK when queued data drains
    Socket-->>App: OnDisconnect on termination
```

### Construction

The primary constructor is the `ILibCreateAsyncServerSocketModule` macro, which expands to `ILibCreateAsyncServerSocketModuleWithMemory`. Construction performs the following operations:

1. Selects an IPv6 any or loopback address when IPv6 is available, unless IPv4 loopback preference is requested. Otherwise, it prepares an IPv4 address.
2. Allocates the server module and an array sized by `MaxConnections`.
3. Creates and binds the listening socket.
4. Enables dual-stack IPv4 behavior for an IPv6 socket when supported by the platform configuration.
5. Applies platform-specific address reuse or exclusive-address options.
6. Creates one asynchronous socket module for every connection slot.
7. Registers the server's internal receive, connect, disconnect, send-complete, interrupt, and buffer-reallocation sinks.
8. Makes the listener non-blocking, starts listening, labels its chain metadata as `ILibAsyncServerSocket`, and adds it to the chain.

`PortNumber` may be zero, in which case the operating system selects an available port. The selected value can be retrieved with `ILibAsyncServerSocket_GetPortNumber`.

### Accepting Connections

When the listener is readable, `ILibAsyncServerSocket_PostSelect` calls `accept` into a `sockaddr_in6`-sized address buffer. The accepted descriptor is made non-blocking and installed into an available asynchronous socket session. The session receives the remote address through the underlying async socket API.

The listener is excluded from the read set when every session slot is occupied. This provides a bounded connection policy without accepting more descriptors than the configured pool can represent.

### Receiving Data

The internal `ILibAsyncServerSocket_OnData` sink forwards the receive buffer and cursor positions to the application `OnReceive` callback. The callback controls stream consumption by advancing `p_beginPointer`; unconsumed bytes remain available for a later invocation. The callback can also set `PAUSE` to control whether more network data should be read.

If the connection is freed during callback processing, the adapter advances the outer buffer cursor to `endPointer`. Otherwise, it preserves the cursor returned by the application. This allows parsers to consume complete messages while retaining partial frames in the asynchronous socket buffer.

### Connection Termination

The disconnect sink forwards the connection token and user object to `OnDisconnect`, then releases the per-connection `ILibAsyncServerSocket_Data` association when the underlying socket no longer has a user object. Interrupts caused by chain shutdown are routed through `OnInterrupt` and use the same per-connection state.

A failed TLS connection is handled by the internal connect sink. The associated connection data is freed when the underlying connection reports failure. For a successful connection, the application `OnConnect` callback is invoked.

## Public API Surface

### Server Creation

`ILibCreateAsyncServerSocketModuleWithMemory` creates an Internet-domain listener using a port and loopback policy. Its parameters include the parent chain, maximum simultaneous connections, initial receive-buffer size, and the five main event callbacks.

`ILibCreateAsyncServerSocketModuleWithMemoryExMOD` accepts a caller-provided `struct sockaddr`, which enables explicit IPv4, IPv6, and POSIX Unix-domain binding. Its `mod` argument is used as the Unix-domain socket file mode on POSIX systems. Unix-domain sockets are not supported by the Windows path in this implementation.

The `ServerUserMappedMemorySize` and `SessionUserMappedMemorySize` parameters reserve caller-associated memory alongside the server and session allocations. The convenience macros pass zero for both values.

### Event Callbacks

The header defines these callback types:

- `ILibAsyncServerSocket_OnConnect` receives a server module, connection token, and writable user pointer for initializing per-session state.
- `ILibAsyncServerSocket_OnDisconnect` receives the connection's user object after normal termination.
- `ILibAsyncServerSocket_OnReceive` receives the byte buffer, begin and end cursors, interrupt callback pointer, user pointer, and pause flag.
- `ILibAsyncServerSocket_OnInterrupt` reports interruption, including chain-stop behavior.
- `ILibAsyncServerSocket_OnSendOK` reports that previously queued send data has completed.
- `ILibAsyncServerSocket_BufferReAllocated` reports that a receive buffer moved and provides the offset needed to adjust retained pointers.

A typical callback registration shape is shown below. The callback bodies are application-specific.

```c
ILibAsyncServerSocket_ServerModule server =
    ILibCreateAsyncServerSocketModule(
        chain,
        32,
        0,
        4096,
        0,
        OnConnect,
        OnDisconnect,
        OnReceive,
        OnInterrupt,
        OnSendOK);
```

### Connection Operations

The following macros delegate directly to the corresponding asynchronous socket operations:

- `ILibAsyncServerSocket_Send` queues bytes for a connection.
- `ILibAsyncServerSocket_Disconnect` closes a connection.
- `ILibAsyncServerSocket_GetPendingBytesToSend` returns queued outbound bytes.
- `ILibAsyncServerSocket_GetTotalBytesSent` returns the cumulative send count.
- `ILibAsyncServerSocket_ResetTotalBytesSent` resets that count.

`OnSendOK` is relevant when a send operation cannot complete immediately and returns a pending status. It should be used to resume application-level output after the underlying send queue drains.

### Server State And Introspection

`ILibAsyncServerSocket_GetConnections` enumerates connected sessions into a caller-provided array. If the array is null or smaller than the configured capacity, the function returns the required maximum capacity instead of enumerating.

`ILibAsyncServerSocket_GetUser` retrieves the user object associated with a connection. `ILibAsyncServerSocket_GetTag` and `ILibAsyncServerSocket_GetTag2` access server-level pointer and integer tags, respectively.

`ILibAsyncServerSocket_GetLocal` calls `getsockname` to return the bound address. `ILibAsyncServerSocket_GetPortNumber` returns the selected TCP port; Unix-domain listeners do not have a meaningful TCP port.

### Listening Control

`ILibAsyncServerSocket_StopListening` schedules listener closure on the MicroStack thread and rejects new connection requests while leaving the server and session modules available. `ILibAsyncServerSocket_ResumeListening` recreates and binds the listener using the original address policy and port configuration.

Both operations marshal their work through the chain thread, so callers do not directly manipulate the listening descriptor from an arbitrary thread.

### TLS Integration

When TLS support is compiled in, `ILibAsyncServerSocket_SetSSL_CTX` attaches an OpenSSL `SSL_CTX` to the server. Each accepted session receives server-mode TLS configuration. `ILibAsyncServerSocket_SSL_SetSink` registers an `OnSSL` callback that is notified with the connection token, SSL object, and writable user pointer.

`ILibAsyncServerSocket_GetSSL_CTX` returns the configured server context, while `ILibAsyncServerSocket_GetSSL` returns the SSL object for a connection. When TLS detection support is enabled, the server can select a mode that detects TLS during session setup.

## Addressing And Platform Behavior

The module centralizes platform differences while retaining native socket address types:

- IPv6 listeners use `sockaddr_in6` and may accept IPv4 traffic through an IPv4-mapped dual-stack socket.
- IPv4-only operation uses `sockaddr_in` and is selected when IPv6 support is unavailable or IPv4 loopback preference is requested.
- POSIX Unix-domain listeners use `sockaddr_un`, `bind`, and optional `chmod` handling.
- Windows uses Winsock calls and exclusive address use for listener protection.
- POSIX builds use non-blocking file descriptors, `SO_REUSEADDR`, and `close` for cleanup.
- Where available, `SO_NOSIGPIPE` prevents writes to disconnected peers from terminating the process with `SIGPIPE`.

The `loopbackFlag` controls binding scope: zero binds to an any-address, one prefers IPv6 loopback, and two selects IPv4 loopback behavior.

## Memory And Cleanup

The server allocates an array of connection-module pointers and one per-connection `ILibAsyncServerSocket_Data` object when a descriptor is accepted. The per-connection object retains the parent server, application user pointer, and optional buffer-reallocation callback.

`ILibAsyncServerSocket_Destroy` releases chain metadata, the connection pointer array, and the listening descriptor. Removing the server with `ILibAsyncServerSocket_RemoveFromChain` first schedules removal of all pooled async socket modules and then the server module itself.

Applications that retain pointers into receive buffers must register `ILibAsyncServerSocket_SetReAllocateNotificationCallback`. The callback receives the buffer offset after reallocation so retained references can be corrected. Applications should also release their own user objects from the appropriate disconnect or interrupt path.

## Operational Flow

```mermaid
flowchart TD
    Start["Server Module Created"] --> Bind["Create and Bind Listener"]
    Bind --> Pool["Create Fixed Connection Pool"]
    Pool --> Ready["Enter Chain Select Loop"]
    Ready --> Capacity{{"Connection Slot Available?"}}
    Capacity -->|"No"| Ready
    Capacity -->|"Yes"| Readable{{"Listener Readable?"}}
    Readable -->|"No"| Ready
    Readable -->|"Yes"| Accept["Accept Non-Blocking Connection"]
    Accept --> TLS{{"TLS Context Configured?"}}
    TLS -->|"Yes"| Handshake["Start Server TLS Session"]
    TLS -->|"No"| Connected["Invoke OnConnect"]
    Handshake --> Connected
    Connected --> Data["Forward Bytes to OnReceive"]
    Data --> Send["Queue Application Response"]
    Send --> Drain["Invoke OnSendOK When Needed"]
    Drain --> Data
    Data --> Closed{{"Connection Closed?"}}
    Closed -->|"No"| Data
    Closed -->|"Yes"| Disconnect["Invoke OnDisconnect and Release Slot"]
    Disconnect --> Ready
```

## Integration Considerations

- Choose `MaxConnections` according to the expected concurrency because the server uses a preallocated session pool.
- Treat `OnReceive` as a stream parser callback. Advance `p_beginPointer` only for bytes that have been fully consumed.
- Use `PAUSE` when application backpressure requires temporarily stopping reads.
- Keep callback work compatible with the chain's event-loop model; the server's select handlers and listener control are chain-thread operations.
- Use `ILibAsyncServerSocket_GetPortNumber` after construction when binding to port zero.
- Use the explicit-address constructor for Unix-domain sockets or a precisely selected IPv4 or IPv6 address.
- Configure TLS before clients connect and use the TLS callback when application code needs access to the negotiated SSL object.
- Account for the difference between server-level user tags and per-connection user state.

## Component Summary

Microstack Asyncserversocket combines a chain-integrated listener with asynchronous per-connection sessions. `ILibAsyncServerSocketModule` governs listener lifecycle and dispatch, `ILibAsyncServerSocket_Data` bridges each connection to application state, and the `sockaddr` family provides portable address representation. The result is a bounded, non-blocking TCP server abstraction with optional Unix-domain and TLS support, while actual stream buffering and send mechanics remain delegated to the asynchronous socket layer.
