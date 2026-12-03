# Microscript Net

The Microscript Net module provides the native networking layer exposed to scripts running in the Duktape engine. It adapts MicroStack asynchronous sockets, server sockets, duplex streams, event emitters, process-pipe primitives, and optional OpenSSL support into JavaScript-style `net`, `tls`, `global-tunnel`, and `ip-address` modules.

Its implementation is concentrated in `microscript/ILibDuktape_net.c` and `microscript/ILibDuktape_net.h`. The module is event-driven: native callbacks translate socket activity into Duktape events, while JavaScript stream operations are translated back into asynchronous native I/O.

## Purpose and Scope

Microscript Net is responsible for:

- Creating outbound TCP sockets and inbound TCP servers.
- Bridging sockets to Duktape duplex streams with pause, resume, backpressure, end, and unshift behavior.
- Supporting Unix-domain sockets on POSIX systems and named-pipe IPC on Windows.
- Providing optional TLS clients and servers, certificate loading, certificate generation, SNI, ALPN, and custom identity checks.
- Applying per-connection proxy settings and maintaining a shared global tunnel configuration.
- Exposing IPv4 address conversion and formatting helpers.
- Cleaning up native chain links, wait handles, TLS contexts, certificates, and IPC resources when JavaScript objects are finalized.

The module does not implement a separate event loop. It attaches native socket and wait-handle modules to the MicroStack chain already associated with the Duktape context.

## Architecture Overview

```mermaid
flowchart LR
    Script["Duktape Script"] --> Loader["Duktape Module Loader"]
    Loader --> Net["net Module"]
    Loader --> TLS["tls Module"]
    Loader --> Tunnel["global-tunnel Module"]
    Loader --> Address["ip-address Module"]
    Net --> Socket["Socket Adapter"]
    Net --> Server["Server Adapter"]
    TLS --> Secure["OpenSSL TLS Adapter"]
    Socket --> Duplex["Duktape Duplex Stream"]
    Server --> Session["Server Session Stream"]
    Socket --> AsyncSocket["ILibAsyncSocket"]
    Server --> AsyncServer["ILibAsyncServerSocket"]
    Duplex --> Chain["MicroStack Chain"]
    Secure --> Crypto["ILibCrypto and OpenSSL"]
    Tunnel --> AsyncSocket
```

`ILibDuktape_net_init()` registers the module factories with `ILibDuktapeModSearch`. When a script requires one of the supported modules, the factory creates a JavaScript object and stores the native chain pointer or native state in hidden properties and Duktape buffers.

## Module Registration

The initialization function registers four module families:

| Module | Factory | Main responsibility |
| --- | --- | --- |
| `net` | `ILibDuktape_net_PUSH_net` | Plain sockets, connections, servers, and IPv4 conversion. |
| `tls` | `ILibDuktape_tls_PUSH` | TLS connections, TLS servers, secure contexts, and certificates. |
| `global-tunnel` | `ILibDuktape_globalTunnel_PUSH` | Shared proxy endpoint and proxy exception state. |
| `ip-address` | `ILibDuktape_ipaddress` | IPv4 address construction, formatting, and masking. |

The TLS factory is omitted when `MICROSTACK_NOTLS` is defined. TLS-specific fields and callbacks are similarly compiled out in that configuration.

## Core Native State

### Socket State

`ILibDuktape_net_socket` is the native state associated with one JavaScript socket. It contains:

- The Duktape context and JavaScript object handle.
- The `ILibAsyncSocket_SocketModule` instance.
- The associated `ILibDuktape_DuplexStream`.
- The event emitter used for `connect`, `error`, `close`, and `timeout` events.
- A pending unshift byte count used when a stream consumer returns data to the native receive buffer.
- Optional `SSL_CTX` and `SSL` pointers for TLS clients.

The JavaScript object stores a hidden pointer to this state and is marked with the `net.socket` or `tls.socket` object identifier.

### Server State

`ILibDuktape_net_server` represents a JavaScript server and contains its Duktape context, object handle, native server module, event emitter, and TLS flag. Each accepted connection receives an `ILibDuktape_net_server_session`, which owns the native connection token, a per-connection event emitter, and a duplex stream.

A server session is exposed to JavaScript as the socket argument of `connection` or `secureConnection`. Its finalizer disconnects any remaining native connection and releases the native user data.

### Global Tunnel State

`ILibDuktape_globalTunnel_data` is stored once in the Duktape heap stash under the `global-tunnel` key. It contains:

- A proxy address in `proxyServer`.
- A hashtable for proxy exceptions.
- Fixed-size proxy username and password buffers.

`ILibDuktape_GetNewGlobalTunnelEx()` reuses the cached JavaScript module when native code requests the global tunnel. `initialize()` resolves and stores the proxy endpoint, `isProxying` reports whether one is configured, `proxyConfig` returns the current endpoint, and `end()` clears the endpoint and exception table.

## Outbound Socket Flow

The `net` factory exposes both `createConnection()` and `connect()`. Each creates an asynchronous socket module with a 4 KiB receive buffer and installs native callbacks for data, connection, disconnect, and send-ready events. The socket is then wrapped by `ILibDuktape_net_socket_PUSH()`.

```mermaid
sequenceDiagram
    participant JS as "Duktape Script"
    participant Net as "net Module"
    participant Sock as "Socket Adapter"
    participant Native as "ILibAsyncSocket"
    participant Stream as "Duplex Stream"

    JS->>Net: createConnection(options)
    Net->>Native: Create socket module
    Net->>Sock: Push JavaScript socket
    Sock->>Stream: Initialize stream callbacks
    JS->>Sock: connect(options)
    Sock->>Native: Resolve and connect host and port
    Native-->>Sock: OnConnect callback
    Sock-->>JS: Emit connect event
    Native-->>Sock: OnData callback
    Sock->>Stream: Write received bytes
    Stream-->>JS: Emit data events
    JS->>Stream: Write bytes
    Stream->>Native: Send bytes
    Native-->>Sock: OnSendOK callback
    Sock->>Stream: Mark stream ready
```

### Connection Arguments

`connect()` accepts either an options object or positional arguments:

- Options include `port`, `host`, `path`, proxy information, and an optional connect callback.
- A numeric first argument is interpreted as a port, with an optional host and callback.
- A string or an options object containing `path` selects local IPC rather than an Internet socket.

For Internet connections, the implementation resolves the host through `ILibResolveEx()`. If resolution fails, it checks the Duktape shared datastore for a `DNS[host]` entry. If the host remains unresolved, an `error` event is scheduled on the next event-loop turn so callers have time to attach listeners.

Proxy connections use `ILibAsyncSocket_ConnectToProxyEx()`. The proxy resolves the destination host, and optional proxy credentials are passed to the native connector.

### Socket Events and Properties

The socket adapter initializes the following observable state:

- `connecting`: true while a connection attempt is pending.
- `localAddress` and `localPort`: the bound local endpoint after connection.
- `remoteAddress`, `remotePort`, and `remoteFamily`: the remote endpoint for Internet sockets.
- `path`: the remote path for local IPC sockets.
- `bytesWritten`: a getter backed by the native total-byte counter.
- `connect`: emitted after a successful plain connection.
- `secureConnect`: emitted after a successful TLS handshake.
- `error`: emitted for resolution, connection, and TLS failures.
- `timeout`: emitted for idle timeout notification.
- `close`: emitted when the stream and underlying resources close.

A timeout only reports inactivity. `setTimeout(0)` disables it and removes timeout listeners; a nonzero timeout installs the native timeout sink and optionally registers a one-time callback.

## Stream and Backpressure Integration

The socket adapter implements duplex stream sinks as follows:

| Stream operation | Native action |
| --- | --- |
| Write | `ILibAsyncSocket_Send`. |
| End | `ILibAsyncSocket_Disconnect`. |
| Pause | `ILibAsyncSocket_Pause`. |
| Resume | `ILibAsyncSocket_Resume`. |
| Unshift | Save bytes for the next native receive-buffer position. |
| Native send-ready | Mark the duplex stream ready. |
| Native disconnect | Close the duplex stream. |

When native data arrives, `ILibDuktape_net_socket_OnData()` writes it to the duplex stream. If the stream cannot accept more data, the callback sets the native pause flag. The unshift count is subtracted from the consumed receive range, allowing parsers or stream adapters to return bytes to the front of the receive buffer.

## Server Lifecycle

`createServer()` creates a server object and registers `listen()`, `address()`, `close()`, `connections`, `listening`, and `descriptorMetadata`. A TLS server uses the same server adapter with the TLS flag enabled and additionally exposes `secureConnection`, `tlsClientError`, and `addContext()`.

`listen()` normalizes positional arguments into an options object. The supported modes are:

- TCP listening by `port`, optionally constrained by `host`.
- POSIX Unix-domain listening by `path`.
- Windows named-pipe listening by `path`.

The default maximum connection count is 10 for TCP and 1 for IPC unless `maxConnections` is supplied. A successful bind emits `listening` and records chain metadata.

```mermaid
flowchart TD
    Create["createServer"] --> Options["Normalize listen options"]
    Options --> Mode{{"TCP or IPC?"}}
    Mode -->|"TCP"| Resolve["Resolve host and port"]
    Resolve --> Bind["Create async server socket"]
    Mode -->|"POSIX IPC"| Unix["Create Unix-domain server"]
    Mode -->|"Windows IPC"| Pipe["Create overlapped named pipe"]
    Bind --> Listening["Emit listening"]
    Unix --> Listening
    Pipe --> Listening
    Listening --> Accepted["Accept connection"]
    Accepted --> Session["Create server session stream"]
    Session --> Event{{"TLS enabled?"}}
    Event -->|"No"| Connection["Emit connection"]
    Event -->|"Yes"| SecureConnection["Emit secureConnection"]
    Connection --> Data["Read and write stream data"]
    SecureConnection --> Data
    Data --> Close["Disconnect and emit close"]
```

### Accepted Sessions

`ILibDuktape_net_server_OnConnect()` creates a JavaScript socket-like object for every accepted connection. It fills endpoint properties from the native connection token and assigns metadata identifying a plain, TLS, or IPC connection. The session duplex stream maps writes and lifecycle operations to `ILibAsyncServerSocket_Send()`, disconnect, pause, and resume.

The server emits `connection` for plain sockets and `secureConnection` for TLS sockets. TLS sessions also expose the negotiated ALPN protocol and SNI server name when available.

`connections` returns the active session objects. `address()` returns the server's bound address, family, and port. `close()` removes the native server from the chain, removes POSIX IPC paths when applicable, and emits `close` immediately or after active Windows named-pipe sessions finish.

## IPC Behavior

### POSIX

On POSIX platforms, an IPC path is represented by `sockaddr_un` and handled by the asynchronous server and socket modules. The `writableAll` option controls the Unix socket mode. Server finalization and close remove the filesystem socket path through `fs.unlinkSync`.

### Windows

Windows IPC uses overlapped named pipes rather than `sockaddr_un`. `ILibDuktape_net_WindowsIPC` tracks pipe handles, overlapped events, read and write buffers, queued writes, connection state, pause state, and metadata.

The implementation maintains a concurrency array for listening and active pipe instances. When a client connects, it emits `connection`, starts an asynchronous read, and creates another listening pipe when the configured concurrency permits. Writes are queued in a JavaScript-backed pending array and drained through overlapped writes. Pause removes the read wait state, and resume restores it or restarts reading.

Named-pipe cleanup closes handles, removes wait handles from the chain, releases buffers, and delays the server `close` event until active connections have ended.

## TLS Support

When TLS is enabled, the module provides client and server support through OpenSSL-backed native contexts.

### TLS Clients

`tls.connect()` accepts either positional port arguments or an options object. It creates a socket adapter, creates or uses a secure context, configures peer verification, optionally configures ALPN, resolves the host, and starts a native TLS connection. Proxy options use the same proxy connector as plain sockets.

The client supports:

- `secureContext` reuse or creation from options.
- `servername` for SNI, defaulting to the target host.
- `rejectUnauthorized` and `checkServerIdentity` policy hooks.
- `ALPNProtocols` encoded into the OpenSSL wire format.
- Certificate-chain presentation to JavaScript as fingerprint and digest objects.
- `secureConnect`, `error`, and normal socket lifecycle events.

The default verification path returns OpenSSL's `preverify_ok`. When custom identity checking is configured, the certificate chain is converted into JavaScript certificate descriptions and passed to the callback.

### TLS Servers

TLS servers use `tls.createServer()` or the TLS-enabled server factory. `addContext(host, secureContext)` stores contexts by SNI hostname. A wildcard context configures the native server's default TLS context and can enable client certificate verification through `requestCert` or `checkClientIdentity`.

The server supports:

- SNI context selection through `ILibDuktape_tls_server_sniCallback()`.
- ALPN selection through `alpnCallback` or `ALPNProtocols`.
- Optional client identity verification.
- Negotiated `servername` and `alpnProtocol` properties on accepted sessions.

`ILibDuktape_TLS_SetServerCheck()` installs an optional native certificate-store pre-check. The callback runs before ordinary certificate verification and can abort the handshake.

### Certificate APIs

The TLS factory exposes certificate operations that use the `util_cert` representation and OpenSSL:

- `createSecureContext()` creates an `SSL_CTX` for supported TLS or DTLS method names and can load a PKCS#12 certificate from `pfx` and `passphrase`.
- `generateCertificate()` creates a local certificate and returns a PKCS#12 buffer with its digest.
- `loadCertificate()` loads PKCS#12 or DER/CER data and returns an object with `getKeyHash()` and `toDER()`.
- `loadpkcs7b()` converts PKCS#7 certificate data into a buffer.

Secure-context and certificate finalizers release OpenSSL contexts and certificate keys. Unsupported protocol names and invalid certificate material are reported as Duktape errors.

## Address Utilities

The `ip-address` module currently creates IPv4 `Address4` objects from strings or integers. An address object supports:

- `toString()` for normalized textual output.
- `mask(bits)` for applying an IPv4 network mask.
- `fromString()` and `fromInteger()` factory methods.

The `net.addr2int()` helper resolves an IPv4 string and returns its native integer representation. IPv6 input is rejected by this conversion helper, although socket and server endpoint handling supports both IPv4 and IPv6 address structures.

## Error and Cleanup Model

Errors are surfaced as Duktape exceptions or event-emitter events depending on when they occur:

- Invalid arguments and unsupported options fail synchronously with a Duktape error.
- DNS failures are dispatched asynchronously through `setImmediate`.
- Connection failures emit `error` and distinguish ordinary connection failure from TLS handshake failure when TLS is active.
- Native disconnect closes the associated duplex stream.
- Finalizers remove chain modules, disconnect sockets, cancel or remove wait handles, close IPC handles, free metadata, and release TLS and certificate resources.

The implementation uses memory-canary checks before operating on asynchronous session state. This prevents callbacks from acting on sessions that have already been finalized or disconnected.

## Component Responsibilities

| Component | Responsibility |
| --- | --- |
| `ILibDuktape_net_socket` | Native state for outbound sockets and their JavaScript wrappers. |
| `ILibDuktape_net_server` | Native state for TCP, Unix-domain, named-pipe, and TLS servers. |
| `ILibDuktape_net_server_session` | State for an accepted server-side connection and stream. |
| `ILibDuktape_net_WindowsIPC` | Overlapped named-pipe state, buffering, queueing, and concurrency. |
| `ILibDuktape_globalTunnel_data` | Shared proxy endpoint, credentials, and exception table. |
| `sockaddr`, `sockaddr_in`, `sockaddr_in6`, `sockaddr_un` | Platform endpoint representations used by resolution and native transports. |
| `util_cert` | Certificate and private-key storage used by TLS APIs. |
| `x509_store_ctx_st` | OpenSSL certificate verification callback context. |

## Operational Considerations

- The module must run on the Duktape context's MicroStack chain; socket creation is not independent of that chain.
- Consumers should attach `error` listeners before initiating connections when possible. Resolution failures are deferred, but native failures can occur asynchronously at any point.
- A `timeout` event does not close a socket automatically.
- Stream backpressure is meaningful: pausing or failing to consume data pauses native reads, and native send readiness controls writable-stream progress.
- IPC paths and named pipes have platform-specific cleanup and permission behavior.
- TLS behavior depends on whether the build includes OpenSSL and whether `MICROSTACK_NOTLS` is disabled.
- TLS verification hooks should be treated as security policy boundaries. Returning success from a custom identity callback permits the connection to proceed.

## Source Components

The documented core components are defined in:

- `microscript/ILibDuktape_net.h`, which declares module initialization, global tunnel state, and the TLS server-check interface.
- `microscript/ILibDuktape_net.c`, which implements socket, server, IPC, proxy, address, TLS, certificate, and lifecycle behavior.
