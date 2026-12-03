# Microstack Asyncudpsocket

## Overview

The Microstack Asyncudpsocket module provides event-driven UDP transport for the MicroStack networking runtime. It creates a datagram socket, binds it to an IPv4 or IPv6 local interface, and attaches the descriptor to the shared asynchronous socket and chain infrastructure.

The module is intentionally small: UDP-specific behavior is implemented in `ILibAsyncUDPSocket.c`, while the public handle, callbacks, multicast operations, socket options, and convenience macros are declared in `ILibAsyncUDPSocket.h`.

The module supports:

- IPv4 and IPv6 UDP sockets.
- Shared or exclusive local binding.
- Asynchronous receive delivery through an `OnData` callback.
- Send-completion notification when the underlying asynchronous socket cannot immediately flush data.
- Broadcast enablement.
- IPv4 and IPv6 multicast join and leave operations.
- Multicast interface, time-to-live, and loopback configuration.
- Access to local binding information, the native socket, and send counters.

## Architecture Overview

Microstack Asyncudpsocket is an adapter over the asynchronous stream-oriented socket engine. The adapter owns UDP-specific state and callbacks, while the lower-level asynchronous socket module owns descriptor readiness, buffering, chain integration, and send queue management.

```mermaid
flowchart TD
    Chain["MicroStack chain"] --> AsyncSocket["ILibAsyncSocket event module"]
    AsyncSocket --> UdpData["ILibAsyncUDPSocket_Data"]
    UdpData --> NativeSocket["Native UDP socket"]
    NativeSocket --> Receive["Receive datagram"]
    Receive --> OnData["ILibAsyncUDPSocket_OnData callback"]
    UdpData --> OnSendOK["ILibAsyncUDPSocket_OnSendOK callback"]
    Config["Bind and multicast configuration"] --> NativeSocket
```

### Runtime Ownership

`ILibAsyncUDPSocket_CreateEx` allocates an `ILibAsyncUDPSocket_Data` instance, creates the native `SOCK_DGRAM` descriptor, binds it, creates an asynchronous socket module, and transfers descriptor ownership to that module with `ILibAsyncSocket_UseThisSocket`.

The private state contains:

| Field | Purpose |
| --- | --- |
| `user1` | User object supplied at creation time. |
| `user2` | Reserved second user context passed through callback plumbing. |
| `UDPSocket` | The associated asynchronous socket module handle. |
| `BoundPortNumber` | The bound port captured from the local address. |
| `OnData` | Callback invoked for received datagrams. |
| `OnSendOK` | Callback invoked when pending sends complete. |

The asynchronous socket disconnect callback releases this private state. If socket creation, binding, or asynchronous module creation fails, the implementation closes the native descriptor and frees the allocated state before returning a null handle.

## Component Responsibilities

### `ILibAsyncUDPSocket_Data`

`meshagent.microstack.ILibAsyncUDPSocket::ILibAsyncUDPSocket_Data` is the private per-socket context. It connects the lower-level asynchronous socket callbacks to the UDP-specific callbacks and stores the user context associated with the module.

### Address Structures

The module uses the platform socket structures represented by these core components:

- `meshagent.microstack.ILibAsyncUDPSocket::sockaddr` provides the generic address family and address-storage interface.
- `meshagent.microstack.ILibAsyncUDPSocket::sockaddr_in` represents IPv4 local, remote, and multicast addresses.
- `meshagent.microstack.ILibAsyncUDPSocket::sockaddr_in6` represents IPv6 local, remote, and multicast addresses.
- `meshagent.microstack.ILibAsyncUDPSocket::in_addr` stores IPv4 addresses used by broadcast and multicast options.
- `meshagent.microstack.ILibAsyncUDPSocket::ip_mreq` carries IPv4 multicast group and interface data.
- `meshagent.microstack.ILibAsyncUDPSocket::ipv6_mreq` carries IPv6 multicast group and interface-index data.

## Creation And Binding

The primary constructor is:

```c
ILibAsyncUDPSocket_SocketModule ILibAsyncUDPSocket_CreateEx(
    void *Chain,
    int BufferSize,
    struct sockaddr *localInterface,
    enum ILibAsyncUDPSocket_Reuse reuse,
    ILibAsyncUDPSocket_OnData OnData,
    ILibAsyncUDPSocket_OnSendOK OnSendOK,
    void *user);
```

The caller supplies an address structure whose family and port determine the socket type and binding target. The implementation performs these steps:

1. Allocate and initialize the private UDP context.
2. Create an IPv4 or IPv6 datagram socket using the address family in `localInterface`.
3. Apply `SO_REUSEADDR` when shared reuse is requested. On Apple platforms, shared reuse also applies `SO_REUSEPORT`.
4. Disable `IPV6_V6ONLY` for IPv6 sockets so the socket can support IPv4-mapped traffic where the platform permits it.
5. Bind the descriptor to the supplied address.
6. Apply the Windows UDP connection-reset behavior adjustment when building with Winsock 2.
7. Create the asynchronous socket module and register UDP receive, send-ready, and disconnect sinks.
8. Attach the native descriptor to the asynchronous module.

The public header also documents a convenience `Create` macro for fixed or automatically selected ports, but that macro is commented out in the supplied header. Consumers should therefore use the available constructor or an equivalent project-provided wrapper rather than assume the macro is defined.

```mermaid
sequenceDiagram
    participant Caller
    participant Udp as "ILibAsyncUDPSocket"
    participant OS as "Native socket API"
    participant Async as "ILibAsyncSocket"
    participant Chain as "MicroStack chain"

    Caller->>Udp: CreateEx with local address and callbacks
    Udp->>OS: Create datagram socket
    Udp->>OS: Configure reuse and IPv6 behavior
    Udp->>OS: Bind local address
    Udp->>Async: Create asynchronous socket module
    Async->>Chain: Register module with chain
    Udp->>Async: Attach native descriptor and UDP state
    Async-->>Caller: Return socket module handle
```

## Receive Processing

The asynchronous socket engine invokes `ILibAsyncUDPSocket_OnDataSink` when bytes are available. The sink obtains the remote interface from the lower-level socket module, prepares the address representation used by the UDP callback, and calls `OnData` if one was supplied.

The callback type is:

```c
typedef void (*ILibAsyncUDPSocket_OnData)(
    ILibAsyncUDPSocket_SocketModule socketModule,
    char *buffer,
    int bufferLength,
    struct sockaddr_in6 *remoteInterface,
    void *user,
    void *user2,
    int *PAUSE);
```

The callback receives the data buffer, the number of bytes delivered, the source address, and the user contexts. Setting the integer referenced by `PAUSE` requests that the receive path stop reading more data until the module is resumed through `ILibAsyncUDPSocket_Resume`.

After callback dispatch, the sink advances the asynchronous socket buffer's begin pointer to the end pointer. This makes each delivered datagram available for reuse by the underlying buffering layer.

The implementation uses a `sockaddr_in6`-shaped callback address for both address families. Consumers should inspect the address family before interpreting the IPv4 or IPv6 fields.

## Sending And Backpressure

`ILibAsyncUDPSocket_SendTo` is a macro that forwards to `ILibAsyncSocket_SendTo`, placing the remote address before the ownership flag expected by the lower-level API:

```c
ILibAsyncUDPSocket_SendTo(socketModule, remoteInterface, buffer, length, UserFree)
```

The return value is the underlying `ILibAsyncSocket_SendStatus`. A positive or otherwise non-immediate status indicates that data remains pending according to the lower-level send contract. When pending data later completes, `ILibAsyncUDPSocket_OnSendOKSink` invokes the caller's `OnSendOK` callback.

The header exposes these queue and accounting helpers through the asynchronous socket implementation:

- `ILibAsyncUDPSocket_GetPendingBytesToSend` reports queued bytes.
- `ILibAsyncUDPSocket_GetTotalBytesSent` reports bytes sent since the last reset.
- `ILibAsyncUDPSocket_ResetTotalBytesSent` resets the sent-byte counter.

UDP delivery is not a reliable transport. The documented send-ready callback can be absent on platforms where an unsent UDP datagram is dropped rather than retained, so applications must not treat `OnSendOK` as an end-to-end delivery acknowledgement.

## Broadcast And Multicast

### Broadcast

`ILibAsyncUDPSocket_SetBroadcast` enables or disables `SO_BROADCAST` on the native descriptor. The option must be enabled before sending to an IPv4 broadcast destination.

### Joining And Leaving Groups

The module provides separate operations for each address family:

| Operation | IPv4 | IPv6 |
| --- | --- | --- |
| Join | `ILibAsyncUDPSocket_JoinMulticastGroupV4` | `ILibAsyncUDPSocket_JoinMulticastGroupV6` |
| Leave | `ILibAsyncUDPSocket_DropMulticastGroupV4` | `ILibAsyncUDPSocket_DropMulticastGroupV6` |
| Interface selector | Local IPv4 address | Interface index |

IPv4 membership uses `ip_mreq`, copying the multicast address and local interface address before applying `IP_ADD_MEMBERSHIP` or `IP_DROP_MEMBERSHIP`. IPv6 membership uses `ipv6_mreq`, copying the multicast address and assigning the interface index before applying `IPV6_JOIN_GROUP` or `IPV6_LEAVE_GROUP`.

The join functions guard against a null module. The option calls themselves use the native socket API and do not expose an error value in the public function signatures, so callers should validate the socket configuration and use platform diagnostics when troubleshooting membership failures.

### Multicast Output Configuration

`ILibAsyncUDPSocket_SetMulticastInterface` selects the outgoing multicast interface:

- IPv4 uses the local address with `IP_MULTICAST_IF`.
- IPv6 uses the `sin6_scope_id` interface index with `IPV6_MULTICAST_IF`.

`ILibAsyncUDPSocket_SetMulticastTTL` configures `IP_MULTICAST_TTL` for IPv4 or `IPV6_MULTICAST_HOPS` for IPv6. `ILibAsyncUDPSocket_SetMulticastLoopback` similarly selects `IP_MULTICAST_LOOP` or `IPV6_MULTICAST_LOOP`.

```mermaid
flowchart LR
    Module["UDP module"] --> Family{"Address family"}
    Family -->|"IPv4"| V4["ip_mreq and IP multicast options"]
    Family -->|"IPv6"| V6["ipv6_mreq and IPv6 multicast options"]
    V4 --> Group["Join, leave, interface, TTL, loopback"]
    V6 --> Group
```

## Platform Behavior

The implementation contains explicit Windows and POSIX paths:

- Windows uses `SOCKET`, `closesocket`, Winsock address fields, and the Winsock 2 UDP connection-reset control.
- POSIX systems use integer descriptors and `close`.
- Apple builds apply `SO_REUSEPORT` alongside `SO_REUSEADDR` for shared reuse.
- IPv6 multicast interface selection is expressed as an interface index rather than an IPv6 address.
- A Symbian-specific branch skips multicast TTL configuration.

The native descriptor can be retrieved with `ILibAsyncUDPSocket_GetSocket`. This is useful for platform-specific options not wrapped by the module, but direct descriptor manipulation should be coordinated with the asynchronous socket owner.

## Integration With The Microstack Runtime

Microstack Asyncudpsocket depends on the lower-level `ILibAsyncSocket` abstraction for event dispatch, buffering, send queues, local-interface queries, and chain lifecycle integration. It also includes the MicroStack parser and memory infrastructure used by the surrounding runtime.

The module is therefore a transport building block rather than a complete protocol implementation. Higher-level modules can use it for discovery, telemetry, multicast control traffic, or other datagram protocols while retaining ownership of message formats and application-level reliability.

## Lifecycle And Error Handling

A typical lifecycle is:

1. Construct an address structure with the desired family, local address, and port.
2. Create the UDP module before starting the chain.
3. Configure broadcast or multicast behavior after creation.
4. Send datagrams and process receive callbacks while the chain runs.
5. Pause and resume receive processing when application backpressure requires it.
6. Let the asynchronous socket and chain lifecycle trigger descriptor cleanup and release the private UDP context.

Creation can fail if the native socket cannot be created, the bind operation fails, or the asynchronous socket module cannot be initialized. Multicast and socket-option functions expose limited direct status reporting in this API, so production callers should validate inputs and use platform-level socket diagnostics where necessary.

## Operational Considerations

- Use network byte order for addresses and host byte order for port arguments where the API specifies it.
- Treat the receive buffer as callback-owned temporary data unless the application explicitly copies it.
- Do not assume UDP sends are delivered, ordered, unique, or acknowledged.
- Use `PAUSE` when the application cannot keep up with receive delivery, and resume through the module macro after draining work.
- Check the address family before reading IPv4 or IPv6-specific fields from callback addresses.
- Configure multicast interface and loopback behavior explicitly when hosts have multiple network interfaces.
- Avoid changing descriptor options concurrently with chain activity unless the lower-level asynchronous socket contract permits it.

## Core Components

| Core component | Responsibility |
| --- | --- |
| `meshagent.microstack.ILibAsyncUDPSocket::ILibAsyncUDPSocket_Data` | Private state connecting UDP callbacks and native socket lifecycle to the asynchronous socket module. |
| `meshagent.microstack.ILibAsyncUDPSocket::in_addr` | IPv4 address storage used by socket and multicast options. |
| `meshagent.microstack.ILibAsyncUDPSocket::ip_mreq` | IPv4 multicast membership request. |
| `meshagent.microstack.ILibAsyncUDPSocket::ipv6_mreq` | IPv6 multicast membership request. |
| `meshagent.microstack.ILibAsyncUDPSocket::sockaddr` | Generic socket-address representation. |
| `meshagent.microstack.ILibAsyncUDPSocket::sockaddr_in` | IPv4 socket-address representation. |
| `meshagent.microstack.ILibAsyncUDPSocket::sockaddr_in6` | IPv6 socket-address representation and callback address shape. |

## API Summary

| API | Role |
| --- | --- |
| `ILibAsyncUDPSocket_CreateEx` | Create, bind, and attach an asynchronous UDP socket. |
| `ILibAsyncUDPSocket_SendTo` | Send a datagram through the asynchronous socket layer. |
| `ILibAsyncUDPSocket_GetSocket` | Retrieve the native descriptor. |
| `ILibAsyncUDPSocket_SetBroadcast` | Enable or disable IPv4 broadcast capability. |
| `ILibAsyncUDPSocket_JoinMulticastGroupV4` / `V6` | Join an IPv4 or IPv6 multicast group. |
| `ILibAsyncUDPSocket_DropMulticastGroupV4` / `V6` | Leave an IPv4 or IPv6 multicast group. |
| `ILibAsyncUDPSocket_SetMulticastInterface` | Select the outgoing multicast interface. |
| `ILibAsyncUDPSocket_SetMulticastTTL` | Set multicast hop or TTL scope. |
| `ILibAsyncUDPSocket_SetMulticastLoopback` | Enable or disable local multicast loopback. |
| `ILibAsyncUDPSocket_GetLocalInterface` / `SetLocalInterface` | Query or change local binding information through the async socket layer. |
| `ILibAsyncUDPSocket_GetLocalPort` | Obtain the bound local port. |
| `ILibAsyncUDPSocket_Resume` | Resume reads after receive backpressure. |
| `ILibAsyncUDPSocket_GetPendingBytesToSend` | Inspect queued send bytes. |
| `ILibAsyncUDPSocket_GetTotalBytesSent` / `ResetTotalBytesSent` | Read or reset send accounting. |

## Source Scope

This documentation is based on the supplied `microstack/ILibAsyncUDPSocket.c` implementation and `microstack/ILibAsyncUDPSocket.h` interface. The module tree identifies no child sub-modules beneath Microstack Asyncudpsocket, so the module is documented as a single transport component.