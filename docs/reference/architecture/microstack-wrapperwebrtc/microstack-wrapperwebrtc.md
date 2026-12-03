# Microstack Wrapperwebrtc

## Purpose

The Microstack Wrapperwebrtc module provides a C abstraction over Microstack's WebRTC transport. It converts between signaling representations, manages WebRTC connection and data-channel lifecycles, and exposes asynchronous callbacks for ICE candidates, SCTP connectivity, data delivery, acknowledgements, send-buffer completion, and closure.

The wrapper is intended for applications that already run an `ILib` chain and need a higher-level interface than the underlying STUN, DTLS, SCTP, and WebRTC primitives. The public API is declared by `microstack/ILibWrapperWebRTC.h` and implemented by `microstack/ILibWrapperWebRTC.c`.

## Scope and Operating Model

Microstack Wrapperwebrtc is a stateful, event-driven layer. A factory owns the shared network, STUN, TURN, and DTLS resources. Each connection created by the factory represents one WebRTC peer connection. Each data channel is associated with one connection and is also exposed as an `ILibTransport`, allowing it to participate in the broader Microstack transport model.

The implementation is compiled only when TLS support is enabled. The source is guarded by `MICROSTACK_NOTLS`, and its DTLS context is initialized through the Microstack crypto abstraction and OpenSSL-backed functions.

## Architecture Overview

```mermaid
flowchart LR
    App["Application"] --> Factory["WebRTC Connection Factory"]
    Factory --> Chain["ILib Chain"]
    Factory --> Stun["STUN and ICE"]
    Factory --> Turn["TURN Relay"]
    Factory --> Crypto["Crypto and DTLS"]
    Factory --> Conn["Peer Connections"]
    Conn --> Sctp["SCTP Data Transport"]
    Sctp --> Channels["Data Channels"]
    Channels --> App
    Conn --> Signaling["SDP and ICE Signaling"]
    Signaling --> App
```

The wrapper does not implement a signaling server. Instead, it generates and consumes SDP or the compact ICE offer block used by the surrounding application. The caller transports those values through its own signaling path and supplies the peer response to `ILibWrapper_WebRTC_Connection_SetOffer` or one of the factory `CreateConnectionEx` functions.

## Component Inventory

### Public API Components

The header defines the following public data structures and callback groups:

- `DataChannelCallbacks`, embedded in `ILibWrapper_WebRTC_DataChannel`, stores binary, string, and raw data handlers.
- `ILibWrapper_WebRTC_DataChannel` represents a peer-to-peer SCTP data channel, including its stream identifier, name, parent connection, callback state, and user data.
- `sockaddr`, `sockaddr_in`, and `sockaddr_in6` provide the socket address forms used for local ports, ICE candidates, STUN servers, and TURN endpoints.
- `util_cert` carries the certificate material used to initialize DTLS.

The public API also defines opaque factory and connection handles. Callers must treat these handles as implementation-owned objects and release them through the corresponding wrapper lifecycle functions.

### Implementation Components

- `ILibWrapper_WebRTC_ConnectionFactoryStruct` owns the Microstack chain link, STUN module, connection registry, connection identifiers, certificate and `SSL_CTX`, certificate thumbprint, and TURN configuration.
- `ILibWrapper_WebRTC_ConnectionStruct` owns one peer connection's DTLS session, ICE credentials and offer blocks, STUN server state, data-channel registry, connection flags, and event handlers.
- `parser_result` and `parser_result_field` are parser structures used while splitting SDP into lines and fields. They are supplied by the Microstack parser layer and are used by the wrapper's SDP conversion routines.

## Factory Lifecycle

A factory is created with `ILibWrapper_WebRTC_ConnectionFactory_CreateConnectionFactory` or `ILibWrapper_WebRTC_ConnectionFactory_CreateConnectionFactory2`. Creation performs the following work:

1. Allocates and registers the factory with the supplied Microstack chain.
2. Starts the shared STUN client on the requested local UDP port. A port of `0` requests an automatically selected port.
3. Initializes the DTLS context and certificate immediately, unless the caller passes `ILibWebWrapperWebRTC_ConnectionFactory_INIT_CRYPTO_LATER`.
4. Registers SCTP callbacks for connection, data, and send-completion events.
5. Registers WebRTC callbacks for data-channel creation, closure, acknowledgement, and offer updates.
6. Creates sparse-array registries for connections and their data channels.

When delayed crypto initialization is selected, the caller must invoke `ILibWrapper_WebRTC_ConnectionFactory_InitCrypto` before using connections that require DTLS. If no certificate is supplied, the implementation generates a self-signed certificate. The factory stores the SHA-256 certificate thumbprint for DTLS signaling.

Factory-level configuration includes:

- `ILibWrapper_WebRTC_ConnectionFactory_SetTurnServer` for disabling TURN or selecting a relay with credentials and connection flags.
- `ILibWrapper_WebRTC_ConnectionFactory_PerformSTUN` and `ILibWrapper_WebRTC_ConnectionFactory_Set_STUNHandler` for factory-level public-address discovery.
- `ILibWrapper_WebRTC_ConnectionFactory_SendRaw` for sending raw data through the shared STUN client.
- `ILibWrapper_WebRTC_ConnectionFactory_GetCTX` for retrieving the factory's DTLS context.
- `ILibWrapper_WebRTC_ConnectionFactory_RemoveFromChain` for asynchronously removing the factory and its associated chain objects.

Factory destruction first destroys all registered connections, then releases the DTLS context and certificate. The implementation uses the chain's destruction state to avoid disconnecting or invoking callbacks after the chain has begun shutting down.

## Connection Lifecycle

### Creation and Registration

`ILibWrapper_WebRTC_ConnectionFactory_CreateConnection` creates an empty connection and installs the caller's connection, data-channel, and send-completion callbacks. The `CreateConnection2` variant additionally reserves an extra memory partition for application-specific state.

Each connection receives a monotonically increasing identifier and is inserted into the factory's sparse-array registry. Its data channels are tracked in a second sparse array. The connection can store three caller-owned pointers through `ILibWrapper_WebRTC_Connection_SetUserData` and retrieve them with `ILibWrapper_WebRTC_Connection_GetUserData`.

`ILibWrapper_WebRTC_ConnectionFactory_CreateConnectionEx` and `CreateConnectionEx2` accept an existing compact ICE offer block. They either create a new connection and register the remote offer or locate an outstanding ICE offer and update its associated connection. This supports rendezvous flows where a compact signaling block is exchanged instead of a complete SDP document.

### Signaling and ICE

The wrapper supports both initiator and responder flows:

- `ILibWrapper_WebRTC_Connection_GenerateOffer` creates local ICE parameters, converts them to SDP, stores the compact local offer block, and optionally begins STUN candidate discovery.
- `ILibWrapper_WebRTC_Connection_SetOffer` parses a received SDP offer or answer, extracts ICE credentials, the DTLS fingerprint, and UDP candidates, updates the STUN state, and returns a counter-offer SDP.
- `ILibWrapper_WebRTC_Connection_GetLocalOfferBlock` exposes the compact local block for application signaling.
- `ILibWrapper_WebRTC_Connection_AddServerReflexiveCandidateToLocalSDP` regenerates SDP with a discovered server-reflexive candidate.
- `ILibWrapper_WebRTC_Connection_CreateLocalParameters_ICE`, `GetLocalParameters_ICE`, and `GetLocalParameters_DTLS` expose individual signaling parameters for integrations that construct their own signaling messages.

The parser accepts SDP lines separated by either line-ending style after normalizing them. It recognizes DTLS setup direction, ICE username fragments, ICE passwords, SHA-256 fingerprints, and UDP component-one candidates. IPv4 candidate addresses are compacted into six-byte address-and-port records. Missing ICE credentials or fingerprints cause parsing to fail.

STUN server lists are configured per connection using `ILibWrapper_WebRTC_Connection_SetStunServers`. Each server may include an explicit port; otherwise port `3478` is used. Resolution and STUN attempts are tracked per server, and the candidate callback receives either a discovered public address or `NULL` when no further candidate is available.

### Connection State and Cleanup

`ILibWrapper_WebRTC_Connection_IsConnected` reports the SCTP connection state. The underlying WebRTC layer invokes the wrapper's connect sink when DTLS/SCTP state changes. The wrapper records the state, determines DTLS initiator direction, and forwards the event to the application.

`ILibWrapper_WebRTC_Connection_Disconnect` closes an active DTLS/SCTP session or immediately cleans up an unconnected connection. `ILibWrapper_WebRTC_Connection_DestroyConnection` releases ICE state, STUN server copies, offer blocks, data channels, and the connection allocation. A closed DTLS session triggers the same cleanup path after the disconnect callback, provided the chain is still running.

The `Pause` and `Resume` operations delegate to SCTP and are useful when inbound processing must be temporarily buffered. `GetRawTransport` exposes the underlying transport, while `GetChain` returns the parent Microstack chain.

## Data-Channel Model

A data channel is created with `ILibWrapper_WebRTC_DataChannel_Create` or `CreateEx`. The first function selects the next available stream identifier according to DTLS client/server stream parity. The second accepts an explicit stream identifier. Both functions allocate the channel, register it in the connection's sparse array, initialize its transport header, and ask the underlying WebRTC layer to open the channel.

The channel exposes three receive paths:

- Binary data invokes `OnBinaryData` when the payload type is `53`.
- String data invokes `OnStringData` when the payload type is `51`.
- Raw data invokes `OnRawData` for every payload type and includes the type value.

The acknowledgement callback is invoked when the remote peer acknowledges a locally created channel. The close callback is invoked when the channel is removed because the remote side or the local connection closed it.

Sending is available through:

- `ILibWrapper_WebRTC_DataChannel_Send` for binary data.
- `ILibWrapper_WebRTC_DataChannel_SendString` for string data.
- `ILibWrapper_WebRTC_DataChannel_SendEx` for an explicit payload type.

All three functions return `ILibTransport_DoneState` from the underlying SCTP send operation. A channel also acts as an `ILibTransport`: its transport header identifies it with `ILibTransports_WebRTC_DataChannel`, routes send and close operations back to the wrapper, and reports pending SCTP bytes. Connection-level send-completion notifications are forwarded to the connection callback and to each channel's transport send-completion handler.

`ILibWrapper_WebRTC_DataChannel_Close` requests a channel close through the underlying WebRTC implementation. `ILibWrapper_WebRTC_Connection_CloseAllDataChannels` closes every channel associated with a connection. The wrapper frees channel metadata and names only during its controlled destruction path.

## End-to-End Flow

```mermaid
sequenceDiagram
    participant App as "Application"
    participant Factory as "Connection Factory"
    participant ICE as "STUN and ICE"
    participant Peer as "Remote Peer"
    participant SCTP as "DTLS and SCTP"
    participant Channel as "Data Channel"

    App->>Factory: Create factory on ILib chain
    Factory->>ICE: Start shared STUN module
    Factory->>SCTP: Register transport callbacks
    App->>Factory: Create peer connection
    App->>ICE: Generate local offer
    ICE-->>App: Return SDP and ICE data
    App->>Peer: Exchange signaling data
    Peer-->>App: Return SDP answer or offer
    App->>Factory: Set received offer
    Factory->>ICE: Register remote ICE credentials
    ICE->>SCTP: Establish DTLS and SCTP
    SCTP-->>App: Connection callback, connected
    Peer->>Channel: Open or acknowledge data channel
    Channel-->>App: Data-channel callback
    App->>Channel: Send typed payload
    Channel->>SCTP: Send SCTP message
    SCTP-->>App: Data callback or send-completion callback
```

## Signaling Representation

The wrapper uses two related representations:

1. **SDP**, which is suitable for exchange with a WebRTC peer. The generated SDP includes ICE credentials, a SHA-256 DTLS fingerprint, DTLS setup role, the WebRTC data-channel media description, and host, server-reflexive, or relay candidates.
2. **Compact ICE offer blocks**, which are internal binary records containing a version, flags, ICE username and password, DTLS fingerprint, candidate records, and optional relay endpoint data.

`ILibWrapper_SdpToBlock` validates and compacts the relevant SDP fields. `ILibWrapper_BlockToSDPEx` reconstructs SDP and can add a server-reflexive candidate or relay candidate. Credential-only modes avoid generating a complete SDP when the caller only needs ICE username and password values.

Because these buffers contain length-prefixed and binary fields, callers should use the returned lengths rather than assume C string termination. Buffers returned as allocated SDP strings or credential strings must be released according to the allocation contract of the surrounding Microstack code.

## Dependencies and Integration Boundaries

The module tree identifies the following direct integration boundaries:

- **Microstack WebRTC:** supplies ICE, STUN, TURN, DTLS, SCTP, WebRTC data-channel operations, and lower-level WebRTC callbacks.
- **Microstack Async Socket:** supplies transport and socket abstractions used by the wrapper's transport bridge and address handling.
- **Microstack Crypto:** supplies `util_cert`, OpenSSL initialization, certificate creation, certificate ownership, and certificate cleanup.
- **Microstack Parsers:** supplies `parser_result`, `parser_result_field`, string replacement, tokenization, sparse arrays, stacks, chain links, memory helpers, and chain scheduling.
- **Microstack Remote Logging:** records SCTP data-channel activity and ICE or SDP transitions through the chain logger.
- **OpenSSL:** supplies `SSL_CTX` and DTLS context operations behind the Microstack crypto layer.

The wrapper therefore coordinates lower-level networking rather than replacing it. Applications should configure the chain and signaling path outside this module, then use the factory and connection callbacks as the integration surface.

## Resource Ownership and Safety Notes

- Factory and connection handles are opaque; do not allocate, copy, or free their implementation structures directly.
- A connection owns its copied STUN server names, offer blocks, sparse-array data-channel registry, and callback state.
- A data channel owns its copied channel name and transport metadata until the wrapper destroys it.
- Certificate ownership can remain with the caller when a certificate is supplied; the factory marks that relationship through the crypto certificate flags.
- The wrapper uses locks around sparse-array access when creating, finding, or removing data channels.
- Connection destruction clears associated ICE state and unregisters the local ICE username from the STUN/WebRTC user-object map.
- Callbacks may initiate shutdown. The implementation checks whether the parent chain is being destroyed to avoid duplicate destruction or callbacks during teardown.

## Configuration and Diagnostics

The factory local UDP port controls the socket used for ICE and DTLS. TURN can be disabled or configured globally for all connections created by the factory. STUN discovery can be configured at factory scope or with a per-connection server list.

When `_WEBRTCDEBUG` is enabled, `ILibWrapper_WebRTC_Connection_Debug_Set` attaches a named debug event handler and `ILibWrapper_WebRTC_ConnectionFactory_SetSimulatedLossPercentage` can inject inbound loss for testing. Normal operation also emits remote log messages for received data, channel closure, and SDP or ICE offer processing.

## Practical Integration Sequence

1. Create or obtain an `ILib` chain.
2. Create a WebRTC connection factory and choose immediate or delayed crypto initialization.
3. Configure TURN or factory-level STUN behavior if required.
4. Create a connection with callbacks for state, data channels, and send completion.
5. Generate an offer or apply a received offer.
6. Exchange the returned SDP or compact offer block through the application's signaling mechanism.
7. Forward discovered candidates and the peer response through the wrapper API.
8. Create or accept data channels after the connection callback reports success.
9. Send data using the typed data-channel methods and process receive callbacks.
10. Close channels and disconnect the connection before removing the factory or stopping the chain.

## Limitations and Contract Details

The implementation is a C callback API rather than a thread-safe session abstraction. Callbacks execute in the context of the Microstack chain and should avoid blocking work. SDP parsing focuses on the fields required by this wrapper and on UDP candidates; unsupported or incomplete descriptions are rejected or may not produce usable candidates. The compact signaling block is an internal representation and should be treated as opaque by callers except through the provided conversion and accessor functions.

The module does not provide application-level authentication, signaling transport, authorization, or message framing. Those concerns remain with the caller and the higher-level protocol built on top of the data channels.
