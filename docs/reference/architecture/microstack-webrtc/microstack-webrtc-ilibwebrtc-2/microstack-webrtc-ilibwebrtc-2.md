# Microstack Webrtc Ilibwebrtc 2

The Microstack Webrtc Ilibwebrtc 2 module is the platform-addressing slice of the Microstack WebRTC interface. It groups the socket address types used by ICE, STUN, TURN, and ORTC operations in `microstack/ILibWebRTC.h`:

- `meshagent.microstack.ILibWebRTC::sockaddr`
- `meshagent.microstack.ILibWebRTC::sockaddr_in`
- `meshagent.microstack.ILibWebRTC::sockaddr_in6`

The module does not introduce connection-management functions or protocol state machines of its own. Instead, these address structures form the common endpoint representation passed through the broader Microstack WebRTC API. The surrounding WebRTC implementation uses them to represent generic socket endpoints, IPv4 endpoints, and IPv6 endpoints.

## Scope and Source

The module is represented by the declarations in [`microstack/ILibWebRTC.h`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibWebRTC.h). The header places the declarations inside the `ILibWebRTC` API area and exposes them alongside STUN, ICE, ORTC, SCTP, DTLS, and TURN operations.

This documentation describes the three address types as they are used by the supplied header. Their field layouts are not defined in the supplied component excerpt, so consumers should use the platform socket definitions and the public API signatures rather than assuming a custom Microstack layout.

## Role in the WebRTC Stack

A WebRTC peer connection must discover and exchange network candidates before it can establish a transport. The address types in this module carry the endpoints involved in that process:

- `sockaddr` provides a generic address pointer type for APIs that can accept more than one address family.
- `sockaddr_in` represents IPv4 endpoints, including STUN servers and TURN server connection targets.
- `sockaddr_in6` represents IPv6-capable endpoints and is used by ORTC candidate handling, TURN relay addresses, permissions, channel bindings, and received peers.

The structures are data carriers. Parsing, NAT discovery, ICE negotiation, relay allocation, and data transfer are implemented by the larger Microstack WebRTC module and its networking dependencies.

```mermaid
flowchart LR
    App["Application"] --> WebRTC["Microstack WebRTC"]
    WebRTC --> ICE["ICE and STUN"]
    WebRTC --> TURN["TURN Relay"]
    WebRTC --> ORTC["ORTC Candidate API"]
    ICE --> IPv4["sockaddr_in"]
    TURN --> IPv4
    TURN --> IPv6["sockaddr_in6"]
    ORTC --> IPv6
    WebRTC --> Generic["sockaddr"]
```

## Address Type Model

The three types form a generic-to-specific addressing model. Code that only needs to pass an endpoint through a socket API can use `sockaddr`. Code that needs an address-family-specific value uses `sockaddr_in` or `sockaddr_in6`.

```mermaid
classDiagram
    class sockaddr {
        Generic socket address representation
    }
    class sockaddr_in {
        IPv4 socket address representation
    }
    class sockaddr_in6 {
        IPv6 socket address representation
    }
    sockaddr <|-- sockaddr_in
    sockaddr <|-- sockaddr_in6
```

The diagram expresses the API relationship rather than C language inheritance. These are C socket address structures, not object-oriented subclasses.

## Components

### `sockaddr`

`meshagent.microstack.ILibWebRTC::sockaddr` is the generic socket address representation. The header uses it where the operation accepts an endpoint without requiring the caller to select IPv4 or IPv6 in the function signature.

The supplied API uses this type in `ILibStunClient_SendData` and `ILib_Stun_SendAttributeChangeRequest`. In both cases, the caller supplies an endpoint together with protocol-specific data or flags.

| Use | API | Purpose |
|---|---|---|
| Generic STUN transmission | `ILibStunClient_SendData` | Sends a buffer toward a selected target address. |
| STUN diagnostics | `ILib_Stun_SendAttributeChangeRequest` | Sends a diagnostic attribute-change request to a STUN server. |

### `sockaddr_in`

`meshagent.microstack.ILibWebRTC::sockaddr_in` is the IPv4 endpoint representation. It is used for server-facing operations where the supplied API specifically models the server as an IPv4 socket address.

The header uses it for:

- STUN result reporting through `ILibStunClient_OnResult`, where `PublicIP` identifies the discovered public IPv4 endpoint.
- STUN behavior and connectivity checks through `ILibStunClient_PerformNATBehaviorDiscovery` and `ILibStunClient_PerformStun`.
- TURN server connection setup through `ILibTURN_ConnectTurnServer`.

### `sockaddr_in6`

`meshagent.microstack.ILibWebRTC::sockaddr_in6` is the IPv6-capable endpoint representation used by the newer or dual-stack portions of the API.

The header uses it for:

- ORTC remote candidate registration through `ILibORTC_AddRemoteCandidate`.
- TURN allocation results through `ILibTURN_OnAllocateHandler`.
- TURN data indications and channel data peer identification.
- TURN permissions and channel bindings.
- TURN address encoding and decoding through the XOR-mapped-address helpers.
- TURN server configuration through `ILibWebRTC_SetTurnServer`.

## Endpoint Flow

The structures move through the WebRTC stack as candidate and relay information is discovered. The generic type is useful at the send boundary, while the IPv4 and IPv6-specific types are used by negotiation and TURN operations.

```mermaid
sequenceDiagram
    participant App as Application
    participant Stun as STUN and ICE
    participant Turn as TURN Client
    participant Peer as Remote Peer
    App->>Stun: Start client and configure callbacks
    App->>Stun: Provide sockaddr_in STUN server
    Stun-->>App: Report public sockaddr_in endpoint
    Stun->>Peer: Exchange ICE candidates
    App->>Turn: Connect using sockaddr_in server
    Turn-->>App: Return sockaddr_in6 relayed endpoint
    App->>Turn: Add sockaddr_in6 permission or binding
    Turn->>Peer: Send relay data
```

## API Touchpoints

The module's types are consumed by the following public operations in `ILibWebRTC.h`.

### STUN and ICE

- `ILibStunClient_OnResult` reports the discovered public address as `struct sockaddr_in*`.
- `ILibStunClient_PerformNATBehaviorDiscovery` accepts a `struct sockaddr_in*` STUN server.
- `ILibStunClient_PerformStun` accepts a `struct sockaddr_in*` STUN server.
- `ILibStunClient_SendData` accepts a generic `struct sockaddr*` target.
- `ILib_Stun_SendAttributeChangeRequest` accepts a generic `struct sockaddr*` target.

These operations use the address types at the network boundary. ICE offer generation and parsing operate on serialized candidate data, but the resulting connectivity checks eventually resolve to socket address values.

### ORTC

`ILibORTC_AddRemoteCandidate` accepts a `struct sockaddr_in6*` candidate. This makes the IPv6-capable address type the handoff point between remote candidate management and the underlying socket transport.

### TURN

TURN uses both IPv4 and IPv6-specific forms:

- `ILibTURN_ConnectTurnServer` receives an IPv4 TURN server address.
- `ILibTURN_OnAllocateHandler` returns an IPv6-capable relayed transport address.
- `ILibTURN_OnDataIndicationHandler` identifies the remote peer with `sockaddr_in6`.
- `ILibTURN_CreatePermission` accepts one or more IPv6-capable peer addresses.
- `ILibTURN_CreateChannelBinding` binds a channel number to an IPv6-capable peer.
- `ILibTURN_SendIndication` sends data to an IPv6-capable peer.
- `ILibTURN_CreateXORMappedAddress` and `ILibTURN_GetXORMappedAddress` encode or decode an IPv6-capable endpoint representation.
- `ILibWebRTC_SetTurnServer` configures a TURN server using `sockaddr_in6`.

## Data and Ownership Boundaries

The address types themselves do not own memory, open sockets, or manage lifetimes. Ownership concerns in the surrounding API apply to the data buffers and opaque module handles, not to these address values as standalone structures.

Callers should follow these boundaries:

1. Keep an address value valid for the duration required by the called operation and callback contract.
2. Pass the address family expected by each API. Do not substitute `sockaddr_in` for an operation declared with `sockaddr_in6`, or vice versa.
3. Treat callback address pointers as API-provided views unless the broader implementation explicitly documents copying behavior.
4. Use the generic `sockaddr` form only for APIs declared to accept it.
5. Avoid changing address storage while an asynchronous STUN or TURN operation may still reference it.

## Dependency Context

The header includes `ILibAsyncSocket.h` and, when TLS support is enabled, OpenSSL's SSL declarations. The address types are part of the socket-facing contract between those lower-level facilities and the WebRTC protocols.

```mermaid
flowchart TD
    Socket["ILibAsyncSocket"] --> Address["Socket address types"]
    Address --> Stun["STUN and ICE"]
    Address --> Ortc["ORTC"]
    Address --> Turn["TURN"]
    TLS["OpenSSL SSL context"] --> Stun
    TLS --> Turn
    Stun --> Dtls["DTLS and SCTP"]
    Turn --> Dtls
```

The header is guarded by `___ILIBWEBRTC___` and excludes the WebRTC declarations when `MICROSTACK_NOTLS` is defined. That build condition is broader than the address structures alone because the same header also declares TLS-dependent WebRTC functionality.

## Typical Processing Path

```mermaid
flowchart TD
    Start["Receive server or peer endpoint"] --> Family{{"Which address family?"}}
    Family -->|"IPv4"| V4["Store as sockaddr_in"]
    Family -->|"IPv6"| V6["Store as sockaddr_in6"]
    Family -->|"Generic API boundary"| Generic["Pass as sockaddr"]
    V4 --> Operation["Run STUN, TURN, or socket operation"]
    V6 --> Operation
    Generic --> Operation
    Operation --> Callback["Deliver result through callback"]
    Callback --> End["Continue ICE or relay processing"]
```

## Integration Guidance

When integrating with the surrounding Microstack WebRTC APIs:

- Include the public WebRTC header through the project's normal include path.
- Use the platform-defined socket address structures expected by the declarations.
- Initialize the address family and endpoint fields according to the platform socket API before passing an address to STUN, TURN, or ORTC functions.
- Match callback signatures exactly, especially where a callback reports `sockaddr_in*` or `sockaddr_in6*`.
- Preserve the distinction between an address used to reach a server and an address reported as a discovered or relayed endpoint.
- Treat an address conversion as a semantic operation: converting an IPv4 endpoint to an IPv6-capable representation must follow the platform's supported mapping rules, not an arbitrary memory cast.

## Relationship to the Module Tree

Microstack Webrtc Ilibwebrtc 2 is a child of Microstack Webrtc Ilibwebrtc in the module tree. Its parent contains the broader protocol data structures, including STUN, ICE, TURN, and SCTP state types. The sibling Microstack Webrtc module contains the wider WebRTC implementation surface, while Microstack Asyncsocket supplies the lower-level asynchronous socket abstraction.

This child module should therefore be treated as a focused type boundary. It documents the endpoint representations needed by the parent protocol implementation rather than duplicating the parent module's negotiation, DTLS, SCTP, or data-channel behavior.

## Limitations of the Supplied Component View

The supplied component code identifies the three address types but does not include their platform-level field definitions or implementation bodies. Consequently, this module documentation does not prescribe field offsets, byte order, padding, or platform-specific aliases. Those details belong to the socket API and target platform headers used when compiling `ILibWebRTC.h`.

For the complete runtime behavior, inspect the parent Microstack WebRTC implementation and the platform socket layer together with this address-type boundary.
