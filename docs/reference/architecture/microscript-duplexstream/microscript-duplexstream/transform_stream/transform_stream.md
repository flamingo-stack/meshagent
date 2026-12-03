# Transform Stream

## Responsibility

The Transform Stream composes a writable source with a readable target. It is represented by `ILibDuktape_Transform`, which tracks the Duktape context, source and target stream objects, whether the target has been piped, whether the writer has ended, and the native transform callbacks.

## Construction

`ILibDuktape_Transform_InitEx` stores the transform state in a fixed Duktape buffer, initializes the writable source, initializes the readable target, and installs the target pipe hook. The `ILibDuktape_Transform_Init` macro is a convenience form that leaves unshift handling disabled.

The transform callbacks are:

- `ILibDuktape_TransformStream_TransformHandler` receives input bytes, a reserved value, and an end or flush indicator.
- `ILibDuktape_TransformStream_UnShiftHandler` handles bytes returned through target unshift behavior.
- `ILibDuktape_TransformStream_TargetPipedHandler` is notified when the target becomes piped.

## Input Processing

`ILibDuktape_Transform_WriteSink` is the source writable callback. It records whether the source has observed an end marker, invokes the native transform handler, and bases its completion result on `target->paused`:

- an unpaused target returns `ILibTransport_DoneState_COMPLETE`;
- a paused target returns `ILibTransport_DoneState_INCOMPLETE`.

This makes downstream readable pressure visible to the upstream writable producer.

## End Propagation

`ILibDuktape_Transform_EndSink` guarantees that the transform callback receives a final notification when an end notification was not already observed. It then calls `ILibDuktape_readableStream_WriteEnd` on the target so consumers see end-of-stream after the final transform work.

The `writerEnded` field prevents duplicate final notifications. A normal input callback can mark the field when an end marker accompanies the final buffer; the end sink then avoids sending the same terminal event again.

## Pause, Resume, And Pipe Hooks

The target pause callback is intentionally a no-op because pause is accounted for by `ILibDuktape_Transform_WriteSink`. The target resume callback calls `ILibDuktape_WritableStream_Ready` on the source, releasing the upstream producer.

When a consumer pipes the target, `ILibDuktape_Transform_ReaderPipeHook` sets `readerIsPiped` and invokes the optional piped-sink callback. The unshift hook forwards byte counts to the optional native unshift handler.

```mermaid
flowchart TD
    Source["Transform Source"] --> Write["Transform Write Sink"]
    Write --> Native["Native Transform Handler"]
    Native --> Target["Transform Target"]
    Target --> Paused{{"Target Paused?"}}
    Paused -->|"yes"| Incomplete["Source Reports Incomplete"]
    Paused -->|"no"| Complete["Source Reports Complete"]
    Target --> Resume["Target Resumes"]
    Resume --> Ready["Source Ready"]
    Source --> End["End Sink"]
    End --> Close["Target Write End"]
```

## Data Contract

The transform handler receives the source's reserved stream value, the input buffer and length, and a flush indicator. During ordinary writes, the buffer contains input data. During terminal processing, the handler may receive a null buffer and zero length with a negative flush value, allowing it to emit final output before the target is ended.

## Backpressure Guidance

Transform handlers should write output to the target according to the readable-stream contract and should not assume that a successful source callback means the consumer has processed all output. The source completion state deliberately reflects target pause state, while target resume explicitly re-arms the source.
