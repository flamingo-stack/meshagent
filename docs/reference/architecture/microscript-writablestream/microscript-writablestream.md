# Microscript Writablestream

The Microscript Writablestream module provides the native C side of a writable stream exposed to the Duktape-based Microscript runtime. It connects JavaScript-visible stream objects to native write and end callbacks, supports optional native flush handling, and records a pipe relationship with a readable stream.

The module is implemented in `microscript/ILibDuktape_WritableStream.h`. The header defines the stream state structure, callback contracts, a Duktape pointer-storage key, and the public lifecycle functions used to initialize, ready, and finish a writable stream.

## Purpose And Scope

Microscript Writablestream is a bridge rather than a complete transport implementation. It owns the bookkeeping required to associate a Duktape context and object with native stream callbacks. The application or another Microscript subsystem supplies the actual write sink, end sink, and optional flush behavior.

The module supports these responsibilities:

- Represent a writable stream in native code.
- Associate the native stream with a `duk_context` and an object handle.
- Forward incoming bytes to an `ILibDuktape_WritableStream_WriteHandler` callback.
- Notify native code when the stream ends through an `ILibDuktape_WritableStream_EndHandler` callback.
- Optionally perform a native flush operation and retain its user context.
- Track whether the stream is waiting for an end condition.
- Record a readable source when the writable stream is used as a pipe destination.
- Track whether the stream was created by JavaScript or native code and how many end bytes have been processed.

The implementation details of the function bodies are not included in the supplied component. Consequently, the exact Duktape property setup, callback scheduling behavior, ownership rules, and error propagation should be confirmed in the corresponding implementation file before changing integration code.

## Architectural Position

Microscript Writablestream sits between the Duktape runtime and native Microstack or MeshAgent subsystems. Duktape supplies the JavaScript execution context and object representation. Native callers provide callback implementations and may connect the stream to a readable source. The transport completion state returned by the write callback allows the native sink to report whether a write completed synchronously, remains pending, or requires another transport-specific state.

```mermaid
graph LR
    Runtime["Duktape Runtime"] -->|"JavaScript stream operations"| Bridge["Microscript Writablestream"]
    Bridge -->|"Write callback"| Sink["Native Write Sink"]
    Bridge -->|"End callback"| EndSink["Native End Sink"]
    Bridge -->|"Optional flush callback"| Flush["Native Flush Handler"]
    Source["Readable Stream"] -->|"Pipe relationship"| Bridge
    Sink -->|"ILibTransport_DoneState"| Bridge
```

## Core Types

### `ILibDuktape_WritableStream`

`ILibDuktape_WritableStream` is the native state record for one writable stream. Its fields fall into four groups: Duktape integration, flush and completion state, callback configuration, and pipe bookkeeping.

| Field | Type | Role |
| --- | --- | --- |
| `JSCreated` | `int` | Records whether the associated stream was created from the JavaScript side. The interpretation of nonzero values should be verified in the implementation. |
| `ctx` | `duk_context *` | Duktape context associated with the stream. |
| `obj` | `void *` | Opaque reference to the associated JavaScript object or native wrapper. |
| `OnWriteFlush` | `void *` | Opaque storage for a write-flush callback or related Duktape value. |
| `OnWriteFlushEx` | `ILibDuktape_WriteableStream_WriteFlushNative` | Optional native flush callback. The typedef name uses `Writeable`, matching the source spelling. |
| `OnWriteFlushEx_User` | `void *` | User data passed to `OnWriteFlushEx`. |
| `WaitForEnd` | `char` | Indicates that completion is waiting for an end condition. |
| `WriteSink` | `ILibDuktape_WritableStream_WriteHandler` | Native handler that receives stream bytes. |
| `EndSink` | `ILibDuktape_WritableStream_EndHandler` | Native handler notified when the writable stream ends. |
| `pipedReadable` | `void *` | Opaque reference to the readable object used as the pipe source. |
| `pipedReadable_native` | `struct ILibDuktape_readableStream *` | Native readable-stream pointer associated with the pipe. |
| `WriteSink_User` | `void *` | User data passed to `WriteSink`. |
| `endBytes` | `int` | Tracks end-related byte state. The precise counting semantics are implementation-defined. |
| `Reserved` | `int` | Reserved space for future or private state. Callers should not depend on it. |

### Related Readable Stream Type

The writable stream structure forward-declares `struct ILibDuktape_readableStream`. This avoids requiring the complete readable-stream definition in the header while still allowing the writable stream to retain a native pipe source pointer.

The relationship is directional: a readable stream can be recorded as the source piped into this writable stream. The writable stream does not embed a readable stream; it stores both an opaque object reference and a typed native pointer for the source.

## Callback Contracts

### Write Handler

```c
ILibTransport_DoneState (*ILibDuktape_WritableStream_WriteHandler)(
    struct ILibDuktape_WritableStream *stream,
    char *buffer,
    int bufferLen,
    void *user
);
```

The write handler receives:

- The destination writable stream.
- A mutable byte buffer.
- The buffer length in bytes.
- The user pointer supplied during initialization.

It returns `ILibTransport_DoneState`, allowing the native sink to communicate transport completion status. The callback contract does not state whether the buffer remains valid after the callback returns, so a handler should consume or copy data during the callback unless the implementation documents a longer lifetime.

### End Handler

```c
void (*ILibDuktape_WritableStream_EndHandler)(
    struct ILibDuktape_WritableStream *stream,
    void *user
);
```

The end handler receives the stream and the same user pointer associated with the write sink. It is the native notification point for end-of-stream processing.

### Native Flush Handler

```c
int (*ILibDuktape_WriteableStream_WriteFlushNative)(
    struct ILibDuktape_WritableStream *stream,
    void *user
);
```

This optional callback provides a native flush operation. Its integer result is intended to communicate the flush outcome to the surrounding implementation. The supplied declaration does not define the result values, so callers should use the implementation’s established conventions rather than inventing new meanings.

### Pipe Handler

```c
void (*ILibDuktape_WritableStream_PipeHandler)(
    struct ILibDuktape_WritableStream *stream,
    void *readableSource,
    void *user
);
```

The pipe handler type describes notification when a readable source is associated with the writable stream. It is declared in the header, but the public function declarations shown do not expose a pipe-handler registration function. It may be consumed internally by the implementation or by adjacent stream code.

## Public API

### `ILibDuktape_WritableStream_Init`

```c
ILibDuktape_WritableStream *ILibDuktape_WritableStream_Init(
    duk_context *ctx,
    ILibDuktape_WritableStream_WriteHandler WriteHandler,
    ILibDuktape_WritableStream_EndHandler EndHandler,
    void *user
);
```

Initializes a native writable-stream state object with a Duktape context, a write callback, an end callback, and callback user data.

Typical responsibilities of initialization include establishing the callback fields and associating the stream with the supplied Duktape context. Because the implementation body was not supplied, callers should verify whether initialization also creates the JavaScript object, allocates the native record, installs hidden pointer properties, or requires a subsequent call to `ILibDuktape_WritableStream_Ready`.

### `ILibDuktape_WritableStream_Ready`

```c
void ILibDuktape_WritableStream_Ready(
    ILibDuktape_WritableStream *stream
);
```

Marks or completes setup for a writable stream after initialization. The separate ready phase suggests that the stream may need to be fully configured before it can accept JavaScript writes or participate in a pipe. The exact transition and whether this function publishes the object to Duktape must be confirmed in the implementation.

### `ILibDuktape_WritableStream_Finish`

```c
void ILibDuktape_WritableStream_Finish(
    ILibDuktape_WritableStream *stream
);
```

Finishes a writable stream and performs the module’s termination and cleanup behavior. A caller should invoke it only according to the ownership rules established by the implementation, especially when the stream is connected to a readable source or has pending Duktape activity.

## Pointer Association

The macro below names a private Duktape pointer-storage key:

```c
#define ILibDuktape_WritableStream_WSPTRS "\xFF_WritableStream_PTRS"
```

The non-printable prefix makes the key suitable for private or reserved object properties. It provides a stable identifier for associating Duktape-visible stream state with native writable-stream pointers. Code outside the stream implementation should treat this key as an implementation detail and should not replace it with a human-readable property name.

## Lifecycle

A safe conceptual lifecycle is initialization, configuration, readiness, data delivery, end or flush processing, and finalization. The exact ordering of optional steps depends on the implementation and the caller that owns the stream.

```mermaid
stateDiagram-v2
    [*] --> Initialized
    Initialized --> Configured: callbacks and user data assigned
    Configured --> Ready: Ready called
    Ready --> Writing: write operation received
    Writing --> Ready: write completed
    Ready --> Flushing: flush requested
    Flushing --> Ready: flush result returned
    Ready --> Ending: end condition received
    Ending --> Finished: Finish called
    Finished --> [*]
```

### Initialization Phase

1. A caller supplies a Duktape context and native write and end handlers.
2. `ILibDuktape_WritableStream_Init` returns the stream state pointer.
3. The caller or implementation configures optional flush and pipe state as appropriate.

### Ready Phase

`ILibDuktape_WritableStream_Ready` separates object construction from active use. This is important when the stream needs to be linked to a Duktape object or when all native callback state must be present before JavaScript can write to it.

### Write Phase

When data reaches the writable stream, the implementation passes the buffer and byte count to `WriteSink`. The handler returns an `ILibTransport_DoneState`. The stream can use that result to coordinate native backpressure or completion behavior.

### Flush And End Phase

If a flush callback is configured, the implementation may invoke `OnWriteFlushEx` before end completion. `WaitForEnd` indicates that the stream can remain pending while it waits for end-related processing. `EndSink` is the native notification for the terminal stream event.

### Finish Phase

`ILibDuktape_WritableStream_Finish` ends the native lifecycle. It should be treated as a terminal operation unless the implementation explicitly documents reuse, because the stream may hold Duktape references, pipe relationships, or callback-owned resources.

## Data Flow

```mermaid
flowchart TD
    JavaScript["JavaScript Writable Stream"] -->|"write data"| Duktape["Duktape Context"]
    Duktape -->|"native bridge"| Stream["Writable Stream State"]
    Stream -->|"buffer and length"| WriteHandler["Write Sink Callback"]
    WriteHandler -->|"completion state"| Stream
    Stream -->|"optional operation"| FlushHandler["Native Flush Callback"]
    Stream -->|"end notification"| EndHandler["End Sink Callback"]
    Stream -->|"source association"| Readable["Native Readable Stream"]
```

## Write And Pipe Interaction

The writable stream can be used as a pipe destination. In that arrangement, the readable source is represented twice: `pipedReadable` stores an opaque reference suitable for bridge-level use, while `pipedReadable_native` stores a typed pointer for native stream operations.

```mermaid
sequenceDiagram
    participant Source as Readable Stream
    participant Stream as Writable Stream
    participant Sink as Native Write Sink
    participant Runtime as Duktape Runtime
    Source->>Stream: Pipe readable data
    Stream->>Runtime: Expose or route stream operation
    Runtime->>Stream: Deliver write request
    Stream->>Sink: Invoke WriteSink with buffer
    Sink-->>Stream: Return transport completion state
    Stream-->>Source: Continue or defer pipe flow
    Runtime->>Stream: Deliver end request
    Stream->>Sink: Invoke EndSink
```

The diagram describes the collaboration contract, not a guarantee that every write originates in Duktape or that every pipe implementation uses the same scheduling model. Native callers should follow the conventions of the adjacent readable-stream and transport implementations.

## Ownership And Resource Considerations

The header exposes raw pointers and opaque user data, so ownership is not self-describing. Integrators should establish the following before production use:

- Who allocates and frees the `ILibDuktape_WritableStream` record.
- Whether `Init` owns the supplied Duktape context or merely borrows it.
- Whether `obj` is a rooted Duktape value, a borrowed handle, or an opaque wrapper.
- Whether callback user data must remain valid through `Finish`.
- Whether a pending write or flush can outlive the initiating JavaScript call.
- Whether `Finish` unregisters the stream from a readable source and releases Duktape references.
- Whether callbacks may synchronously cause another write, end, or finish operation.

Because `WriteSink` receives a mutable `char *`, callback implementations should also verify whether the buffer may be modified and whether it is guaranteed to be non-null when `bufferLen` is zero.

## Error And Backpressure Boundaries

The write callback’s `ILibTransport_DoneState` return value is the primary native completion boundary visible in this header. The module itself does not declare an error object, exception callback, or status enumeration specific to Duktape. Error handling therefore likely crosses one of these boundaries:

- The write callback reports transport completion or failure through `ILibTransport_DoneState`.
- The Duktape-facing implementation records or propagates a JavaScript exception.
- The end callback performs native cleanup or reports terminal failure through surrounding state.
- The flush callback returns an implementation-defined integer result.

When adding behavior, preserve the existing transport completion convention and avoid interpreting callback return values without checking the implementation and related stream modules.

## Integration With Adjacent Microscript Modules

The module tree shows several adjacent stream-oriented components that may use compatible concepts:

- Microscript Readablestream supplies readable-side state and pipe-source behavior.
- Microscript Duplexstream combines readable and writable roles.
- Microscript Httpstream exposes writable and readable stream state around HTTP and WebSocket operations.
- Microscript Fs and Microscript Scriptcontainer each define their own writable and readable stream adapters for file and process I/O.
- Microscript Compressedstream and Microscript Encryptionstream can layer transformation or protection behavior around stream data.
- Microscript Eventemitter provides event-oriented signaling used by JavaScript-facing asynchronous objects.

These relationships are based on the supplied module tree and shared type names. No unverified documentation-file links are included because the corresponding generated module files were not supplied.

## Implementation Notes

- The callback typedef and the field name use both `Writable` and `Writeable` spellings. Preserve the source spelling when referring to `ILibDuktape_WriteableStream_WriteFlushNative`; avoid renaming public identifiers without checking all consumers.
- `JSCreated`, `WaitForEnd`, and `Reserved` are plain scalar fields with no enum definitions in the supplied header. Treat their values as private implementation state.
- `obj`, `OnWriteFlush`, and `pipedReadable` are opaque pointers. Do not cast them to assumed concrete types outside the implementation contract.
- `ILibDuktape_WritableStream_WSPTRS` is a private property key and should remain stable for compatibility with the implementation.
- The header includes `duktape.h` and `microstack/ILibParsers.h`; therefore, consumers need both the Duktape declarations and the Microstack transport/parser definitions available during compilation.

## Maintenance Checklist

When modifying Microscript Writablestream, verify the following:

1. Callback signatures remain ABI-compatible with existing native callers.
2. The write buffer lifetime and mutability assumptions remain documented and enforced.
3. The Duktape pointer association remains private and is cleaned up during finalization.
4. Readable-to-writable pipe state cannot outlive either endpoint.
5. Pending flush and end operations are safe when `Finish` is called.
6. `ILibTransport_DoneState` handling remains consistent with Microstack transport behavior.
7. JavaScript-created and natively-created streams follow the intended ownership path.
8. All platform-specific users continue to compile with the same opaque-pointer layout.

## Summary

Microscript Writablestream is the native writable-stream bridge for the Duktape Microscript environment. Its central state object joins a Duktape context and JavaScript object with native write, end, optional flush, and pipe state. `Init`, `Ready`, and `Finish` define the public lifecycle, while callback contracts delegate actual I/O and transport behavior to the surrounding MeshAgent subsystems.
