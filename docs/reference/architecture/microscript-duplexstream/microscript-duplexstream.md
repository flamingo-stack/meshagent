# Microscript Duplexstream

## Purpose

The Microscript Duplexstream module provides the native C bridge for bidirectional streams exposed through the Duktape JavaScript runtime. It combines a readable side and a writable side into one stream object, and supplies a transform abstraction for consuming input, producing output, and respecting downstream backpressure.

The implementation is centered on two source files:

- `microscript/ILibDuktape_DuplexStream.h` defines the native stream structures, callback contracts, initialization APIs, and convenience operations.
- `microscript/ILibDuktape_DuplexStream.c` wires callbacks between the readable and writable stream implementations and implements transform flow control.

## Architectural Overview

A duplex stream owns two complementary native objects. The writable side accepts data from the JavaScript-facing stream and invokes the host's write and end callbacks. The readable side emits data to consumers, tracks pause and resume state, and handles pipe and unshift behavior.

```mermaid
flowchart LR
    JS["Duktape Stream Object"] --> DS["ILibDuktape_DuplexStream"]
    DS --> WS["Writable Stream Side"]
    DS --> RS["Readable Stream Side"]
    WS --> WH["Native Write and End Callbacks"]
    RS --> PH["Pause, Resume, Pipe, and Unshift Hooks"]
    RS --> OUT["Readable Consumers"]
```

The module also exposes a transform pair. A transform has a writable source and a readable target. Input arriving at the source is passed to a native transform callback, while the target's paused state determines whether the source reports completion or asks its producer to wait.

```mermaid
flowchart TD
    Input["Writable Input"] --> Source["Transform Source"]
    Source --> Handler["Native Transform Handler"]
    Handler --> Target["Transform Target"]
    Target --> Consumer["Readable Consumer"]
    Target --> State{{"Target Paused?"}}
    State -->|"yes"| Wait["Return Incomplete"]
    State -->|"no"| Complete["Return Complete"]
```

## Components

| Sub-module | Focus |
| --- | --- |
| [Duplex Stream Core](microscript-duplexstream/duplex_stream_core/duplex_stream_core.md) | Bidirectional stream state, callback adapters, guarded readable operations, and native writable lookup |
| [Transform Stream](microscript-duplexstream/transform_stream/transform_stream.md) | Writable-to-readable transformation, end propagation, pipe notification, and backpressure |

### Duplex Stream Core

The duplex stream core owns the lifetime-visible state for both directions and adapts native callbacks to the lower-level readable and writable stream APIs. It supports:

- write delivery through `ILibDuktape_DuplexStream_WriteHandler`;
- end notification through `ILibDuktape_DuplexStream_EndHandler`;
- pause and resume notification through `ILibDuktape_DuplexStream_PauseResumeHandler`;
- optional read-side unshift handling through `ILibDuktape_DuplexStream_UnshiftHandler`;
- data, end, and closed operations on the readable side;
- extraction of a native writable stream from a Duktape stream object.

See [Duplex Stream Core](microscript-duplexstream/duplex_stream_core/duplex_stream_core.md) for the callback and lifecycle details.

### Transform Stream

The transform implementation composes a writable source with a readable target. It forwards input to a caller-provided transform handler, propagates end-of-input to the target, notifies the caller when the target is piped, and resumes the source when the target becomes writable again.

See [Transform Stream](microscript-duplexstream/transform_stream/transform_stream.md) for the data-flow and backpressure behavior.

## Data And Control Flow

### Duplex Write Path

1. `ILibDuktape_DuplexStream_InitEx` creates a Duktape-backed native buffer and stores it on the JavaScript object under an internal property.
2. The initializer creates a readable stream and a writable stream, passing adapter callbacks that retain the duplex object as their user value.
3. Data delivered to the writable side reaches `ILibDuktape_DuplexStream_OnWrite` and then the configured native write handler.
4. The native write handler returns an `ILibTransport_DoneState`, allowing the underlying transport to indicate completion or incomplete processing.
5. End delivery reaches `ILibDuktape_DuplexStream_OnEnd`, which invokes the configured end handler when one is present.

### Read And Flow-Control Path

The readable side calls the configured pause and resume handlers when its consumption state changes. `ILibDuktape_DuplexStream_WriteData` and `ILibDuktape_DuplexStream_WriteDataEx` place native data on that readable side, while `ILibDuktape_DuplexStream_WriteEnd` signals end-of-stream. The convenience macros first check the memory canary, preventing operations on an invalid native object.

An optional unshift callback lets a consumer return bytes to the duplex stream. If no unshift callback was supplied, the adapter reports zero bytes handled.

### Transform Path

A transform's source is a writable stream and its target is a readable stream. The source write sink records whether an end marker was observed, invokes the native transform callback, and reports `COMPLETE` only when the target is not paused. The end sink ensures a final transform notification is delivered if the source did not already report end, then closes the target.

When the target resumes, the transform calls `ILibDuktape_WritableStream_Ready` on its source. This is the key backpressure release path: downstream pause prevents the source from reporting completion, and downstream resume makes the source ready for more input.

## Duktape Integration

Both native objects are retained by fixed buffers attached to Duktape objects using internal property names. This keeps native state associated with the JavaScript object without exposing the C structures as ordinary script values.

`ILibDuktape_DuplexStream_GetNativeWritable` accepts a Duktape heap pointer, checks for the writable-stream property, and returns the native writable stream only when it is not marked as JavaScript-created. A null result therefore indicates either that the property is absent or that the object is not backed by the native writable implementation expected by this module.

## Safety And Ownership Notes

- Callback pointers are stored as opaque fields and invoked only when the corresponding callback was supplied.
- The caller-provided `user` pointer is passed back to native callbacks and is not owned by the stream implementation.
- The duplex object stores its parent Duktape heap pointer so the JavaScript object can remain associated with native state.
- The convenience data, end, ready, and closed operations use `ILibMemory_CanaryOK` before dereferencing the duplex object.
- Transform initialization requires a transform handler. The unshift and piped-sink handlers are optional, but callers must provide an unshift handler if they need target-side unshift behavior.

## Related Module Boundaries

The module depends directly on the readable and writable stream contracts included by `ILibDuktape_ReadableStream.h` and `ILibDuktape_WritableStream.h`. Higher-level modules such as HTTP, file-system, memory, and script-container integrations can build specialized streams on these contracts; their specific behavior belongs to those modules rather than to Microscript Duplexstream.

## Source Inventory

| Source | Responsibility |
| --- | --- |
| `microscript/ILibDuktape_DuplexStream.h` | Native types, callback signatures, initialization APIs, and convenience macros |
| `microscript/ILibDuktape_DuplexStream.c` | Callback adapters, transform implementation, Duktape buffer association, and native writable lookup |
