# Microstack Webrtc Ilibwebrtc

The Microstack Webrtc Ilibwebrtc module is the protocol and session engine behind the Microstack WebRTC implementation. It combines STUN and ICE connectivity checks, optional TURN relay transport, DTLS protection, SCTP transport, and WebRTC data-channel lifecycle management in `microstack/ILibWebRTC.c`.

The module is implemented as a Microstack chain component. It owns UDP listeners, a TURN client, timer-driven protocol work, ICE offer state, and DTLS/SCTP peer sessions. The exported operations allow a caller to create an encoded ICE offer, apply a remote offer or answer, configure security and TURN, register callbacks, send data, pause or resume inbound delivery, and close sessions or data channels.

## Scope And Build Conditions

The implementation is compiled only when both WebRTC and TLS support are enabled. The primary implementation is enclosed by `NO_WEBRTC` and `MICROSTACK_NOTLS` guards. The file also contains a CRC32C implementation used by SCTP when the embedded zlib-compatible implementation is available.

The module expects the Microstack runtime and protocol services represented by these includes:

- `ILibParsers.h` supplies common memory, linked-list, sparse-array, timer, chain, and utility operations.
- `ILibAsyncSocket.h` and `ILibAsyncUDPSocket.h` supply UDP and TCP-style asynchronous transport.
- `ILibCrypto.h` supplies cryptographic utilities used for credentials and related operations.
- `ILibRemoteLogging.h` supplies protocol-level diagnostics.
- `ILibWebRTC.h` supplies public WebRTC types, callback declarations, data-channel constants, and transport declarations.
- `ILibWebServer.h` is used only when the remote logging server is enabled.

The implementation uses OpenSSL types and APIs for DTLS, BIO buffers, certificate digesting, and HMAC operations. It also uses socket address types for IPv4 and IPv6 endpoint handling.

## Architecture Overview

A single `ILibStun_Module` coordinates the module. It owns the UDP sockets and timers, maintains up to `ILibSTUN_MaxSlots` ICE and DTLS slots, and routes inbound packets to STUN, DTLS, or SCTP processing.

```mermaid
flowchart TD
    App["Application"] --> API["WebRTC And SCTP API"]
    API --> Module["ILibStun_Module"]
    Module --> ICE["STUN And ICE State"]
    Module --> DTLS["DTLS Sessions"]
    DTLS --> SCTP["SCTP Associations"]
    SCTP --> Channels["WebRTC Data Channels"]
    Module --> UDP["Async UDP Sockets"]
    Module --> TURN["TURN Client"]
    TURN --> Relay["TURN Relay"]
    Module --> Timer["Microstack Timers"]
    Module --> Logging["Remote Logging"]
```

The module does not represent media tracks or an audio/video pipeline. The visible data-plane implementation is focused on WebRTC data channels carried over SCTP inside DTLS, with UDP or TURN used as the network path.

## Core State Model

### STUN And ICE State

`ILibStun_IceState` represents one local or remote ICE offer slot. It stores:

- Remote ICE username and key, including their lengths.
- The encoded offer block and its version and flags.
- Local host candidates and per-candidate response flags.
- A tie-breaker and role information identifying the controlling or controlled side.
- The DTLS certificate hash advertised by the peer.
- The associated DTLS session slot, creation time, and optional application user object.
- Addresses from which authenticated STUN requests were received.

The module limits offer age to `ILibSTUN_MaxOfferAgeSeconds`, which is 60 seconds in the implementation. Slots can be reused when an offer has expired and does not have an active DTLS session. An incoming offer can also update an existing slot when its remote username and key identify the same logical exchange.

### Module-Level State

`ILibStun_Module` is the chain-owned controller. Important fields include:

- IPv4 and, on Windows, IPv6 UDP socket handles.
- The base timer and linked list of STUN result subscribers.
- STUN server addresses and NAT-discovery results.
- The local security context and SHA-256 certificate thumbprint.
- ICE and DTLS session slot arrays.
- SCTP, WebRTC data-channel, and offer-update callbacks.
- TURN credentials, relay addresses, allocation lifetime, and relay policy.
- A flag that can disable consent freshness.

### DTLS Session State

`ILibStun_dTlsSession` is both a DTLS peer state object and the Microstack transport exposed to higher layers. It contains the OpenSSL session and memory BIOs, the remote interface, ICE slot association, connection state, SCTP ports and verification tag, stream tables, receive accumulators, pending and holding queues, congestion-control values, and timers.

The session state values used by the implementation are:

| State | Meaning |
| --- | --- |
| `0` | Free or released |
| `1` | DTLS established and SCTP setup or active |
| `2` | SCTP data connection established |
| `3` | Disconnecting |
| `4` | DTLS handshake in progress |

The transport object embedded at the beginning of the session exposes send, close, and pending-byte operations through `ILibWebRTC_TransportSend`, `ILibSCTP_Close`, and `ILibSCTP_GetPendingBytesToSend`.

## Connection Lifecycle

A normal connection progresses through ICE candidate discovery, DTLS authentication, SCTP association setup, and data-channel use.

```mermaid
flowchart LR
    Start["Create STUN Client"] --> Offer["Generate Or Apply ICE Offer"]
    Offer --> Candidates["Process Candidates"]
    Candidates --> Checks["Send Authenticated ICE Checks"]
    Checks --> Select["Select Candidate Pair"]
    Select --> Handshake["Perform DTLS Handshake"]
    Handshake --> Verify["Verify Peer Certificate Hash"]
    Verify --> Association["Initialize SCTP"]
    Association --> Channel["Open Or Accept Data Channel"]
    Channel --> Data["Send And Receive Data"]
    Data --> Close["Close Channels Or Session"]
```

### Startup

`ILibStunClient_Start` allocates and initializes the module, creates an IPv4 UDP listener, optionally creates an IPv6 listener on Windows, adds the module to the Microstack chain, initializes the base timer, generates a module secret, and creates the TURN client. A local port of zero requests an automatically assigned UDP port.

`ILibStunClient_SetOptions` attaches an OpenSSL security context and local certificate thumbprint. It configures peer verification and installs `ILibStunClient_dTLS_verify_callback`. The callback computes the SHA-256 digest of the current certificate and accepts it only when it matches the fingerprint stored in an ICE state.

### Offer Generation And Application

`ILibStun_GenerateIceOffer` creates an ICE state, assigns it to a free slot, generates a random tie-breaker, creates an encoded username and integrity key, and returns a compact offer block containing credentials, the certificate fingerprint, and local IPv4 candidates.

`ILibStun_SetIceOffer` and `ILibStun_SetIceOffer2` decode an incoming offer block, preserve its credentials and candidate data, assign or update an ICE slot, and generate a response block. `ILibStun_SetIceOffer2` can preserve local credentials when the caller is applying an answer to an offer it generated earlier.

The encoded offer structure is a compact binary format rather than SDP. Its fields include a version, flags, length-prefixed username, length-prefixed password, certificate fingerprint, candidate count, candidate records, and response flags. `ILibORTC_GetLocalParameters`, `ILibORTC_SetRemoteParameters`, and `ILibORTC_AddRemoteCandidate` provide an ORTC-style way to work with the same internal state.

### ICE Connectivity Checks

`ILibStun_ProcessCandidates` starts connectivity checks immediately for direct UDP candidates. When TURN is enabled, it first creates TURN permissions and starts checks from the permission callback. `ILibStun_ICE_Start` distinguishes the controlling side from the controlled side:

- The controlling side sends checks to candidates, waits for responses, and nominates the highest-priority responsive candidate after a short finalization interval.
- The controlled side skips nomination and continues periodic authenticated checks.
- Role conflicts are resolved using the stored ICE tie-breaker and can cause the local role to switch.

STUN messages are checked for the expected magic cookie, exact message length, valid attributes, a final fingerprint, and HMAC-SHA1 message integrity. The first byte of selected transaction identifiers encodes an ICE slot or DTLS session slot so responses can be routed without a separate transaction object.

### DTLS And SCTP Setup

When a candidate is selected, `ILibStun_InitiateDTLS` creates a DTLS session and starts an OpenSSL client handshake through memory BIOs. An inbound DTLS packet is accepted only for an allowed candidate or an address previously observed through authenticated ICE traffic. The server path creates a session and calls `SSL_set_accept_state`.

After `ILibStun_DTLS_Success`, the module stops candidate-level periodic STUN traffic, starts consent freshness unless disabled, and either initiates SCTP or waits for the peer to initiate it. TURN channel binding is created when the selected path uses TURN data indications.

SCTP is carried inside DTLS. The implementation supports INIT, INIT-ACK, COOKIE-ECHO, COOKIE-ACK, DATA, SACK, HEARTBEAT, HEARTBEAT-ACK, RECONFIG, and FWD-TSN handling. It computes the CRC32C checksum, validates the verification tag, tracks TSNs, and reorders control chunks before data chunks when required.

## Data Flow And Transport Selection

```mermaid
sequenceDiagram
    participant Peer as Peer
    participant UDP as UDP Or TURN
    participant Stun as STUN And ICE
    participant Dtls as DTLS
    participant Sctp as SCTP
    participant App as Application
    Peer->>UDP: Candidate, DTLS, Or TURN packet
    UDP->>Stun: ILibStun_OnUDP
    Stun->>Stun: Validate STUN and ICE attributes
    Stun->>Dtls: Route authenticated DTLS bytes
    Dtls->>Dtls: Complete handshake or decrypt data
    Dtls->>Sctp: Pass plaintext SCTP packet
    Sctp->>Sctp: Validate CRC and process chunks
    Sctp->>App: Invoke data-channel or data callback
    App->>Sctp: Send application data
    Sctp->>Dtls: Build and encrypt SCTP packet
    Dtls->>UDP: Send direct UDP or TURN relay bytes
```

`ILibStun_SendPacket` chooses the network path from metadata attached to the remote address. With no relay flags it uses the UDP socket. With `ILibTURN_FLAGS_DATA_INDICATION` it sends a TURN Send Indication. With `ILibTURN_FLAGS_CHANNEL_DATA` it sends TURN ChannelData using the assigned channel number.

TURN allocation is managed by `ILibTURN_TurnClientObject`. The module connects to the TURN server, requests a UDP allocation, refreshes it at four-fifths of its lifetime, creates permissions for remote candidates, and creates or renews channel bindings. The module can be configured as follows through `ILibWebRTC_SetTurnServer`:

- `ILibWebRTC_TURN_DISABLED` uses direct candidates and disconnects an unused TURN connection.
- `ILibWebRTC_TURN_ENABLED` connects to TURN when configured but still permits direct candidates.
- `ILibWebRTC_TURN_ALWAYS_RELAY` connects to TURN and suppresses local candidates in generated responses.

## SCTP Data Handling

### Packet Construction

`ILibStun_SctpSendData` validates the stream, advances its stream sequence number, and sends data in one chunk when it fits within the configured payload size. Larger payloads are fragmented into chunks of at most 1232 bytes. `ILibStun_SctpSendDataEx` assigns a TSN, creates an `ILibSCTP_RPACKET`, records reliability metadata, and either sends immediately or places the packet in the holding queue when credits are unavailable.

The implementation tracks both receiver credits and sender congestion credits. Pending packets remain in an acknowledgement queue until SACK processing confirms them. The retransmission timer uses a bounded RTO range of 1000 to 6000 milliseconds, with RTT and variance updates based on non-retransmitted packets. Gap acknowledgements can trigger fast retransmission, while timed or retransmission-limited data can be abandoned and represented by FWD-TSN.

### Packet Reception

`ILibStun_ProcessSctpPacket` validates the SCTP checksum and verification tag, processes chunks, generates SACK responses, and buffers out-of-order packets in a sorted receive-hold list. It honors the pause flag and delivers packets in TSN order after `ILibSCTP_Resume` is called.

Fragmented application data is accumulated per stream in `ILibSCTP_Accumulator`. A complete message is delivered only after a beginning and ending fragment have been received. Unordered complete messages can be delivered immediately while still preserving acknowledgement and TSN state.

### Data-Channel Control

Data-channel control uses protocol identifier 50. `ILibWebRTC_OpenDataChannel` constructs a `DATA_CHANNEL_OPEN` message and marks the stream as waiting for an acknowledgement. Incoming open messages create stream metadata and invoke the data-channel callback. An acknowledgement transitions the stream to the assigned state and invokes the acknowledgement callback.

The stream metadata tables are sparse arrays bucketed by stream identifier. They track assignment, ordering, reliability mode, reliability value, and next sequence number. `ILibSCTP_Send` sends binary data with the default binary payload identifier, while `ILibSCTP_SendEx` allows the caller to select a payload type.

Data channels are closed with SCTP RECONFIG messages. The module supports closing one or more streams, reset responses, deferred resets until the required TSN has arrived, exponential retry, and propagation of close callbacks. If the peer does not advertise RECONFIG support, the close operation returns a not-supported status.

## Public Operations By Concern

### Module And Security Operations

- `ILibStunClient_Start` creates the chain module and transport listeners.
- `ILibStunClient_SetOptions` configures the OpenSSL context and local certificate fingerprint.
- `ILibStunClient_GetSSLCTX` returns the configured security context.
- `ILibWebRTC_SetCallbacks` registers data-channel, close, acknowledgement, and offer callbacks.
- `ILibSCTP_SetCallbacks` registers connection, data, and send-ready callbacks.
- `ILibWebRTC_SetUserObject`, `ILibWebRTC_GetUserObject`, and `ILibSCTP_SetUser` through `ILibSCTP_GetUser4` associate application state with ICE or DTLS/SCTP objects.

### ICE And ORTC Operations

- `ILibStun_GenerateIceOffer` creates local credentials and candidates.
- `ILibStun_SetIceOffer` and `ILibStun_SetIceOffer2` apply remote offer blocks.
- `ILibORTC_GetLocalParameters` reads local password and certificate parameters.
- `ILibORTC_SetRemoteParameters` applies remote credentials and fingerprint without candidates.
- `ILibORTC_AddRemoteCandidate` adds a candidate after the initial parameters are set.
- `ILibStunClient_PerformStun` performs public endpoint discovery.
- `ILibStunClient_PerformNATBehaviorDiscovery` runs NAT behavior discovery.

### Session And Data Operations

- `ILibSCTP_Send` and `ILibSCTP_SendEx` send data on a stream.
- `ILibSCTP_GetPendingBytesToSend` reports buffered outbound data.
- `ILibSCTP_Pause` and `ILibSCTP_Resume` control inbound application delivery.
- `ILibSCTP_Close` closes the SCTP association and associated channels.
- `ILibWebRTC_OpenDataChannel` opens a named data channel.
- `ILibWebRTC_CloseDataChannel` and `ILibWebRTC_CloseDataChannelEx` close one or more channels.
- `ILibSCTP_DoesPeerSupportFeature` queries peer-advertised SCTP features.

### TURN Operations

`ILibWebRTC_SetTurnServer` stores the relay endpoint and credentials and applies the selected relay policy. `ILibWebRTC_DisableConsentFreshness` disables the consent-freshness timer for environments that manage liveness externally.

## Timers, Liveness, And Failure Handling

The module uses timers for several independent responsibilities:

- Initial STUN and NAT-discovery timeouts.
- Delayed candidate checks distributed over a short interval.
- Periodic ICE keep-alives for offers without a DTLS session.
- DTLS consent-freshness probes, with a maximum 15-second response window.
- SCTP retransmission, heartbeat, and connection timeout processing.
- Data-channel RECONFIG retry with exponential backoff.
- TURN allocation refresh and permission or channel-binding renewal.

Consent freshness probes use a DTLS-session-specific transaction identifier. A response resets the freshness timer. If neither a STUN response nor SCTP traffic refreshes the session before the timeout, the session is disconnected.

Destruction is coordinated through the Microstack chain thread. `ILibStun_OnDestroy` removes timers, disconnects active sessions, frees ICE offer blocks, securely clears TURN passwords, destroys the STUN subscriber list, and releases remaining DTLS state after pending cleanup has completed. Session cleanup releases OpenSSL state, queued packets, receive buffers, sparse-array tables, and the session object.

## Diagnostics And Observability

The implementation emits separate remote-logging categories for STUN and ICE, DTLS, and SCTP. Logs can identify:

- STUN message types, transaction identifiers, fingerprints, integrity failures, and role conflicts.
- Candidate matches, selected interfaces, DTLS handshake stages, certificate fingerprints, and session transitions.
- SCTP chunk types, TSNs, SACK ranges, credits, retransmissions, congestion-window changes, and channel resets.
- TURN connection, allocation, refresh, permission, and channel-binding status.

When WebRTC debug support is enabled, additional callbacks expose holding-queue changes, credit changes, fast retry, retransmission, congestion-window changes, SACK reception, RTT calculation, T3 retransmission, fast recovery, TSN behavior, and retry packets. These hooks are intended for diagnostics rather than application protocol flow.

## Important Invariants

- ICE and DTLS session arrays are bounded by `ILibSTUN_MaxSlots`, which is configured as 10.
- A DTLS session references its ICE state through `iceStateSlot`; cleanup must release the association in the correct order.
- Network packet fields are generally encoded in network byte order, while internal counters and callback parameters use host order where indicated by the surrounding code.
- SCTP chunks and variable parameters are padded to four-byte boundaries.
- OpenSSL memory BIOs are the boundary between DTLS processing and UDP or TURN transmission.
- Application callbacks are invoked without holding the session lock in the paths that can re-enter or close a session.
- Remote certificate acceptance is based on the SHA-256 fingerprint carried by the ICE offer, not on a general trusted certificate chain.
- TURN passwords are cleared before their allocated memory is released.

## Source And Maintenance Notes

The implementation file is `microstack/ILibWebRTC.c`. The current module surface is dominated by protocol structures and helper routines rather than separate compilation units. Changes to packet layouts, byte order, timer ownership, sparse-array metadata, or callback locking can affect interoperability and teardown behavior across the entire WebRTC path.

When modifying this module, preserve four-byte packet alignment, validate lengths before reading variable attributes, keep ICE slot and DTLS slot encoding consistent, and test both direct UDP and TURN-relayed paths. Session teardown should be exercised while packets are queued, while a DTLS handshake is in progress, and while a data-channel RECONFIG request is awaiting acknowledgement.
