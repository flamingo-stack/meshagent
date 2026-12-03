# Samples Webrtc C

## Overview

Samples Webrtc C is a small native WebRTC demonstration that combines a MicroStack event chain, a lightweight HTTP rendezvous server, and the WebRTC wrapper APIs. It demonstrates three browser connection modes:

- Browser-initiated SDP exchange through `/active` and HTTP `POST` requests.
- Application-initiated SDP exchange through `/passive`.
- WebSocket-based SDP exchange through `/websocket` and `/websocketInit`.

After negotiation, the sample creates a data channel named `MyDataChannel`, reports connection state to the console, and prints text received from the browser. The sample is intended to show API composition and signaling flow rather than provide a production-ready signaling or authentication service.

## Scope and Source Files

The module is implemented by three source files under `samples/webrtc/C Sample`:

- `SimpleRendezvousServer.h` defines the public server, HTTP callback, WebSocket callback, authentication, response, and TLS interfaces.
- `SimpleRendezvousServer.c` adapts `ILibWebServer` sessions to those interfaces and manages HTTP and WebSocket traffic.
- `WebRTC_MicroStackSample.c` contains the executable sample, WebRTC callbacks, signaling handlers, static HTML loading, and MicroStack chain lifecycle.

The module directly uses the MicroStack parser, asynchronous socket, web server, WebRTC, and WebRTC wrapper layers. Those dependencies are represented by the included component names such as `ILibWebServer_Session`, `packetheader`, `ILibWrapper_WebRTC_Connection`, and `sockaddr_in6`.

## Architecture Overview

The sample has three principal layers:

1. **Process And Event Layer** — `main` creates the MicroStack chain, WebRTC connection factory, and rendezvous server, then starts the event loop.
2. **Signaling Layer** — `SimpleRendezvousServer` receives HTTP and WebSocket requests, dispatches them to application callbacks, and sends SDP responses.
3. **WebRTC Layer** — `ILibWrapperWebRTC` creates connections, gathers optional STUN candidates, negotiates SDP, and owns data-channel callbacks.

```mermaid
flowchart LR
    Browser["Browser"] -->|"HTTP GET or POST"| Server["Simple Rendezvous Server"]
    Browser -->|"WebSocket signaling"| Server
    Server -->|"Rendezvous callbacks"| Sample["WebRTC MicroStack Sample"]
    Sample -->|"Create and negotiate"| Factory["WebRTC Connection Factory"]
    Factory -->|"ICE, STUN, SCTP"| Peer["WebRTC Peer Connection"]
    Sample -->|"Data channel callbacks"| Channel["MyDataChannel"]
    Chain["MicroStack Chain"] --> Server
    Chain --> Factory
```

## Runtime Lifecycle

At startup, `main` optionally enables STUN mode when the first command-line argument is `STUN`. It then creates a shared MicroStack chain, attaches the WebRTC connection factory to that chain, and creates the rendezvous server on port `5350`. Three HTML files are read from disk for the active, passive, and WebSocket browser flows.

The event chain blocks in `ILibStartChain`. On Windows, console control events stop the chain through `CtrlHandler`. On POSIX systems, `SIGINT` is handled by `BreakSink`, and `SIGPIPE` is ignored. Once the chain stops, the HTML buffers are released and the process exits.

```mermaid
flowchart TD
    Start["Process starts"] --> Args["Inspect command-line arguments"]
    Args --> Chain["Create MicroStack chain"]
    Chain --> Factory["Create WebRTC connection factory"]
    Factory --> Server["Create rendezvous server on port 5350"]
    Server --> Assets["Load browser HTML assets"]
    Assets --> Loop["Start MicroStack event chain"]
    Loop --> Stop["Receive shutdown signal"]
    Stop --> Cleanup["Free HTML buffers and exit"]
```

## Signaling Endpoints

### Active Flow

`GET /active` serves `webrtcsample.html`. The browser is expected to initiate the WebRTC offer. It subsequently sends the offer through the configured HTTP signaling path, and `Rendezvous_OnPost` applies it with `ILibWrapper_WebRTC_Connection_SetOffer`.

When STUN is disabled, the resulting SDP response is returned immediately. When STUN is enabled, the sample stores the rendezvous session in WebRTC user data and returns signaling data from `CandidateSink` as server-reflexive candidates are discovered.

### Passive Flow

`GET /passive` serves `webrtcpassivesample.html` after creating a WebRTC connection. Without STUN, the sample generates an offer, Base64-encodes it, substitutes it into the HTML at the `/*{{{SDP}}}*/` marker, and returns the resulting page.

With STUN enabled, offer generation is deferred until `PassiveCandidateSink` receives a candidate. The callback adds the candidate to the local SDP, encodes the offer, injects it into the page, and sends the page to the browser.

### WebSocket Flow

`GET /websocket` authenticates the request and serves `websocketsample.html`. Authentication uses the web server's digest helpers with the realm `www.meshcentral.com` and the sample password `bryan`.

`GET /websocketInit` upgrades the session to a WebSocket with an automatic reassembly limit of `65535` bytes. `OnWebSocket` then consumes signaling messages, creates a WebRTC connection when necessary, and sends generated SDP over the WebSocket.

### Unsupported Paths

Any other GET path receives an error response through `SimpleRendezvousServer_Respond`. The server returns status `200` with `OK` for successful responses and status `400` with `ERROR` for unsuccessful responses.

## Simple Rendezvous Server

### Server State

`SimpleRendezvousServerStruct` is the private implementation object. It contains the MicroStack chain callbacks, an `ILibWebServer_ServerToken`, and the application-provided GET and POST handlers. The public API exposes the implementation through opaque `SimpleRendezvousServer` and `SimpleRendezvousServerToken` handles.

The server is created with `SimpleRendezvousServer_Create`. It configures an `ILibWebServer` listener with a three-connection backlog, stores the application callbacks, and adds itself to the MicroStack chain.

### HTTP Dispatch

`OnSession` installs `OnSessionReceive` on each accepted session. When a complete request is available, the receive callback:

1. Detects `GET` or `POST` from the parsed `packetheader`.
2. Obtains and formats the local interface address for GET callbacks.
3. Parses the formatted address to remove the IPv6-mapped prefix when present.
4. Passes the request path and, for POST, the request body to the application handler.
5. Returns a `500` response when the method is unsupported or no handler is registered.

The `parser_result` allocated while processing a GET address is destroyed before the callback returns.

### HTTP Responses

`SimpleRendezvousServer_Respond` maps the application success flag to an HTTP status and content type, then streams the supplied body with the caller-selected memory ownership. This allows the sample to return static buffers, chain-owned buffers, or other buffers according to the `ILibAsyncSocket_MemoryOwnership` value.

### WebSocket Adapter

`SimpleRendezvousServer_UpgradeWebSocket` replaces the session receive callback, stores the application WebSocket handler in `User3`, installs a disconnect handler, and delegates protocol handling to `ILibWebServer_WebSocket`.

The adapter exposes text and binary data types, complete and fragmented message flags, send status, close operations, request detection, and WebSocket detection. Incoming data is forwarded with its reassembled buffer range and data type. This keeps WebSocket mechanics in the MicroStack web server while leaving signaling decisions in the sample.

### Authentication And TLS

The server wraps the web server digest functions with `SimpleRendezvousServer_IsAuthenticated`, `SimpleRendezvousServer_GetUsername`, and `SimpleRendezvousServer_ValidatePassword`. Failed authentication triggers an unauthorized response.

When TLS support is compiled in, `SimpleRendezvousServer_SetSSL` attaches an `SSL_CTX` to the underlying web server. With TLS detection enabled, `SimpleRendezvousServer_IsTLS` reports whether a session uses TLS. These APIs are compile-time guarded by `MICROSTACK_NOTLS` and `MICROSTACK_TLS_DETECT`.

## WebRTC Connection Handling

The sample stores one active connection in the global `mConnection` variable and one active data channel in `mDataChannel`. A new active or passive request disconnects an existing connection before creating another one.

Each connection is created with three callbacks:

- `WebRTCConnectionSink` reports connection establishment and closure.
- `WebRTCDataChannelSink` handles a data channel created by the remote peer.
- `WebRTCConnectionSendOkSink` receives the wrapper's send-completion notification.

On connection establishment, the sample prints whether unreliable mode is supported and creates `MyDataChannel`. On closure, it clears both global handles.

```mermaid
sequenceDiagram
    participant Browser
    participant Server as "Rendezvous Server"
    participant Sample as "Sample Callbacks"
    participant WebRTC as "WebRTC Wrapper"

    Browser->>Server: Request active, passive, or WebSocket endpoint
    Server->>Sample: Invoke rendezvous callback
    Sample->>WebRTC: Create connection and set STUN servers
    Browser->>Server: Send SDP offer or answer
    Server->>Sample: Forward signaling payload
    Sample->>WebRTC: Set offer
    WebRTC-->>Sample: Connection established
    Sample->>WebRTC: Create MyDataChannel
    WebRTC-->>Sample: Data channel acknowledgement
    Sample-->>Browser: Send or receive data-channel messages
```

## STUN and Candidate Handling

The sample contains a fixed list of public STUN host names and always passes that list to each newly created connection. The `useStun` flag controls whether candidate callbacks participate in signaling:

- `CandidateSink` adds a server-reflexive candidate to the local SDP and sends it through HTTP or WebSocket depending on the signaling session.
- `PassiveCandidateSink` adds a candidate to a generated offer, Base64-encodes the updated SDP, injects it into the passive HTML page, and sends the page.

The code deliberately uses a simplified candidate-gathering strategy: it frees the initial generated offer and regenerates or returns signaling data from the candidate callback. This is suitable for the sample's demonstration flow but is not a general incremental ICE signaling implementation.

## Data Channel Behavior

`OnDataChannelAck` records the newly acknowledged channel and installs handlers for string data and closure. `WebRTCDataChannelSink` performs the same handler setup for a channel created by the remote side.

`OnDataChannelData` terminates the received buffer for console display and prints the channel name and message. This assumes the callback buffer has enough capacity for the added terminator, so callers extending the sample should confirm the wrapper's buffer contract before applying the same pattern to arbitrary binary data.

## Core Component Responsibilities

| Component | Responsibility |
|---|---|
| `SimpleRendezvousServerStruct` | Stores server callbacks, web-server token, and MicroStack chain integration state. |
| `ILibWebServer_Session` | Represents an HTTP or WebSocket client session and carries per-session user data. |
| `packetheader` | Supplies parsed HTTP method, target, and request metadata to receive callbacks. |
| `parser_result` | Represents parsed address fragments used while deriving the local receiver address. |
| `sockaddr` and `sockaddr_in6` | Carry local interface and WebRTC candidate addresses across platform-neutral socket APIs. |
| `ILibWrapper_WebRTC_Connection` | Represents the negotiated WebRTC peer connection. |
| `ILibWrapper_WebRTC_DataChannel` | Represents the reliable or unreliable data channel used by the sample. |
| `ILibWrapper_WebRTC_ConnectionFactory` | Creates WebRTC connections and binds them to the shared MicroStack chain. |
| `ILibWebServer` and `ILibAsyncSocket` APIs | Implement HTTP, WebSocket, streaming responses, TLS integration, and memory ownership rules. |

## Error Handling and Resource Ownership

The server treats allocation failure as a critical process exit through `ILIBCRITICALEXIT`. HTTP response buffers use explicit `ILibAsyncSocket_MemoryOwnership` values, so the caller determines whether memory is static, user-owned, or chain-owned.

The executable frees generated offers, encoded offers, and loaded HTML buffers along the normal paths shown in the source. Shutdown is coordinated by stopping the MicroStack chain rather than directly terminating the process. The sample does not define a separate application-level error protocol for WebRTC negotiation; failures are primarily visible through HTTP error responses and console output.

## Operational and Security Notes

- The server binds to port `5350` and advertises loopback URLs, while the source comments indicate that the listener accepts connections on all interfaces.
- The WebSocket example uses a hard-coded demonstration credential. It must not be treated as production authentication.
- The fixed public STUN list is part of the sample configuration and may become unavailable or unsuitable for deployment.
- TLS support is conditional at compile time and requires an externally created `SSL_CTX`.
- SDP and WebSocket payload sizes are not presented as a general security policy. The WebSocket upgrade uses a `65535`-byte automatic reassembly limit for this sample.
- The module uses C-style opaque handles and callback pointers, so lifetime and memory ownership must remain aligned with the underlying MicroStack APIs.

## Summary

Samples Webrtc C demonstrates how to assemble a browser-facing signaling service from MicroStack primitives and connect it to the native WebRTC wrapper. `SimpleRendezvousServer` isolates HTTP and WebSocket session mechanics, while `WebRTC_MicroStackSample.c` owns signaling policy, candidate handling, connection callbacks, and data-channel behavior. The result is a compact reference for testing active, passive, STUN-assisted, and WebSocket-assisted WebRTC negotiation flows.