# Microscript Dgram

## Overview

The Microscript Dgram module exposes UDP datagram networking to MeshAgent's embedded Duktape runtime. It provides a JavaScript-compatible `dgram` module that creates event-driven UDP sockets, binds them to IPv4 or IPv6 addresses, sends and receives datagrams, manages multicast membership, configures broadcast and multicast behavior, and reports socket state through events.

The implementation is in [`microscript/ILibDuktape_Dgram.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_Dgram.c). It adapts Duktape objects and callbacks to the native `ILibAsyncUDPSocket` event loop and uses the shared MicroStack address, chain, event-emitter, and logging facilities.

## Responsibilities

The module has four primary responsibilities:

- Register the `dgram` module with Duktape's module-search mechanism.
- Represent each JavaScript socket with native state and a native asynchronous UDP socket.
- Translate native receive and send-completion callbacks into Duktape events and callbacks.
- Expose UDP socket options, multicast operations, address inspection, lifecycle management, and descriptor metadata.

It is a datagram transport rather than a stream transport. Messages preserve UDP packet boundaries, while delivery, ordering, duplication, and congestion behavior remain UDP properties.

## Architecture Overview

```mermaid
flowchart LR
    Script["Microscript Application"] --> Module["Duktape dgram Module"]
    Module --> Socket["Duktape Socket Object"]
    Socket --> State["ILibDuktape_DGRAM_DATA"]
    State --> UDP["ILibAsyncUDPSocket"]
    UDP --> Chain["MicroStack Chain"]
    UDP --> Network["IPv4 or IPv6 UDP Network"]
    UDP --> Receive["Native Receive Callback"]
    Receive --> Emitter["Duktape EventEmitter"]
    Emitter --> Script
    UDP --> Sent["Send Completion Callback"]
    Sent --> Emitter
```

### Native And Script-Side Objects

`ILibDuktape_DGRAM_DATA` is the per-socket bridge between the JavaScript object and native networking. It stores:

- The active `duk_context`.
- The socket's `ILibDuktape_EventEmitter`.
- Duktape heap references for the socket and its parent `dgram` object.
- The MicroStack chain that owns asynchronous work.
- The native `ILibAsyncUDPSocket_SocketModule`.

The native state is stored in a Duktape buffer property named internally by `ILibDuktape_DGRAM_SOCKET_NATIVE`. `ILibDuktape_DGram_GetPTR()` retrieves this state from the current socket (`this`) for most instance methods.

### Module Registration

`ILibDuktape_DGram_Init()` registers the module name `dgram` with `ILibDuktape_ModSearch_AddHandler()`. When the module is loaded, `ILibDuktape_DGram_PUSH()` creates the module object, associates it with the MicroStack chain, and adds `createSocket()`.

```mermaid
sequenceDiagram
    participant Script as Microscript
    participant Search as Module Search
    participant Dgram as Dgram Module
    participant Socket as Socket Object
    participant UDP as Async UDP Socket
    Script->>Search: Load dgram
    Search->>Dgram: Invoke registered handler
    Dgram-->>Script: Return module object
    Script->>Dgram: createSocket(type or options)
    Dgram->>Socket: Allocate state and event emitter
    Socket-->>Script: Return socket
    Script->>Socket: bind(options)
    Socket->>UDP: Create and register native socket
    UDP-->>Socket: Emit listening
```

## Socket Creation And Configuration

### `createSocket()`

`createSocket()` accepts either a string socket type or an options object:

- `udp4` selects IPv4.
- `udp6` selects IPv6.
- `reuseAddr: true` enables shared address reuse when the native socket is created.

Any other type produces a Duktape error. Socket creation allocates a JavaScript object, writes the `dgram.socket` object identifier, installs a finalizer, creates the event emitter, and registers the socket methods and events.

The internal configuration flags are:

| Flag | Meaning |
| --- | --- |
| `IPv4` | Resolve and bind using IPv4 behavior. |
| `IPv6` | Resolve and bind using IPv6 behavior. |
| `ReuseAddr` | Request shared native address reuse. |

The socket is tagged with the `dgram.socket` identifier, while the module object is tagged `dgram`.

### `bind()`

`bind()` accepts either an options object or positional values. The supported options are:

| Option | Description |
| --- | --- |
| `port` | Local UDP port. A zero value allows the operating system to select a port. |
| `address` | Local hostname or IP address. |
| `exclusive` | `false` enables address reuse; `true` disables it for this bind operation. |
| callback | Optional one-time listener for the `listening` event. |

The implementation resolves the address with `ILibResolveEx()`, optionally calculates an IPv6 scope identifier on non-Windows platforms, and creates the native socket with a 4,096-byte receive allocation. The native socket is added to the MicroStack chain and tagged with `net.dgram` metadata.

When no address is supplied, the implementation starts with `127.0.0.1` for IPv4 and `::1` for IPv6. This is an important implementation detail: the source-level documentation describes an all-interface default, but the current code's default is loopback. Callers that need a specific interface should pass `address` explicitly.

A successful bind emits `listening`. Failure to resolve the address or create the native socket raises a Duktape error. Windows reports `WSAGetLastError()`, while non-Windows platforms report `errno`.

## Event Model

Every socket creates these events:

| Event | Arguments | When It Occurs |
| --- | --- | --- |
| `listening` | None | The native UDP socket has been created and bound. |
| `message` | `message`, `rinfo` | A datagram is received. |
| `flushed` | None | Pending native send data has drained. |
| `error` | Error object | A send is attempted after the socket is closed or an event callback fails. |
| `close` | None | The socket has been closed. |

The event emitter is the shared `ILibDuktape_EventEmitter` implementation. Receive and send callbacks retain the socket through a Duktape heap reference and invoke the corresponding JavaScript method with the socket as `this`.

### Message Delivery

`ILibDuktape_Dgram_Socket_OnData()` receives a native buffer and remote `sockaddr_in6` representation. It emits `message` with:

- A Duktape external buffer backed by the native receive buffer.
- An `rinfo` object containing `address`, `family`, `port`, and `size`.

The `family` value is the string `IPv4` when the native family is `AF_INET`; otherwise it is `IPv6`. The address is formatted by `ILibRemoteLogging_ConvertAddress()`, and the port is converted from network byte order.

The receive callback invokes the JavaScript handler through protected Duktape call semantics. An uncaught handler exception is processed as `dgram.message() dispatch error` rather than being allowed to escape into the native event loop.

```mermaid
flowchart TD
    Packet["UDP Datagram"] --> Native["ILibAsyncUDPSocket Receive"]
    Native --> Callback["ILibDuktape_Dgram_Socket_OnData"]
    Callback --> Buffer["External Duktape Buffer"]
    Callback --> Info["rinfo Address Family Port Size"]
    Buffer --> Message["message Event"]
    Info --> Message
    Message --> Handler["Microscript Handler"]
    Handler --> Exception["Exception Processor"]
```

### Send Completion

`ILibDuktape_Dgram_Socket_OnSendOK()` emits `flushed` when the native send buffer becomes available. A callback supplied to `send()` is registered as a one-time `flushed` listener when the native operation is not immediately complete.

If the native send completes immediately, the callback is invoked directly. If sending fails and a callback was supplied, the callback receives an error object. Without a callback, the socket emits `error`.

## Sending Datagrams

### `send()`

The implementation supports these two call shapes:

```javascript
socket.send(message, port, address, callback)
socket.send(message, offset, length, port, address, callback)
```

The source accepts the message through Duktape buffer access and supports the documented buffer-oriented message form. The optional offset and length select a range of the message buffer. The destination address is resolved with `ILibResolveEx()`; if it is omitted, the implementation chooses a loopback address matching the socket's local interface family.

The send path uses `ILibAsyncUDPSocket_SendTo()` with user-owned memory semantics. The result is handled as follows:

1. `ILibAsyncSocket_ALL_DATA_SENT`: invoke the optional completion callback immediately.
2. `ILibAsyncSocket_NOT_ALL_DATA_SENT_YET`: register the callback for one `flushed` event.
3. Any other result: report a closed-socket error through the callback or the socket's `error` event.

The implementation does not add reliability, retries, ordering, fragmentation, or acknowledgment semantics. Applications that require those behaviors must implement them above UDP.

## Multicast And Broadcast

The module exposes multicast and broadcast controls through the native asynchronous UDP layer.

### Membership

- `addMembership(multicastAddress[, multicastInterface])` joins an IPv4 or IPv6 multicast group.
- `dropMembership(multicastAddress[, multicastInterface])` leaves a multicast group.

The implementation resolves the multicast address and dispatches to the appropriate native operation:

- IPv4 uses `ILibAsyncUDPSocket_JoinMulticastGroupV4()` or `DropMulticastGroupV4()`.
- IPv6 uses `ILibAsyncUDPSocket_JoinMulticastGroupV6()` or `DropMulticastGroupV6()`.

The current implementation validates the resolved address family, but the optional interface parameter documented by the class comment is not independently consumed by `ILibDuktape_Dgram_multicastMembership()`; callers should use `setMulticastInterface()` when explicit IPv4 interface selection is required.

### Multicast Options

| Method | Native Effect |
| --- | --- |
| `setMulticastTTL(ttl)` | Sets multicast packet lifetime. |
| `setMulticastLoopback(flag)` | Enables or disables receiving local multicast transmissions. |
| `setMulticastInterface(address)` | Selects an IPv4 outgoing multicast interface. |

`setMulticastInterface()` parses an IPv4 address and passes it to `ILibAsyncUDPSocket_SetMulticastInterface()`. The method is therefore family-specific in its current implementation.

### Broadcast

`setBroadcast(flag)` controls `SO_BROADCAST` through `ILibAsyncUDPSocket_SetBroadcast()`. Enabling it permits transmission to a local interface's broadcast address, subject to operating-system and network policy.

### TTL Limitation

`setTTL(ttl)` is registered as part of the socket API but currently returns `Not implemented`. It must not be treated as an operational equivalent of `setMulticastTTL()`.

## Address And Metadata Inspection

### `address()`

`address()` asks the native socket for its local interface and converts the result with `ILibDuktape_SockAddrToOptions()`. The returned object represents the local address and port selected by the bind operation.

Callers should invoke it only after a successful bind. The method directly accesses the native socket and does not provide a separate unbound-state result.

### `descriptorMetadata`

Assigning descriptor metadata through the `descriptorMetadata` event setter appends the supplied text to the native chain link metadata. Existing metadata is preserved and combined with the new value. This metadata is useful when inspecting or diagnosing MicroStack chain activity; it does not alter packet contents or socket behavior.

## Lifecycle And Cleanup

`close([callback])` disconnects the native socket, safely removes it from the MicroStack chain, clears the native socket pointer, and deletes the native state property from the JavaScript object. An optional callback is registered as a one-time `close` listener.

The Duktape finalizer invokes `close()` through a protected method call. This provides a cleanup path when a socket is finalized, while explicit application-level closure remains preferable because native event-loop resources are then released deterministically.

```mermaid
stateDiagram-v2
    [*] --> Created
    Created --> Bound: bind succeeds
    Created --> Closed: close or finalizer
    Bound --> Bound: send or receive
    Bound --> Closed: close
    Bound --> Error: native failure
    Error --> Closed: cleanup
    Closed --> [*]
```

## Error Handling And Operational Constraints

- Invalid socket types fail during `createSocket()`.
- Unresolvable bind addresses fail with a Duktape error.
- Binding failures include platform-specific native error information.
- Multicast operations fail when called before a native socket exists or when the address family is unsupported.
- Sending on a closed socket reports an error through the callback or the `error` event.
- Exceptions thrown by message, send, or error handlers are routed through the Duktape uncaught-exception helpers.
- Receive buffers are exposed as external Duktape buffers backed by native memory. Consumers should follow the runtime's buffer-lifetime expectations and copy data when retaining it beyond the event callback.
- UDP does not guarantee delivery, ordering, uniqueness, or congestion control.
- The module is event-loop based; blocking operations are not introduced by the Dgram adapter itself.

## Platform Behavior

The source contains platform-specific networking paths:

- Windows uses Winsock headers and reports Winsock error codes.
- Non-Windows platforms use POSIX networking headers and can inspect interface lists through `getifaddrs()`.
- IPv6 scope discovery compares interface addresses and uses `if_nametoindex()` for link-local or interface-specific resolution.
- Address values are normalized through shared MicroStack helpers rather than duplicating platform-specific formatting logic.

The public API is intentionally similar to Node-style datagram sockets, but behavior should be derived from this implementation where it differs from Node conventions, especially default bind addresses, multicast interface handling, and the unimplemented `setTTL()` method.

## Component Reference

### `ILibDuktape_DGRAM_DATA`

Per-socket native bridge containing Duktape references, the event emitter, the MicroStack chain, and the asynchronous UDP socket module.

### `ifaddrs`

POSIX interface-list structure used by IPv6 scope lookup when interface discovery is available.

### `in6_addr`

IPv6 address representation used for address comparison and scope identification.

### `sockaddr`

Generic socket-address representation used when passing addresses to shared MicroStack and UDP APIs.

### `sockaddr_in`

IPv4 socket-address representation used for IPv4 multicast operations and multicast interface selection.

### `sockaddr_in6`

Unified native address representation used by resolution, binding, local-address inspection, receive metadata, and IPv6 operations.

## Typical Usage

```javascript
const dgram = require('dgram')
const socket = dgram.createSocket({ type: 'udp4', reuseAddr: true })

socket.on('message', (message, rinfo) => {
  console.log('received', message.length, rinfo.address, rinfo.port)
})

socket.on('error', (error) => {
  console.log('UDP error', error)
})

socket.on('listening', () => {
  console.log('bound', socket.address())
})

socket.bind({ port: 41234, address: '127.0.0.1' })
socket.send('hello', 41235, '127.0.0.1', () => {
  console.log('datagram flushed')
})
```

The example illustrates the exposed event model. Production code should close sockets during shutdown and should account for UDP loss and the implementation's buffer-lifetime behavior.

## Summary

Microscript Dgram is the native UDP bridge for MeshAgent's Duktape scripts. It combines Duktape event objects with the MicroStack asynchronous UDP implementation, supports IPv4, IPv6, multicast, broadcast, metadata, and explicit cleanup, and keeps network callbacks inside the embedded event loop. Its most important implementation-specific behaviors are loopback defaults for unspecified bind addresses, one-time completion callbacks backed by `flushed`, external-buffer message delivery, IPv4-focused multicast-interface selection, and an explicitly unimplemented `setTTL()` method.
