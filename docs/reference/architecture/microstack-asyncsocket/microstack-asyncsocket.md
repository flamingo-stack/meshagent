# Microstack Asyncsocket

The Microstack Asyncsocket module provides the event-driven socket transport used by MeshAgent's Microstack runtime. It wraps a non-blocking operating-system socket in an `ILibTransport` chain module and exposes callback-driven connection, receive, send-completion, interruption, timeout, buffering, and shutdown behavior.

The implementation is contained in `microstack/ILibAsyncSocket.c` and `microstack/ILibAsyncSocket.h`. It supports TCP-style stream connections, Unix domain stream sockets on POSIX platforms, optional UDP-style destination addressing through the multi-write send path, platform-specific Windows and POSIX socket APIs, and optional OpenSSL TLS.

## Purpose And Scope

Microstack Asyncsocket is the low-level transport layer between the Microstack chain and an individual socket. It is responsible for:

- Creating and registering an asynchronous socket module with an existing chain.
- Establishing outbound connections or adopting an already-connected descriptor.
- Integrating socket readiness with the chain's `select`-style `PreSelect` and `PostSelect` cycle.
- Reading bytes into a reusable receive buffer and delivering them through `OnData`.
- Handling partial writes with a queued send list and reporting completion through `OnSendOK`.
- Managing connection and disconnection callbacks, interruption, pause/resume, and idle timeouts.
- Tracking local, remote, and source addresses for IPv4, IPv6, and Unix domain sockets.
- Optionally layering OpenSSL TLS over the non-blocking socket.
- Cleaning up socket, TLS, receive-buffer, and pending-send resources when the chain destroys the module.

The module does not define an application protocol. Consumers interpret the byte stream in their `ILibAsyncSocket_OnData` callback and decide how many bytes have been consumed.

## Architecture Overview

Microstack Asyncsocket is a chain link and transport object. The chain owns scheduling, while the socket module owns descriptor state, buffers, callbacks, and the send queue.

```mermaid
flowchart LR
    Application["Application Protocol Callback"] -->|"OnData, OnConnect, OnDisconnect"| Socket["ILibAsyncSocket Module"]
    Socket -->|"PreSelect and PostSelect"| Chain["Microstack Chain"]
    Chain -->|"Readiness Sets"| Socket
    Socket -->|"recv, send, connect"| OS["Operating System Socket"]
    Socket -->|"Optional TLS Records"| OpenSSL["OpenSSL SSL and BIO"]
    Socket -->|"Transport Send and Close"| Transport["ILibTransport Interface"]
    Socket -->|"Timers and Wakeups"| Lifetime["Chain Lifetime and Wakeup Services"]
```

The module is represented by the opaque public handle `ILibAsyncSocket_SocketModule`. Internally, that handle refers to `ILibAsyncSocketModule`, whose first fields are an `ILibTransport` and the platform socket descriptor. Keeping those fields at the beginning allows the module to participate in the common transport abstraction.

## Core Components

### ILibAsyncSocketModule

`ILibAsyncSocketModule` is the runtime state object for one socket session. Its major responsibilities are grouped below:

- **Chain integration:** An `ILibTransport`, parent-chain pointer, transport identifier, send function, close function, pending-byte function, and chain callbacks.
- **Descriptor state:** The native socket handle, connection state, pause state, and interruption callback.
- **Address state:** Remote, local, and source `sockaddr_in6` storage, plus `sockaddr_un` storage for POSIX domain sockets.
- **Callbacks:** `OnData`, `OnConnect`, `OnDisconnect`, `OnSendOK`, `OnInterrupt`, buffer growth, and maximum-buffer notifications.
- **Receive buffering:** A byte buffer, begin/end cursors, allocated size, initial size, maximum size, and optional relocation notification.
- **Send buffering:** A linked queue of `ILibAsyncSocket_SendData` records protected by `SendLock`, together with pending and total byte counters.
- **TLS state:** An `SSL_CTX`, `SSL`, memory BIOs, handshake flags, and optional TLS detection state when TLS support is compiled in.
- **Timeout state:** Last activity time, timeout duration, and timeout callback.

### ILibAsyncSocket_SendData

`ILibAsyncSocket_SendData` represents one queued write. It records the buffer, buffer length, bytes already transmitted, memory ownership mode, and the next queue item. A remote address is also retained so the same queue machinery can support destination-specific sends where applicable.

A send can complete immediately, be queued because the socket is connecting or not writable, fail because the socket is closed, or fail because the requested length exceeds the supported integer range. The public status values are:

| Status | Meaning |
| --- | --- |
| `ILibAsyncSocket_ALL_DATA_SENT` | The complete write was accepted immediately. |
| `ILibAsyncSocket_NOT_ALL_DATA_SENT_YET` | The write is queued for later completion. |
| `ILibAsyncSocket_SEND_ON_CLOSED_SOCKET_ERROR` | The socket is unavailable or an I/O error occurred. |
| `ILibAsyncSocket_BUFFER_TOO_LARGE` | The requested write exceeded the supported size. |

### Address Structures

The module exposes and stores the standard socket address forms represented by the `sockaddr` family:

- `sockaddr_in` for IPv4.
- `sockaddr_in6` for IPv6 and as the internal maximum-sized address container.
- `sockaddr_un` for Unix domain sockets on POSIX systems.

`INET_SOCKADDR_LENGTH` selects the correct address length for IPv4 or IPv6. Address accessors copy the appropriate number of bytes rather than assuming every caller supplied an IPv6 structure.

## Chain Lifecycle

### Module Creation

`ILibCreateAsyncSocketModuleWithMemory` allocates the module through the chain allocator, initializes its transport metadata, installs `PreSelect`, `PostSelect`, and destroy handlers, assigns application callbacks, initializes the send lock, creates the receive buffer, and adds the module to the chain.

An initial buffer size of zero selects the shared `ILibAsyncSocket_ScratchPad`; a nonzero size allocates a module-owned buffer. The public `ILibCreateAsyncSocketModule` macro calls the extended constructor without additional user-mapped memory.

### Connection Establishment

`ILibAsyncSocket_ConnectTo` prepares the address fields, resets counters and receive cursors, allocates a socket, enables keep-alive for network sockets, sets non-blocking mode, and starts the connection. A null local interface means an unspecified local address appropriate for the remote address family. Unix domain connections use `sockaddr_un` and do not use the network address path.

A normal non-blocking connect initially sets `FinConnect` to zero. The chain watches the descriptor for writability and errors. `ILibAsyncSocket_PostSelect` completes the connection when writability is reported, records the local address, and invokes `OnConnect` with a successful indication unless TLS setup is required first.

`ILibAsyncSocket_UseThisSocket` provides the alternate lifecycle for an already-connected native descriptor. It marks the module connected, resets its buffer cursors, and puts the descriptor into non-blocking mode.

```mermaid
sequenceDiagram
    participant App as "Application"
    participant Socket as "Asyncsocket"
    participant Chain as "Microstack Chain"
    participant OS as "Operating System"

    App->>Socket: Create module and callbacks
    Socket->>Chain: Register chain link
    App->>Socket: ConnectTo local and remote address
    Socket->>OS: Create nonblocking socket
    Socket->>Chain: Request chain wakeup
    Chain->>OS: Wait for writable or error state
    OS-->>Chain: Descriptor is writable
    Chain->>Socket: PostSelect
    Socket->>App: OnConnect success or failure
    App->>Socket: Send or receive data
    Socket->>App: OnData and OnSendOK events
```

### Active Processing

For a connected socket, `PreSelect` adds the descriptor to the read and error sets. It also adds the descriptor to the write set when a send queue exists. A connecting socket is placed in the write and error sets so connection completion can be detected.

`PostSelect` examines the readiness results, checks socket errors, handles optional proxy negotiation, completes connections, dispatches reads through `ILibProcessAsyncSocket`, and drains pending writes. The send lock protects queue and connection state while readiness processing is underway. User callbacks are invoked outside the critical sections where the implementation explicitly unlocks before dispatch.

### Destruction And Disconnect

`ILibAsyncSocket_Disconnect` stops timeout processing, shuts down TLS when present, closes the native descriptor, clears queued sends, releases the send lock, and reports either connection failure or normal disconnection according to the connection state.

`ILibAsyncSocket_Destroy` is the chain-level cleanup path. It additionally invokes `OnInterrupt` for an active module, frees TLS state, releases the receive buffer, frees all pending send records according to their ownership, and resets user and connection state.

## Receive Path

`ILibProcessAsyncSocket` handles readable events and is also used when a paused session is resumed. Its processing stages are:

1. Return immediately when the module is paused.
2. Read from the native socket or from the TLS read path.
3. Append received bytes after `EndPointer`.
4. Repeatedly call `OnData` while unconsumed bytes remain.
5. Advance `BeginPointer` by the number of bytes reported as consumed by the callback.
6. Reset both cursors when all bytes are consumed.
7. Compact the buffer when consumed data exists at its front.
8. Grow the buffer in `MEMORYCHUNKSIZE` increments when less than 1,024 bytes remain and the configured maximum permits growth.
9. Close and notify the application when the peer closes or a non-retryable read error occurs.

The `OnData` callback is deliberately incremental. It may consume a complete protocol frame, part of a frame, or multiple frames. A callback that consumes zero bytes leaves the data in place so more network data can arrive before parsing continues.

If buffer storage moves during compaction or reallocation, `OnBufferReAllocated` receives the pointer offset adjustment. This is important for consumers that temporarily retain pointers into the receive buffer. `ILibAsyncSocket_SetMaximumBufferSize` configures an upper bound and an `OnBufferSizeExceeded` callback for applications that need to enforce message or memory limits.

## Send Path And Ownership

`ILibAsyncSocket_Send` and `ILibAsyncSocket_SendTo` are macros over `ILibAsyncSocket_SendTo_MultiWrite`. The multi-write function accepts one or more buffer, length, and ownership triples and uses the send lock to coordinate queue changes.

The ownership modes are:

- `ILibAsyncSocket_MemoryOwnership_CHAIN`: the module owns the buffer and frees it after transmission or when the queue is cleared.
- `ILibAsyncSocket_MemoryOwnership_STATIC`: the buffer remains owned by the caller and must remain valid for the duration of use.
- `ILibAsyncSocket_MemoryOwnership_USER`: the module does not initially own the buffer and copies it when queuing is necessary.
- `ILibAsyncSocket_MemoryOwnership_BIO`: used internally with TLS memory BIO output.

When the socket is writable and no send is pending, the implementation attempts an immediate `send` or `sendto`. A short write or would-block result creates a queue record with the remaining data. When data is already pending or the connection is not complete, the complete requested buffer is queued according to its ownership mode.

`ILibAsyncSocket_PostSelect` drains the queue whenever the descriptor is writable. Once the final queue record is removed, `OnSendOK` is fired and the transport-level send-complete callback is invoked when configured. `ILibAsyncSocket_GetPendingBytesToSend` reports queued bytes, while `ILibAsyncSocket_GetTotalBytesSent` and `ILibAsyncSocket_ResetTotalBytesSent` expose and reset the cumulative counter.

## TLS Integration

TLS support is compiled unless `MICROSTACK_NOTLS` is defined. The module associates an OpenSSL context through `ILibAsyncSocket_SetSSLContextEx` and creates an `SSL` object with memory BIOs for non-blocking operation.

Client mode starts a TLS handshake and optionally sets the server name indication from the supplied host name. Server mode configures the accept state. Handshake output is moved from the write BIO to the underlying non-blocking descriptor, while received ciphertext is placed into the read BIO and processed with `SSL_do_handshake` and `SSL_read`.

The TLS path preserves the same application callbacks as cleartext sockets:

- `OnConnect` is delayed until the handshake succeeds.
- `OnData` receives decrypted application bytes.
- `OnSendOK` reflects completion of encrypted output.
- `OnDisconnect` reports a completed TLS session that closes.
- `ILibAsyncSocket_TLS_WasHandshakeError` reports an incomplete or failed handshake.

`MICROSTACK_TLS_DETECT` enables optional inspection of the initial record to distinguish TLS traffic. `ILibAsyncSocket_SslGetCert` returns the peer certificate with the caller responsible for releasing it through OpenSSL, while `ILibAsyncSocket_SslGetCerts` exposes the peer certificate chain without incrementing certificate reference counts.

```mermaid
flowchart TD
    Connected["Connected Socket"] --> Context["SSL Context Configured"]
    Context --> Handshake["Nonblocking TLS Handshake"]
    Handshake -->|"WANT READ or WANT WRITE"| BioQueue["Memory BIO Queue"]
    BioQueue --> SocketIO["Socket Read and Write"]
    SocketIO --> Handshake
    Handshake -->|"Complete"| Encrypted["Encrypted Application Session"]
    Encrypted --> Decrypt["SSL Read to Receive Buffer"]
    Encrypted --> Encrypt["SSL Write to Send BIO"]
    Decrypt --> OnData["OnData Callback"]
    Encrypt --> BioQueue
```

## Pause, Resume, And Timeouts

`ILibAsyncSocket_Pause` sets the pause flag and prevents further reads from being processed. The API documentation requires pause to be called from the Microstack thread. `ILibAsyncSocket_Resume` changes the state to a resume-needed value and forces the chain to unblock, allowing processing to continue even when no new descriptor event is present.

`ILibAsyncSocket_SetTimeoutEx` installs an idle timeout in milliseconds. The chain's `PreSelect` handler calculates the remaining interval from `timeout_lastActivity`, adjusts the chain block time, and invokes the timeout callback when the interval expires. The convenience macro `ILibAsyncSocket_SetTimeout` converts seconds to milliseconds. Activity during connection, receive, proxy negotiation, and send processing refreshes the activity timestamp.

## Public API Groups

### Construction And Connection

- `ILibCreateAsyncSocketModule` and `ILibCreateAsyncSocketModuleWithMemory`
- `ILibAsyncSocket_ConnectTo`
- `ILibAsyncSocket_UseThisSocket`
- `ILibAsyncSocket_Disconnect`
- `ILibAsyncSocket_IsFree`
- `ILibAsyncSocket_IsConnected`

### Data Transfer

- `ILibAsyncSocket_Send`
- `ILibAsyncSocket_SendTo`
- `ILibAsyncSocket_SendTo_MultiWrite`
- `ILibAsyncSocket_ClearPendingSend`
- `ILibAsyncSocket_GetPendingBytesToSend`
- `ILibAsyncSocket_GetTotalBytesSent`
- `ILibAsyncSocket_ResetTotalBytesSent`
- `ILibAsyncSocket_GetBuffer`

### Callbacks And User State

- `ILibAsyncSocket_UpdateOnData`
- `ILibAsyncSocket_UpdateCallbacks`
- `ILibAsyncSocket_SetSendOK`
- `ILibAsyncSocket_SetReAllocateNotificationCallback`
- `ILibAsyncSocket_GetUser`, `ILibAsyncSocket_SetUser`
- `ILibAsyncSocket_GetUser2`, `ILibAsyncSocket_SetUser2`
- `ILibAsyncSocket_GetUser3`, `ILibAsyncSocket_SetUser3`

### Address And Descriptor Inspection

- `ILibAsyncSocket_GetSocket`
- `ILibAsyncSocket_SetRemoteAddress`
- `ILibAsyncSocket_SetLocalInterface`
- `ILibAsyncSocket_GetRemoteInterface`
- `ILibAsyncSocket_GetLocalInterface`
- `ILibAsyncSocket_GetLocalPort`
- `ILibAsyncSocket_IsDomainSocket`
- `ILibAsyncSocket_IsIPv6LinkLocal`
- `ILibAsyncSocket_IsModuleIPv6LinkLocal`

### Flow Control And Limits

- `ILibAsyncSocket_Pause`
- `ILibAsyncSocket_Resume`
- `ILibAsyncSocket_SetMaximumBufferSize`
- `ILibAsyncSocket_WasClosedBecauseBufferSizeExceeded`
- `ILibAsyncSocket_SetTimeoutEx`

### TLS

When TLS is enabled at compile time:

- `ILibAsyncSocket_SetSSLContextEx` and `ILibAsyncSocket_SetSSLContext`
- `ILibAsyncSocket_GetSSLContext`
- `ILibAsyncSocket_GetSSL`
- `ILibAsyncSocket_TLS_WasHandshakeError`
- `ILibAsyncSocket_SslGetCert`
- `ILibAsyncSocket_SslGetCerts`

## Platform And Build Behavior

The source selects platform behavior through compile-time symbols:

- Windows builds use Winsock headers and descriptor operations such as `ioctlsocket`, `closesocket`, and `WSAGetLastError`.
- POSIX builds use file descriptors, `fcntl`, `close`, `shutdown`, and `errno`-based would-block handling.
- Apple builds map `MSG_NOSIGNAL` to `SO_NOSIGPIPE`.
- POSIX builds may use Unix domain sockets through `sockaddr_un`.
- Builds with `MICROSTACK_NOTLS` remove OpenSSL state and TLS APIs from the implementation.
- Builds with `MICROSTACK_PROXY` add HTTPS CONNECT proxy state and proxy authentication fields.
- Remote logging and debug/semaphore tracking are optional compile-time instrumentation paths.

The implementation depends on the surrounding Microstack chain and parser infrastructure for chain links, timers, memory allocation, locks, wakeups, and logging. It also optionally depends on OpenSSL for TLS. Those services are consumed by the socket implementation but are not reimplemented by Microstack Asyncsocket.

## Operational Invariants And Integration Notes

- The chain must not be running when a module is created, as stated by the constructor contract.
- Socket descriptors are configured non-blocking so the Microstack thread is not stalled by network I/O.
- Applications should consume bytes by advancing `p_beginPointer`; leaving it unchanged intentionally retains the data.
- Applications should treat receive-buffer pointers as unstable across compaction or reallocation and use `OnBufferReAllocated` when pointer retention is unavoidable.
- A send result of `ILibAsyncSocket_NOT_ALL_DATA_SENT_YET` means the module retained or copied the data according to the ownership mode; the caller must not assume immediate completion.
- `OnSendOK` is a completion notification for previously queued data, not a notification for every immediate send.
- User callbacks can update the user and interrupt pointers through the callback contract, so callback state must be treated as mutable.
- Pause and resume affect receive processing, not the existence of the underlying connection.
- Disconnect and destroy clear pending sends and release module-owned buffers, so callers must not use queued buffers after ownership has transferred.
- TLS certificate ownership follows the OpenSSL contracts documented beside the certificate accessors.

## Source Components

The generated component inventory identifies these core declarations in the module:

- `meshagent.microstack.ILibAsyncSocket::ILibAsyncSocketModule`
- `meshagent.microstack.ILibAsyncSocket::ILibAsyncSocket_SendData`
- `meshagent.microstack.ILibAsyncSocket::sockaddr`
- `meshagent.microstack.ILibAsyncSocket::sockaddr_in`
- `meshagent.microstack.ILibAsyncSocket::sockaddr_in6`
- `meshagent.microstack.ILibAsyncSocket::sockaddr_un`

The implementation file is `microstack/ILibAsyncSocket.c`; the public API and callback contracts are declared in `microstack/ILibAsyncSocket.h`.

## Summary

Microstack Asyncsocket turns platform sockets into chain-managed, non-blocking transports. Its central design is a readiness-driven state machine around one socket module, a cursor-based receive buffer, an ownership-aware pending-send queue, and an optional OpenSSL BIO layer. This lets higher-level Microstack modules build protocols without managing descriptor readiness, partial writes, connection teardown, or TLS record movement themselves.
