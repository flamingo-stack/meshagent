# Microscript Webrtc

The Microscript Webrtc module exposes native WebRTC peer connections and data channels to MeshAgent's Duktape-based scripting runtime. It is an adapter layer: JavaScript-facing objects and events are backed by the MicroStack WebRTC wrapper, while stream behavior is supplied by the Duktape duplex-stream and event-emitter infrastructure.

The module is available through the `ILibWebRTC` module name when TLS support is enabled. It creates peer-connection factories, negotiates SDP offers, reports ICE candidates, and presents WebRTC data channels as event-driven duplex streams.

## Purpose and Scope

Microscript Webrtc is responsible for:

- Registering the `ILibWebRTC` Duktape module.
- Creating and finalizing WebRTC connection factories.
- Creating peer connections backed by `ILibWrapper_WebRTC_Connection` objects.
- Translating native connection callbacks into Duktape events.
- Translating native data channels into Duktape objects with duplex-stream behavior.
- Forwarding data-channel backpressure, acknowledgements, closure, and inbound data.
- Configuring TURN servers and exposing TURN connection modes.
- Reusing the MeshAgent certificate when it is available.

It does not implement ICE, STUN, TURN, DTLS, SCTP, or SDP internally. Those responsibilities belong to the MicroStack WebRTC and wrapper layers. The module binds those services into the scripting environment.

## Architecture Overview

```mermaid
flowchart LR
    Script["Duktape Script"] -->|"require('ILibWebRTC')"| Module["Microscript Webrtc"]
    Module --> Factory["WebRTC Connection Factory"]
    Factory --> Connection["Peer Connection"]
    Connection --> Channel["Data Channel"]
    Channel --> Stream["Duktape Duplex Stream"]
    Factory --> Wrapper["MicroStack WebRTC Wrapper"]
    Wrapper --> Native["MicroStack WebRTC Engine"]
    Native --> Transport["ICE, STUN, TURN, DTLS, SCTP"]
    Module --> Events["Duktape Event Emitter"]
    Events --> Script
```

### Layer Responsibilities

| Layer | Responsibility | Main structures |
| --- | --- | --- |
| Duktape binding | Creates script objects, validates arguments, and dispatches events | `duk_context`, `ILibWebRTC_Duktape_Handlers` |
| Connection adapter | Associates a script peer connection with a native connection | `ILibWrapper_WebRTC_Connection` |
| Data-channel adapter | Associates a script data channel with a native data channel and stream | `ILibDuktape_WebRTC_DataChannel` |
| Wrapper layer | Provides connection-factory, connection, and data-channel operations | `ILibWrapper_WebRTC_*` |
| WebRTC engine | Handles network negotiation and reliable data transport | ICE, STUN, TURN, DTLS, and SCTP state |

## Module Initialization

`ILibDuktape_WebRTC_Init()` registers the module search handler under `ILibWebRTC`. It also exposes the `ILibWebRTC_TURN_ConnectModes` enumeration with these values:

- `DISABLED` — do not use TURN.
- `ENABLED` — permit TURN when required.
- `ALWAYS_RELAY` — force relay behavior.

When TLS is compiled out through `MICROSTACK_NOTLS`, the module still exposes the TURN enumeration, but it does not register the functional WebRTC module handler. The functional implementation therefore requires the TLS-enabled build path.

```mermaid
flowchart TD
    Init["ILibDuktape_WebRTC_Init"] --> Enum["Register TURN modes"]
    Init --> Search["Register ILibWebRTC module handler"]
    Search --> Push["ILibDuktape_WebRTC_Push"]
    Push --> Certificate["Read MeshAgent certificate"]
    Certificate --> Factory["Create connection factory"]
    Factory --> API["Expose createConnection"]
```

## Factory Lifecycle

The module creates a factory object with the identifier `webRTC`. The factory stores a native connection-factory pointer in a private Duktape property. The pointer is not a public API value; it is an ownership bridge used by the binding methods.

`ILibDuktape_WebRTC_Push()` creates the initial factory for the current chain. The factory also exposes `createNewFactory`, which calls `ILibDuktape_WebRTC_newFactory()` to create another factory using the current Duktape chain.

When a factory is finalized, the binding checks that the chain is not already being destroyed before removing the native factory from the chain. This avoids removing chain-owned state during chain teardown.

```mermaid
stateDiagram-v2
    [*] --> Created
    Created --> Active: "factory exposed"
    Active --> CreatingConnection: "createConnection()"
    CreatingConnection --> Active: "connection returned"
    Active --> Finalizing: "Duktape finalizer"
    Finalizing --> Removed: "remove factory from chain"
    Removed --> [*]
```

## Peer Connection API

Each connection is represented by a Duktape object with the identifier `webRTC.peerConnection`. The object stores its native pointer privately and exposes an `ID` property obtained from the wrapper.

### Methods

| Method | Behavior |
| --- | --- |
| `generateOffer()` | Generates a local SDP offer. Returns the offer string or `null` if generation fails. Candidate discovery is reported through the `candidate` event. |
| `setOffer(offer)` | Applies a remote SDP offer and returns the generated counter-offer. A non-string argument raises a Duktape error. Failure to create a counter-offer raises an error indicating that too many offers may be outstanding. |
| `createDataChannel(name[, streamNumber][, callback])` | Creates a data channel, optionally selecting an SCTP stream number and registering a one-time acknowledgement callback. |
| `closeDataChannels()` | Closes every data channel associated with the connection. |
| `addRemoteCandidate(candidate)` | Currently raises a `Not Supported Yet` error in the exposed API. The file contains a separate internal candidate helper, but the public method does not call it. |

### Events

| Event | Payload | Meaning |
| --- | --- | --- |
| `candidate` | Address options containing host and port | A local candidate was discovered while generating or applying an offer. |
| `dataChannel` | Data-channel object | The remote peer created a data channel. |
| `connected` | None | The peer connection became established. |
| `disconnected` | None | The peer connection was severed. |

The connection callback removes the private native connection pointer after disconnection. This prevents later operations from treating a disconnected native connection as usable.

## Offer and Candidate Flow

The binding uses the wrapper's offer methods and supplies a callback for candidates. Candidates are converted from native socket-address structures into Duktape option objects before being emitted.

```mermaid
sequenceDiagram
    participant App as "Duktape Script"
    participant Bind as "Microscript Webrtc"
    participant Wrap as "WebRTC Wrapper"
    participant Peer as "Remote Peer"

    App->>Bind: "generateOffer()"
    Bind->>Wrap: "GenerateOffer(candidate callback)"
    Wrap-->>Bind: "candidate address"
    Bind-->>App: "candidate event"
    Wrap-->>Bind: "local SDP offer"
    Bind-->>App: "offer string"
    App->>Bind: "setOffer(remote offer)"
    Bind->>Wrap: "SetOffer(offer, candidate callback)"
    Wrap-->>Bind: "candidate address"
    Bind-->>App: "candidate event"
    Wrap-->>Bind: "counter-offer"
    Bind-->>App: "counter-offer string"
    Wrap->>Peer: "Negotiate connection"
    Wrap-->>Bind: "connected or disconnected callback"
    Bind-->>App: "connection event"
```

### Candidate Representation

The emitted candidate payload is built from a `sockaddr_in6`-compatible native address. The code currently handles candidate emission through `ILibDuktape_SockAddrToOptions`. The internal `ILibWebRTC_Duktape_Connection_AddRemoteCandidate` helper accepts IPv4-style options and passes them to the native STUN module, but the public `addRemoteCandidate` method deliberately returns an unsupported-operation error instead.

## Data-Channel Adapter

A native data channel is exposed as a Duktape object identified as `webRTC.dataChannel`. The object contains:

- `name` — the friendly channel name supplied at creation time.
- `id` — the native WebRTC stream identifier.
- `ack` — an event raised when the peer acknowledges channel creation.
- Duplex-stream methods and events supplied by `ILibDuktape_DuplexStream`.
- `maxFragmentSize` — a configurable maximum payload fragment size.

The private `ILibDuktape_WebRTC_DataChannel` structure stores the native channel pointer, Duktape context, event emitter, duplex stream, and fragment-size limit. The native channel's `userData` points back to this structure, allowing asynchronous callbacks to recover the script-facing object.

```mermaid
classDiagram
    class ILibDuktape_WebRTC_DataChannel {
        native dataChannel
        duk_context ctx
        EventEmitter emitter
        DuplexStream stream
        int maxFragmentSize
    }
    class ILibWrapper_WebRTC_DataChannel {
        native parent
        native userData
        string channelName
        int streamId
    }
    class ILibDuktape_DuplexStream {
        write(data)
        end()
        pause()
        resume()
    }
    ILibWrapper_WebRTC_DataChannel --> ILibDuktape_WebRTC_DataChannel : "userData"
    ILibDuktape_WebRTC_DataChannel --> ILibDuktape_DuplexStream : "owns adapter"
```

## Data-Channel Data Flow

### Outbound Data

Writes to the Duktape writable side invoke `ILibDuktape_WebRTC_DataChannel_Stream_WriteSink`.

- String stream data is sent with the native string data type marker.
- Buffer data is sent with the native binary data type marker.
- If the stream is a buffer stream and the payload exceeds `maxFragmentSize`, the binding splits it into multiple native sends.
- If the native data-channel pointer is unavailable, the write returns a transport error.

### Inbound Data

The native `OnRawData` callback invokes `ILibDuktape_WebRTC_DataChannel_OnData`. The callback maps the native data type to a Duktape string or buffer and writes it to the readable side of the duplex stream.

### Backpressure and Closure

The stream adapter maps lifecycle signals to native operations:

- Writable end closes the native data channel.
- Stream pause calls `ILibSCTP_Pause` on the underlying SCTP session.
- Stream resume calls `ILibSCTP_Resume`.
- Native send readiness marks the Duktape stream ready.
- Native closure ends the readable stream and clears the native pointer.

```mermaid
flowchart TD
    Write["Script writes data"] --> Sink["Duplex stream write sink"]
    Sink --> Split{{"Payload exceeds limit?"}}
    Split -->|"Yes"| Fragments["Send bounded fragments"]
    Split -->|"No"| Send["Send one native message"]
    Fragments --> Ready["Native send completion"]
    Send --> Ready
    Ready --> Ack["Mark stream ready"]
    Native["Native data callback"] --> Type["Inspect data type"]
    Type --> Readable["Write string or buffer to readable side"]
    Readable --> Script["Script receives data"]
    Pause["Script pauses stream"] --> SCTPPause["Pause SCTP session"]
    Resume["Script resumes stream"] --> SCTPResume["Resume SCTP session"]
```

## Creating Data Channels

`createDataChannel` accepts a friendly name followed by optional arguments. Any numeric optional argument is treated as the requested stream number. Any function argument is registered as a one-time listener for the `ack` event.

If no stream number is supplied, the wrapper selects one automatically. If a stream number is supplied, the binding calls the extended native creation function with that number. The resulting native channel is immediately wrapped as a Duktape data-channel object.

```mermaid
flowchart TD
    Call["createDataChannel(name, options)"] --> Parse["Read name, stream number, callback"]
    Parse --> Select{{"Stream number supplied?"}}
    Select -->|"No"| Auto["Create channel with automatic stream"]
    Select -->|"Yes"| Explicit["Create channel on requested stream"]
    Auto --> Wrap["Wrap native channel"]
    Explicit --> Wrap
    Wrap --> Listener{{"Acknowledgement callback supplied?"}}
    Listener -->|"Yes"| Once["Register one-time ack listener"]
    Listener -->|"No"| Return["Return data-channel object"]
    Once --> Return
```

## Security and Certificate Handling

When the binding initializes a factory, it evaluates `require('MeshAgent')` and attempts to retrieve the agent server certificate from the MeshAgent object. If present, that certificate is supplied to the WebRTC connection factory. This lets the native WebRTC wrapper reuse the agent's certificate context rather than requiring a separate script-level certificate object.

The source also includes a `util_cert` component for the native certificate representation. The binding does not expose certificate internals as part of the documented script API.

## Lifetime and Finalization

The binding relies on both Duktape finalizers and native callbacks:

1. A factory finalizer removes the factory from the chain when safe.
2. A connection finalizer closes data channels and disconnects an active connection.
3. A data-channel finalizer clears native user data and closes the native channel.
4. A native close callback ends the Duktape stream and nulls the adapter's channel pointer.
5. Canary checks protect asynchronous callbacks from using invalid adapter memory.

This arrangement is important because native WebRTC callbacks can occur after the original script call has returned. The adapter keeps the Duktape object association until native closure or finalization makes it invalid.

```mermaid
sequenceDiagram
    participant Script as "Duktape Script"
    participant Adapter as "Duktape Adapter"
    participant Native as "Native WebRTC"
    participant Stream as "Duplex Stream"

    Script->>Adapter: "Create connection and data channel"
    Adapter->>Native: "Store userData and callbacks"
    Native-->>Adapter: "Data, ack, ready, or close"
    Adapter-->>Stream: "Dispatch stream event or data"
    Script->>Adapter: "Object becomes collectible"
    Adapter->>Native: "Clear userData and close"
    Native-->>Adapter: "Close callback"
    Adapter->>Stream: "End readable side"
```

## Optional WebRTC Diagnostics

When `_WEBRTCDEBUG` is enabled, the connection emitter defines diagnostic events for SCTP and DTLS-related activity, including congestion-window changes, RTT calculation, retransmission, SACK receipt, receiver credits, and packet retry information. Debug callbacks are registered lazily when a listener is attached, reducing overhead when diagnostics are unused.

These diagnostic events are implementation-level events whose names begin with an underscore. They are not created in builds without `_WEBRTCDEBUG`.

## Dependencies Within the Module Tree

The source directly integrates with the following module areas:

- **MicroStack WebRTC** — native ICE, STUN, TURN, DTLS, SCTP, and WebRTC connection behavior.
- **MicroStack Wrapper WebRTC** — connection factories, peer connections, and data-channel operations.
- **Microscript Duktape** — Duktape contexts, object properties, buffers, methods, and finalizers.
- **Microscript Helpers** — chain access, socket-address conversion, error handling, and MeshAgent certificate lookup.
- **Microscript Event Emitter** — connection and data-channel events.
- **Microscript Duplex Stream** — readable and writable data-channel behavior.
- **MicroStack Parsers** — shared chain and transport infrastructure.

These dependencies are part of the module tree supplied for this documentation. Their detailed implementation is intentionally not duplicated here.

## Operational Considerations

- The functional module depends on a TLS-enabled build; `MICROSTACK_NOTLS` disables the functional registration path.
- A script must handle `candidate`, `connected`, `disconnected`, and `dataChannel` events to coordinate negotiation and channel lifecycle.
- `maxFragmentSize` only fragments buffer writes. String writes are sent through the normal string path.
- Remote candidate injection is not currently available through the public API.
- Closing a connection also closes its associated data channels.
- Native asynchronous callbacks should be treated as event-driven; callers should not assume that a method call completes network negotiation synchronously.

## Source Components

The module is implemented in `microscript/ILibDuktape_WebRTC.c`. Its primary structures are:

- `ILibWebRTC_Duktape_Handlers` — connection-level Duktape context, object, emitter, and optional diagnostics state.
- `ILibDuktape_WebRTC_DataChannel` — data-channel native pointer, emitter, duplex stream, and fragmentation configuration.
- `sockaddr_in6` — native candidate address representation used by offer callbacks.
- `util_cert` — native certificate representation used when creating the WebRTC factory.

Together, these components form the bridge between MeshAgent scripts and the native WebRTC transport stack.
