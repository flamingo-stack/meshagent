# Duplex Stream Core

## Responsibility

The Duplex Stream Core implements a native object that presents readable and writable behavior as one Duktape stream. Its state is defined by `ILibDuktape_DuplexStream` and contains the native readable stream, native writable stream, callback pointers, user context, and the parent JavaScript object reference.

## Initialization

`ILibDuktape_DuplexStream_InitEx` creates a fixed native buffer and stores it on the Duktape object under the internal duplex-stream pointer property. It then initializes the readable and writable halves with adapter callbacks. The simpler `ILibDuktape_DuplexStream_Init` macro omits the optional unshift callback.

The initializer accepts independent callbacks for writes, end-of-input, pause, resume, and optional unshift processing. The supplied `user` pointer is retained and returned to every native callback.

## Callback Adapters

- `ILibDuktape_DuplexStream_OnWrite` forwards writable data and returns the configured `ILibTransport_DoneState`.
- `ILibDuktape_DuplexStream_OnEnd` forwards writable completion.
- `ILibDuktape_DuplexStream_OnPause` and `ILibDuktape_DuplexStream_OnResume` forward readable flow-control changes.
- `ILibDuktape_DuplexStream_OnUnshift` forwards the number of bytes to be returned to the stream, or returns zero when no handler was installed.

The adapters receive the native duplex object as their callback user value, then pass the original caller context stored in the object to the configured handler.

## Readable-Side Operations

The header supplies guarded operations for common producer actions:

- `ILibDuktape_DuplexStream_WriteData` writes ordinary bytes to the readable side.
- `ILibDuktape_DuplexStream_WriteDataEx` writes bytes with a reserved stream value.
- `ILibDuktape_DuplexStream_WriteEnd` marks readable end-of-stream.
- `ILibDuktape_DuplexStream_Closed` marks the readable side closed.
- `ILibDuktape_DuplexStream_Ready` makes the writable side ready for more input.

Each operation checks the memory canary before accessing the native object. Invalid objects return a failure-style value where the macro has a return value and perform no operation for the ready and closed forms.

## Native Writable Lookup

`ILibDuktape_DuplexStream_GetNativeWritable` resolves a Duktape heap pointer back to its writable stream. It looks for the writable-stream native property, extracts the associated buffer, and rejects objects marked `JSCreated`. This prevents native code from treating a script-created writable object as an internally owned native stream.

## Interaction Model

```mermaid
sequenceDiagram
    participant Producer
    participant Writable as "Writable Side"
    participant Adapter as "Duplex Adapter"
    participant Host as "Native Handler"
    participant Readable as "Readable Side"

    Producer->>Writable: write bytes
    Writable->>Adapter: OnWrite
    Adapter->>Host: WriteHandler
    Host-->>Adapter: completion state
    Adapter-->>Writable: completion state
    Host->>Readable: WriteData
    Readable-->>Producer: readable data
```

## Ownership Boundary

The stream owns its native Duktape-associated buffers and the two stream wrappers created during initialization. It does not own the caller's user pointer or callback context. Callers should keep that context valid for the lifetime of the stream and should use the close and end operations according to the surrounding stream contract.
