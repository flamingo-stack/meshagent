# Microstack Multicastsocket

## Overview

The Microstack Multicastsocket module provides a chain-managed UDP transport for IPv4 and IPv6 multicast traffic. It builds on the Microstack asynchronous UDP socket layer and exposes a small C API for creating a multicast listener, sending multicast or unicast datagrams, refreshing interface membership, changing the multicast time-to-live value, and emitting Wake-on-LAN packets.

The module is implemented by `microstack/ILibMulticastSocket.c` and declared by `microstack/ILibMulticastSocket.h`. Its state is represented by `ILibMulticastSocket_StateModule`, while `sockaddr`, `sockaddr_in`, and `sockaddr_in6` carry the platform-independent, IPv4, and IPv6 endpoint data used by the API.

## Responsibilities

The Microstack Multicastsocket module is responsible for:

- Creating IPv4 and IPv6 asynchronous UDP listeners for a supplied multicast group.
- Joining the configured group on every currently available local IPv4 interface.
- Joining the configured IPv6 group on every currently available IPv6 interface index.
- Forwarding received datagrams to the caller's `ILibAsyncUDPSocket_OnData` callback.
- Filtering IPv4-mapped traffic received through the IPv6 listener so IPv4 packets are not delivered twice.
- Sending multicast traffic on all configured protocol families and interfaces.
- Sending a datagram directly to an IPv4 or IPv6 unicast destination.
- Rebuilding interface-specific sockets when local interface membership changes.
- Cleaning up sockets and interface lists when the parent chain is destroyed.
- Constructing and transmitting Wake-on-LAN magic packets.

## Architecture Overview

The module is a coordinator above the asynchronous UDP implementation. It keeps one shared IPv4 listener and one shared IPv6 listener for reception, then creates additional IPv4 interface-specific UDP sockets when it joins the multicast group. IPv6 membership is managed by joining the group on each discovered interface index.

```mermaid
flowchart LR
    Chain["Microstack Chain"] --> Module["ILibMulticastSocket State"]
    Module --> UDP4["Async UDP IPv4 Listener"]
    Module --> UDP6["Async UDP IPv6 Listener"]
    Module --> V4Sockets["IPv4 Interface Sockets"]
    Module --> Interfaces["Local Interface Discovery"]
    UDP4 --> Callback["Application OnData Callback"]
    UDP6 --> Callback
    V4Sockets --> Callback
    Module --> Send["Multicast, Unicast, and Wake-on-LAN"]
```

The module relies on the Microstack asynchronous UDP and chain facilities supplied by neighboring Microstack components. Those dependencies provide socket creation, event dispatch, multicast membership operations, socket extraction, safe chain removal, and local interface enumeration.

## State Model

`ILibMulticastSocket_StateModule` is the central runtime object. Its fields fall into five groups:

| State Group | Representative Fields | Purpose |
| --- | --- | --- |
| Chain integration | `ChainLink` | Registers the module with the parent chain and installs destruction handling. |
| UDP transports | `UDPServer`, `UDPServer6`, `UDPServers` | Stores the shared IPv4 and IPv6 listeners plus IPv4 interface-specific sockets. |
| Application context | `User`, `Tag`, `OnData` | Carries callback state and user-owned context. `Tag` is reserved in the state structure but is not used by the shown implementation. |
| Transmission policy | `TTL`, `Loopback`, `LocalPort` | Controls multicast hop scope, local loopback behavior, and the UDP port. |
| Membership state | `MulticastAddr`, `MulticastAddr6`, `AddressListV4`, `IndexListV6` | Stores group endpoints and the local interfaces on which membership is active. |

The IPv4 address list contains concrete local interface addresses. The IPv6 list contains interface indexes, because IPv6 multicast membership is selected by interface index rather than by an IPv4-style local address list.

## Lifecycle

### Creation

`ILibMulticastSocket_Create` allocates and zero-initializes the module state, records the chain and callback configuration, and prepares wildcard IPv4 and IPv6 bind addresses for `LocalPort`.

When an IPv4 multicast address is supplied, the function creates an asynchronous IPv4 UDP listener, stores the group address, applies the default TTL of `4`, configures loopback, and labels the listener with chain metadata `ILibMulticastSocketListener_v4`. When an IPv6 multicast address is supplied, it creates the corresponding IPv6 listener and applies IPv6 multicast hops and loopback settings.

On non-NACL builds, creation immediately calls `ILibMulticastSocket_ResetMulticast` to discover local interfaces and establish per-interface membership. The completed module is then added to the parent chain.

The `BufferSize` argument is accepted for API compatibility but is not used by the current implementation.

### Runtime Operation

The asynchronous UDP layer invokes one of two internal receive handlers:

- `UDPSocket_OnDataV4` forwards IPv4 data directly to the configured callback.
- `UDPSocket_OnDataV6` drops IPv4-mapped IPv6 source addresses, then forwards native IPv6 data to the callback.

Sending is selected by address family. `ILibMulticastSocket_Broadcast` sends to the configured IPv6 group first and then the IPv4 group. `ILibMulticastSocket_BroadcastIF` applies the same order while restricting IPv4 transmission to a requested local interface family when one is supplied.

### Interface Refresh

`ILibMulticastSocket_ResetMulticast` compares the current local IPv4 address list and IPv6 interface-index list with the lists stored in the module. If neither list changed, it returns without rebuilding sockets. If a change is detected, it removes the existing interface-specific IPv4 sockets from the chain, frees the old lists, discovers the new interfaces, and rejoins the configured groups.

Passing a nonzero `cleanuponly` value skips discovery and membership recreation. This mode is used by the destruction handler.

### Destruction

When the parent chain destroys the module, `ILibMulticastSocket_Destroy` calls `ILibMulticastSocket_ResetMulticast` in cleanup-only mode. This removes interface-specific sockets and frees the tracked interface arrays. The shared listener sockets are chain-managed and are therefore associated with the parent chain lifecycle.

## Receive Flow

```mermaid
sequenceDiagram
    participant Network as "Network"
    participant Socket as "Async UDP Socket"
    participant Module as "Multicast Module"
    participant App as "Application Callback"

    Network->>Socket: Receive UDP datagram
    Socket->>Module: Invoke protocol-specific handler
    alt IPv6 source is IPv4-mapped
        Module-->>Socket: Ignore duplicate traffic
    else Datagram is accepted
        Module->>App: Invoke OnData with buffer, length, source, and context
        App-->>Module: Return pause decision
    end
```

The callback receives the asynchronous socket module, payload buffer and length, remote interface address, the user context supplied during creation, callback-specific secondary data, and a pause flag. The module does not copy the received payload before invoking the callback.

## Multicast Membership Flow

```mermaid
flowchart TD
    Refresh["Refresh Membership"] --> Discover4["Discover IPv4 Addresses"]
    Refresh --> Discover6["Discover IPv6 Interface Indexes"]
    Discover4 --> Compare["Compare With Stored Membership"]
    Discover6 --> Compare
    Compare -->|"No Changes"| Keep["Keep Existing Sockets"]
    Compare -->|"Changed"| Remove["Remove IPv4 Interface Sockets"]
    Remove --> Join4["Join IPv4 Group Per Interface"]
    Remove --> Join6["Join IPv6 Group Per Interface Index"]
    Join4 --> Active["Updated Membership"]
    Join6 --> Active
```

For IPv4, the module creates one interface-specific asynchronous UDP socket per discovered local address, joins the same multicast group on each socket, and sets the local interface on the socket. Each socket is tagged with `ILibMulticastSocket_v4` metadata.

For IPv6, the module uses the shared IPv6 listener and calls the asynchronous UDP membership function once for every discovered interface index. The IPv6 listener is tagged with `ILibMulticastSocketListener_v6` metadata.

## Sending Behavior

### Multicast Broadcast

`ILibMulticastSocket_Broadcast` transmits the same payload `count` times on each configured multicast family. IPv6 is attempted first. The IPv6 path selects each stored interface index with `IPV6_MULTICAST_IF`; the IPv4 path iterates through stored local interfaces and selects each matching interface with `IP_MULTICAST_IF`.

`ILibMulticastSocket_BroadcastIF` accepts a local socket address filter. A null filter permits both families. An IPv6 filter permits IPv6 transmission, while an IPv4 filter permits IPv4 transmission. The current IPv6 helper explicitly ignores the interface filter and transmits through every stored IPv6 interface index; callers should not assume that an IPv6 filter narrows the operation.

### Unicast Transmission

`ILibMulticastSocket_Unicast` chooses the shared IPv4 or IPv6 listener according to `target->sa_family` and calls `sendto`. It returns the platform send result, or `-1` for an unsupported address family.

### Wake-on-LAN

`ILibMulticastSocket_WakeOnLan` builds a 102-byte magic packet containing six `0xFF` bytes followed by sixteen repetitions of the six-byte MAC address. It sends the packet twice to IPv4 broadcast port `16990`, then sends it once through the configured multicast paths on each iteration. The IPv4 broadcast path is local-subnet oriented, while multicast delivery depends on active group membership and network routing.

## Configuration And Platform Behavior

### TTL And Loopback

The module initializes `TTL` to `4` and records the caller's `loopback` setting. IPv4 uses `IP_MULTICAST_TTL` and `IP_MULTICAST_LOOP`; IPv6 uses `IPV6_MULTICAST_HOPS` and `IPV6_MULTICAST_LOOP`.

`ILibSetTTL` updates the stored TTL and applies it to the shared IPv4 and IPv6 sockets on supported builds. It should be called after creation when the default scope is not appropriate for the deployment.

### Socket Reuse And Windows Handling

Sockets are created through `ILibAsyncUDPSocket_CreateEx` with shared reuse enabled. On Winsock 2 builds, the module disables the UDP connection-reset behavior using `SIO_UDP_CONNRESET`, preventing an invalid destination port from stopping continued UDP operation.

NACL builds omit selected socket-option and membership-refresh operations. Platform-specific address representations are abstracted through the standard socket structures and the conditional Winsock definitions in the implementation.

## Public API Reference

| Function | Purpose |
| --- | --- |
| `ILibMulticastSocket_Create` | Creates a chain-managed module, optional IPv4 and IPv6 listeners, and initial multicast memberships. |
| `ILibMulticastSocket_Unicast` | Sends one datagram to an IPv4 or IPv6 destination. |
| `ILibMulticastSocket_Broadcast` | Sends a payload through every configured multicast family and interface. |
| `ILibMulticastSocket_BroadcastIF` | Sends through multicast families selected by the supplied local-interface address family. |
| `ILibMulticastSocket_ResetMulticast` | Detects interface changes and rebuilds multicast memberships, or performs cleanup-only removal. |
| `ILibMulticastSocket_WakeOnLan` | Sends a Wake-on-LAN magic packet over IPv4 broadcast and multicast paths. |
| `ILibSetTTL` | Changes the multicast hop or TTL value on the active listeners. |

### Creation Contract

The caller supplies:

- A valid Microstack chain.
- A local UDP port.
- An optional IPv4 multicast endpoint.
- An optional IPv6 multicast endpoint.
- An `ILibAsyncUDPSocket_OnData` callback.
- An opaque user context.
- A loopback policy.

At least one multicast address should be supplied for useful operation. The function returns a module pointer on success and `NULL` if allocation or required listener creation fails.

## Dependencies And Integration

The Microstack Multicastsocket module directly uses the following neighboring facilities:

- `ILibParsers`: chain links, chain registration, metadata, safe removal, memory helpers, and local-interface discovery.
- `ILibAsyncUDPSocket`: asynchronous UDP socket creation, callback dispatch, multicast membership, local-interface binding, and native socket access.
- `ILibAsyncSocket`: shared socket and address definitions used by the public header and implementation.
- Platform socket APIs: `sendto`, `setsockopt`, IPv4 and IPv6 multicast options, Winsock control operations, and standard socket address structures.

It is a transport primitive rather than a complete discovery protocol. Higher-level modules are expected to define packet formats, group addresses, retry behavior, and application-level filtering.

## Operational Considerations

- Keep the module attached to the same chain that owns the asynchronous UDP event loop.
- Ensure local interface discovery is refreshed when network adapters appear, disappear, or change addresses. `ILibMulticastSocket_ResetMulticast` is designed for that purpose.
- Treat the callback buffer as transient and process or copy it before returning if data must survive the callback.
- Use a conservative TTL for local-network discovery and increase it only when routed multicast is intentional.
- Consider loopback behavior when the sender should or should not receive its own multicast datagrams.
- Validate the MAC address passed to `ILibMulticastSocket_WakeOnLan`; the function expects six bytes and does not parse a textual representation.
- Review platform-specific socket behavior when building for NACL, Winsock, or systems with multiple active IPv4 and IPv6 interfaces.

## Source Components

The module's documented core components are:

- `meshagent.microstack.ILibMulticastSocket::ILibMulticastSocket_StateModule`
- `meshagent.microstack.ILibMulticastSocket::in_addr`
- `meshagent.microstack.ILibMulticastSocket::sockaddr`
- `meshagent.microstack.ILibMulticastSocket::sockaddr_in`
- `meshagent.microstack.ILibMulticastSocket::sockaddr_in6`

Together, these components represent the module state, IPv4 address storage, and the generic, IPv4, and IPv6 socket address types required to operate the multicast transport.
