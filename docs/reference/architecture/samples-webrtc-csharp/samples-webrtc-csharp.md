# Samples Webrtc Csharp

## Purpose

The Samples Webrtc Csharp module is a Windows Forms demonstration application for establishing WebRTC peer connections from managed C# code. It combines a native `WebRTC.dll` interop layer with a small HTTP rendezvous server, browser-oriented sample pages, named-pipe signaling, configurable STUN servers, and diagnostic views for SCTP transport behavior.

The module is an executable sample rather than a general-purpose service. Its primary responsibilities are:

- Starting and stopping the native Microstack event chain.
- Creating WebRTC connections and exchanging SDP offers and answers.
- Serving browser entry points from an ephemeral local TCP port.
- Creating session windows for individual peer connections.
- Sending and receiving text and binary data over WebRTC data channels.
- Exposing connection, retransmission, congestion, and timer information through a debug window.
- Translating native socket structures and callback-based completion into managed C# types and awaitable operations.

The implementation is concentrated in the `samples/webrtc/C# Sample` source directory. The form designer files define the Windows Forms controls; the corresponding code-behind files implement behavior. `WebRTC.cs` is the managed wrapper, while `WebRTC.cpp` exports the native functions used by that wrapper.

## Architecture Overview

The application has four cooperating layers:

1. **User interface layer** — `MainForm`, `SessionForm`, `DebugForm`, and `StunSettingsForm` provide setup, session, diagnostics, and ICE configuration screens.
2. **Signaling and rendezvous layer** — `SimpleRendezvousServer` accepts minimal HTTP GET and POST requests and delegates session-specific offer processing to `MainForm`.
3. **Managed WebRTC layer** — `WebRTCCommons`, `MicrostackChain`, `WebRTCConnection`, and `WebRTCDataChannel` expose native WebRTC functionality to C#.
4. **Native transport layer** — `WebRTC.cpp` bridges to Microstack WebRTC, SCTP, STUN/ICE, DTLS, socket, parser, crypto, and logging implementations through `WebRTC.dll`.

```mermaid
flowchart LR
    Main["MainForm"] --> Rendezvous["SimpleRendezvousServer"]
    Main --> Session["SessionForm"]
    Main --> Settings["StunSettingsForm"]
    Session --> Connection["WebRTCConnection"]
    Debug["DebugForm"] --> Connection
    Connection --> Channel["WebRTCDataChannel"]
    Connection --> Chain["MicrostackChain"]
    Chain --> Native["WebRTC.dll native wrapper"]
    Native --> Transport["STUN ICE DTLS SCTP"]
    Rendezvous --> Browser["Browser sample pages"]
    Browser --> Rendezvous
```

## Runtime Lifecycle

At startup, `MainForm` loads `webrtcsample.html` and `webrtcpassivesample.html`, creates `SimpleRendezvousServer`, and publishes two local URLs. It then enables `WebRTCConnection.ChainAlwaysRunning`, starts the default native logger, and opens the logger URL when a logging port is available.

A connection can be initiated in either direction:

- **Browser-initiated flow** — a browser opens the `/start` URL. The rendezvous server creates a `SessionForm`, returns an HTML page containing that session's offer endpoint, and receives the browser's POSTed response.
- **Application-initiated flow** — a browser opens `/passive`. The application creates a session, obtains an offer from the session connection, embeds the base64-encoded SDP in the passive page, and serves it to the browser.
- **Named-pipe flow** — the application starts another copy of itself and exchanges the initial offer through a named pipe. This provides a local application-to-application demonstration without using the browser rendezvous page.

```mermaid
flowchart TD
    Start["Application starts"] --> Load["Load sample HTML"]
    Load --> Server["Start local rendezvous server"]
    Server --> Chain["Start Microstack chain"]
    Chain --> Choice{{"Connection mode?"}}
    Choice -->|"Browser starts"| StartPage["GET /start"]
    Choice -->|"Application prepares passive page"| PassivePage["GET /passive"]
    Choice -->|"Local process pair"| Pipe["Named pipe offer exchange"]
    StartPage --> Session["Create SessionForm"]
    PassivePage --> Session
    Pipe --> Session
    Session --> Offer["Generate or set SDP offer"]
    Offer --> ICE["Gather host and optional STUN candidates"]
    ICE --> Connect["Establish DTLS and SCTP"]
    Connect --> Data["Open WebRTC data channel"]
```

## User Interface Components

### MainForm

`MainForm` is the application coordinator and the primary user-facing window. Its designer file declares:

- A server status label.
- Active and passive rendezvous links.
- A button for creating a new local instance.
- A STUN server status label and settings button.
- File and settings menu items.
- A close button and informational link.

The `MainForm` code-behind owns the process-wide session table and the configured STUN server list. Each active session is stored in `userForms`, keyed by a generated path such as `/<session-id>`. The form also tracks whether STUN is enabled and applies the configured server list when it creates a session.

The main form's server callbacks have the following roles:

- `OnGet` dispatches `/start` and `/passive`, and returns a 404 response for other paths.
- `OnPost` finds the session identified by the request path and passes the request body to that session's offer-response handler.
- `GetNewPOC` creates an active browser session and serves the active HTML page.
- `GetNewPassivePOC` creates a passive session, awaits its offer, embeds the offer in the passive HTML page, and completes the HTTP response.
- `StartClient`, `browserButton_Click`, `WaitForConnectionSink`, and `StartRead` implement named-pipe offer exchange between two application instances.

On close, `MainForm` disables `ChainAlwaysRunning`. The underlying chain is ultimately disposed when no live connections remain.

### SessionForm

`SessionForm` is represented by `SessionForm.Designer.cs` in the supplied component set. Its controls show received messages in a read-only multiline text box and provide an input box plus a Send button. The controls start disabled until a data channel is established.

The form is the per-peer presentation surface. Its runtime code is expected to own one `WebRTCConnection`, create or accept a `WebRTCDataChannel`, enable the input controls after channel establishment, append received strings to the message view, and close the connection when the window closes.

### DebugForm

`DebugForm` is a transport diagnostics window. The designer creates labels for send rate, fast and normal retry rates, receiver credits, congestion window size, fast-recovery mode, the T3 retransmission timer, round-trip time, and the TSN floor.

When loaded, the form creates a data channel named `DebugChannel`, switches updates back to the Windows Forms message pump, and subscribes to WebRTC debug events. The active handlers:

- Count fast and normal retransmissions and calculate approximate kilobytes per second.
- Display congestion-window changes.
- Show T3 timer state, expiry count, and retransmission timeout values.
- Show entry into and exit from fast recovery.
- Optionally display receiver credits, SACK counts, RTT, and TSN-floor retry counts when the corresponding debug events are enabled.
- Start a background loop that sends random 4096-byte buffers until the native channel reports that not all data has been sent.

The form uses `ContextSwitchToMessagePumpAsync` before changing controls from asynchronous callbacks. This keeps UI changes on the Windows Forms thread. Closing the form sets a `closing` flag so the background sender stops updating the view.

### StunSettingsForm

`StunSettingsForm` provides a modal editor for ICE server discovery. `StunServersInUse` maps to the checkbox and controls whether the multiline server text box is enabled. `StunServers` converts between newline-separated text and a string array. OK returns the edited values; Cancel leaves the caller's existing settings unchanged.

The default list is held by `MainForm`. When enabled, `MainForm` passes the list to each new session, allowing the native wrapper to gather server-reflexive candidates. When disabled, the sample relies on local interfaces.

### Resources

`Properties/Resources.Designer.cs` is generated strongly typed resource access. It exposes the `WebRTCSample` bitmap used by `MainForm` and delegates lookup to a `ResourceManager`. It does not contain connection logic and should normally be regenerated rather than manually edited.

## Rendezvous Server

`SimpleRendezvousServer` is intentionally small and is not a general HTTP server. It binds a `TcpListener` to `IPAddress.Any` on port zero, allowing the operating system to select an available local port. The selected port is exposed through the `Port` property.

For each accepted TCP client, the server creates a `ReadWrapper` containing the client, stream, buffer, offset, and accumulated byte count. It asynchronously reads enough data to identify the request, locates the end of the HTTP header block, and then:

- Calls `ProcessGet` for GET requests.
- Reads the declared body length for POST requests.
- Calls `ProcessPost` with the URL path and body.
- Writes the returned byte array and closes the connection.

The parser uses compact integer markers for GET, POST, and the end-of-header sequence. It extracts the path from the first request line and obtains `Content-Length` from the headers. `MainForm` supplies the actual handlers, so the server itself has no knowledge of WebRTC sessions or HTML content.

```mermaid
sequenceDiagram
    participant Browser
    participant Server as "SimpleRendezvousServer"
    participant Main as "MainForm"
    participant Session as "SessionForm"

    Browser->>Server: GET /start
    Server->>Main: OnGet with path
    Main->>Session: Create session and connection
    Main-->>Server: HTML with offer endpoint
    Server-->>Browser: HTTP 200 page
    Browser->>Server: POST /session with offer response
    Server->>Main: OnPost with body
    Main->>Session: GetOfferResponse
    Session-->>Main: Awaitable response
    Main-->>Server: HTTP response bytes
    Server-->>Browser: SDP response
```

## Managed WebRTC Interop

### WebRTCCommons

`WebRTCCommons` contains low-level managed helpers used by the rest of the wrapper:

- Native string conversion through `Marshal.PtrToStringAnsi`.
- IPv4 and IPv6 conversion between `IntPtr` native socket structures and `IPAddress` or `IPEndPoint` objects.
- Allocation and release of native `sockaddr`, `sockaddr_in`, and `sockaddr_in6` memory.
- The generic `CustomAwaiter<T>`, which wraps a `TaskCompletionSource<T>` and exposes a compiler-compatible awaiter.

The socket helpers support both IPv4 and IPv6 and require callers to call `FreeSockAddr` for structures allocated by `GetSockAddr`. The byte-array overload creates temporary unmanaged memory, constructs a native address, converts it to an endpoint, and releases the native address.

### CustomAwaiter

`CustomAwaiter<T>` adapts callback completion to `await` and `Task` consumers. Native callbacks retrieve an awaiter stored as connection user data and call `SetComplete`. The sample uses this pattern for offer generation, offer application, and data-channel acknowledgement.

The class also exposes `Reset`, although the connection flow generally creates a new awaiter for each operation. Because the awaiter is connected to native callbacks through managed object pointers, lifetime and disposal must remain coordinated with the operation that owns it.

### MicrostackChain

`MicrostackChain` owns the native Microstack event chain. It creates the chain through `WebRTC.dll`, retrieves the base lifetime monitor, and starts the chain on a dedicated managed thread. It exposes:

- `StartChain`, `StopChain`, `Running`, and `ShuttingDown` for lifecycle control.
- `LoggingPort` and `RemoteLog` for native diagnostics.
- `AddLifeTime` and `RemoveLifeTime` for native timer-backed object expiry.
- `OnStopChain` for shutdown notification.

The lifetime table maps managed objects to expiration and destruction callbacks. This is used by `WebRTCDataChannel` to fail a channel creation awaiter after five seconds if the native acknowledgement does not arrive.

### WebRTCConnection

`WebRTCConnection` is the primary managed connection abstraction. It creates a native connection factory and connection, registers callback delegates, tracks active connections, and exposes connection events.

Important operations include:

- `Create` and the constructor for native connection creation.
- `GenerateOffer` for synchronous candidate callbacks or an awaitable complete offer.
- `SetOffer` for synchronous or awaitable answer processing.
- `AddRemoteCandidate` and `UpdateLocalSDPWithServerReflexiveCandidate` for candidate management.
- `SetStunServers` for ICE server configuration.
- `CreateDataChannel` for opening a named channel.
- `Pause` and `Resume` for inbound data processing.
- `ConfigureTURN` for configuring a factory-level TURN server.
- `Dispose` for disconnecting and releasing the shared chain when the last connection ends.

Connection callbacks translate native events into `OnConnected`, `OnDisconnected`, `OnDataChannel`, and `OnConnectionSendOk`. The static `ChainAlwaysRunning` property allows the application to keep the native chain alive while the main form is open, even when no session is currently active.

### WebRTCDataChannel

`WebRTCDataChannel` wraps a native data-channel structure and exposes managed events for string, binary, raw, and closing notifications. It supports:

- `Send(string)` for text payloads.
- `Send(byte[])` and range-based binary sends.
- `Send(byte[], offset, length, dataType)` for raw typed payloads.
- `Close` for channel shutdown.
- `ChannelName` and `StreamId` for channel identity.

`SendStatus` distinguishes fully sent data, queued data, and attempts made after the native socket has closed. The diagnostic sender uses this status to continue producing data only while the native transport reports `ALL_DATA_SENT`.

```mermaid
flowchart TD
    Managed["C# application"] --> PInvoke["P/Invoke declarations"]
    PInvoke --> Export["WebRTC.cpp exported functions"]
    Export --> Factory["Native connection factory"]
    Factory --> Conn["Native WebRTC connection"]
    Conn --> Channel["Native data channel"]
    Channel --> Callback["Managed callback delegates"]
    Callback --> Managed
    Conn --> Chain["Microstack event chain"]
    Chain --> Timer["Lifetime monitor"]
```

## Native Wrapper Responsibilities

`WebRTC.cpp` is the native DLL boundary used by `WebRTC.cs`. It includes the Microstack parser, socket, WebRTC, crypto, web server, remote logging, and OpenSSL interfaces. Its exports fall into several groups:

- **Chain management** — create, start, stop, query, and inspect the Microstack chain.
- **Logging** — start the default logger and emit remote log messages.
- **XML and string parsing** — expose parser construction, namespace lookup, and parser destruction.
- **Crypto and DTLS** — initialize OpenSSL, generate certificates, construct a DTLS context, expose the server thumbprint, and release crypto resources.
- **Socket conversion** — convert addresses to and from strings, bytes, and native socket structures.
- **WebRTC factories and connections** — create factories and connections, configure TURN and STUN, generate and set offers, add candidates, pause and resume, and disconnect.
- **Data channels** — create channels, close them, and send binary, raw, or string data.
- **Optional debug instrumentation** — when the native debug build is enabled, expose simulated loss and SCTP debug callbacks.

The C# layer must match the exported calling convention, structure layout, delegate signatures, and memory ownership rules. In particular, `NativeDataChannel` is explicitly marked as a structure that must not be modified because its field order is part of the ABI.

## Data Flow and Signaling Details

The sample's signaling is separate from the WebRTC media and data transport. The local rendezvous server carries HTML and SDP exchange over short-lived HTTP connections. After the offer and answer are applied, the native WebRTC stack performs candidate gathering, DTLS negotiation, and SCTP establishment. Application messages then travel through `WebRTCDataChannel`, not through the rendezvous server.

```mermaid
flowchart LR
    Offerer["Offerer session"] -->|"SDP offer"| Rendezvous["Local HTTP rendezvous"]
    Rendezvous -->|"SDP offer"| Answerer["Browser or second application"]
    Answerer -->|"SDP answer"| Rendezvous
    Rendezvous -->|"SDP answer"| Offerer
    Offerer --> ICE["STUN and ICE candidate gathering"]
    Answerer --> ICE
    ICE --> DTLS["DTLS transport"]
    DTLS --> SCTP["SCTP association"]
    SCTP --> Data["WebRTC data channel payloads"]
```

## Configuration and Operational Notes

### STUN

STUN is optional in this sample. With STUN enabled, the configured host names are passed to each new connection using `SetStunServers`. The native implementation uses them while gathering server-reflexive candidates. The UI reports the number of configured servers or `Disabled`.

The supplied defaults are legacy demonstration values. Production applications should validate server availability, use an intentionally managed list, and consider TURN for networks where direct connectivity is unavailable.

### TURN

The managed wrapper exposes `ConfigureTURN` and three modes: disabled, enabled when needed, and always relay. The supplied forms do not expose a TURN editor, so TURN configuration requires application code before connections are created.

### Logging

`MainForm` starts the default logger with port zero, allowing the native implementation to select a port. The returned port is added to the window title and opened in a browser. The native logger only returns a useful port when the relevant remote-logging build flags are enabled; otherwise the result can be zero.

### Threading

The native Microstack chain runs on its own thread. HTTP reads and named-pipe reads are asynchronous. WebRTC callbacks can therefore arrive outside the Windows Forms thread. UI handlers must marshal control updates through the message pump, as `DebugForm` does.

### Cleanup

The application uses several independent cleanup paths:

- Closing a session should remove it from `MainForm.userForms` and dispose its connection.
- Closing the main form disables the always-running chain.
- Disposing the last `WebRTCConnection` stops and releases the native chain unless forced to remain alive.
- Data-channel callbacks release native user-data references when a channel closes.
- Native socket structures allocated by the wrapper must be released with `FreeSockAddr`.

## Core Component Inventory

The module tree identifies the following core components:

| Source area | Core components | Responsibility |
|---|---|---|
| `DebugForm.Designer.cs` | `DebugForm` | Defines diagnostic labels and form layout. |
| `DebugForm.cs` | `DebugForm` | Observes transport events and generates diagnostic traffic. |
| `MainForm.Designer.cs` | `MainForm` | Defines the coordinator window and navigation controls. |
| `MainForm.cs` | `MainForm`, `RendezvousData` | Coordinates sessions, URLs, STUN settings, and named pipes. |
| `SessionForm.Designer.cs` | `SessionForm` | Defines per-session message controls. |
| `SimpleRendezvousServer.cs` | `ReadWrapper` | Carries per-client asynchronous HTTP read state. |
| `StunSettingsForm.Designer.cs` | `StunSettingsForm` | Defines STUN configuration controls. |
| `StunSettingsForm.cs` | `StunSettingsForm` | Reads and validates the editable STUN list. |
| `WebRTC.cs` | `CustomAwaiter`, `MicrostackChain`, `WebRTCCommons` | Provides managed native interop, event-chain lifecycle, socket conversion, and awaitable callbacks. |
| `WebRTC.cpp` | XML, parser, socket, and native ABI structures | Exposes native Microstack and WebRTC functionality through `WebRTC.dll`. |
| `Properties/Resources.Designer.cs` | `Resources` | Provides strongly typed access to the sample image resource. |

## Failure Modes and Troubleshooting

- **Server status is `Error`** — one of the sample HTML files could not be loaded or the local listener could not start. Confirm the process working directory contains both HTML files and that a local port can be opened.
- **A browser page loads but no connection forms** — inspect the generated offer endpoint, the POST path, and the browser's SDP exchange. The simple server only supports the paths handled by `MainForm`.
- **No public candidate is found** — enable STUN and verify DNS and outbound UDP access. For restrictive networks, configure TURN through application code.
- **Data-channel creation times out** — the channel acknowledgement did not arrive before the five-second lifetime timer expired. Check that both peers applied compatible offers and that the native DLL is loaded correctly.
- **The debug window reports queued data** — `NOT_ALL_DATA_SENT_YET` indicates backpressure rather than immediate failure. Continue only as the transport's send-ready callback permits.
- **Controls fail to update or the UI freezes** — marshal callback work to the Windows Forms message pump and avoid blocking the chain thread.
- **Native crashes or corrupted addresses** — verify that the C# P/Invoke declarations match the native ABI and that every allocated native socket pointer is released exactly once.

## Scope and Limitations

This sample intentionally uses a minimal HTTP parser and local rendezvous server. It does not provide authentication, persistent session storage, HTTPS, robust HTTP parsing, access control, or production-grade error reporting. Its value is as a reference for embedding the native WebRTC implementation in a C# Windows Forms application and for observing data-channel transport behavior.
