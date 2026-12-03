# Microscript Readablestream

## Purpose

The Microscript Readablestream module provides the native C implementation of a Duktape-compatible readable stream for MeshAgent's Microscript runtime. It connects native producers to JavaScript consumers, supports readable-to-writable piping, and coordinates delivery with the Microstack chain event loop.

The module is implemented by `microscript/ILibDuktape_ReadableStream.c` and `microscript/ILibDuktape_ReadableStream.h`. Its public behavior follows the familiar Node.js-style readable stream model: data is emitted while flowing, data is retained while paused, and downstream writable streams can apply backpressure.

## Architectural Role

Microscript Readablestream sits between native event-driven code and JavaScript objects hosted by Duktape. Native producers call `ILibDuktape_readableStream_WriteDataEx()` and `ILibDuktape_readableStream_WriteEnd()`. The module then chooses the safest delivery path:

- Directly invokes a native writable sink when the destination is an internal writable stream.
- Schedules JavaScript method calls on the Microstack chain thread for non-native destinations.
- Emits `data`, `end`, `close`, and `error` events through the EventEmitter integration.
- Pauses the producer when a destination cannot accept more data or when a thread/context transition is required.
- Buffers pending data and retries it when the stream resumes.

```mermaid
flowchart LR
    Producer["Native Producer"] --> Write["WriteDataEx"]
    Write --> Dispatch{{"Destination Available?"}}
    Dispatch -->|"Native sink"| Writable["Writable Stream"]
    Dispatch -->|"JavaScript sink"| Chain["Microstack Chain"]
    Dispatch -->|"No consumer"| Buffer["Paused Data Buffer"]
    Chain --> Emitter["Duktape EventEmitter"]
    Emitter --> Data["data Event"]
    Buffer --> Resume["resume or Pipe"]
    Resume --> Write
    Writable --> Flush["Write Flush"]
    Flush --> Resume
```

## Core Components

### `ILibDuktape_readableStream`

`ILibDuktape_readableStream` is the native state object associated with a JavaScript readable stream. It stores:

- The Duktape context and owning Microstack chain.
- The JavaScript object handle and EventEmitter instance.
- The linked list of downstream pipes.
- Locking and counters used to coordinate concurrent pipe dispatch.
- Pause, resume, end, and unpipe state.
- Optional callbacks supplied by the native producer for pause, resume, and unshift operations.
- References to deferred Duktape immediates used when an operation must be retried on the event loop.

The structure deliberately keeps both JavaScript references, such as `pipeArray`, and native linked-list references, such as `nextWriteable`. The array preserves Duktape object ownership, while the linked list allows data dispatch without repeatedly traversing JavaScript objects.

### `ILibDuktape_readableStream_nextWriteablePipe`

`ILibDuktape_readableStream_nextWriteablePipe` represents one destination attached through `pipe()`. It contains:

- `writableStream`, the JavaScript destination object.
- `nativeWritable`, when the destination exposes the module's native writable-stream representation.
- `previous` and `next` links for efficient insertion and removal.

A native destination is dispatched through its native `WriteSink`. A JavaScript-only destination is dispatched by invoking its `write` method on the Duktape chain thread.

### `ILibDuktape_readableStream_bufferedData`

`ILibDuktape_readableStream_bufferedData` is a variable-sized queue node used for paused writes and deferred cross-thread delivery. Each node records:

- The Duktape context associated with the operation.
- The stream's reserved data-type value.
- The byte length.
- A flexible array containing the copied payload.

The queue is released by `ILibDuktape_ReadableStream_DestroyPausedData()`, the stream finalizer, or `_getBufferedWrites()` after the buffered data has been concatenated for JavaScript.

## Initialization And JavaScript Surface

`ILibDuktape_ReadableStream_InitEx()` creates the native backing buffer, stores it on the JavaScript object, initializes the pipe array and lock, creates the EventEmitter, and registers the stream methods and events.

The initialization function accepts three optional native callbacks:

- `OnPause` is called when the producer must stop or slow delivery.
- `OnResume` is called when buffered data has drained and production may continue.
- `OnUnshift` handles data pushed back to the front of a stream.

The public methods and properties installed by initialization are:

| API | Behavior |
| --- | --- |
| `pause()` | Requests flowing delivery to stop. Fails when no pause handler is available. |
| `resume()` | Flushes buffered data and restarts production when possible. |
| `pipe(destination, options)` | Attaches a writable destination and enables flowing delivery. |
| `unpipe(destination)` | Removes one destination, or all destinations when no destination is supplied. |
| `isPaused()` | Reports the native paused state. |
| `unshift(buffer)` | Passes data back to a producer-specific unshift handler. |
| `_pipedStreams` | Exposes the JavaScript pipe array for internal inspection. |
| `_getBufferedWrites()` | Concatenates and returns buffered writes as a Duktape Buffer, then clears the queue. |

The EventEmitter exposes `data`, `end`, `close`, and `error`. A writable destination receives `pipe` and `unpipe` notifications when it is attached or removed.

## Data Delivery And Backpressure

Native producers submit data with `ILibDuktape_readableStream_WriteDataEx()`. The `streamReserved` argument identifies whether the payload should be treated as a buffer or string. A zero reserved value is dispatched as a Node.js-compatible Buffer; a nonzero value is dispatched as a string unless a downstream implementation interprets the value differently.

The delivery algorithm is:

1. Validate the stream and reject payloads larger than `INT32_MAX`.
2. If the stream is paused, copy the payload into the paused-data queue and return the paused state.
3. Mark pipe dispatch as active and count all destinations.
4. Dispatch to native writable sinks through `WriteSink`.
5. Dispatch to JavaScript writable streams directly when already on the chain thread, or schedule a chain callback otherwise.
6. If a native sink reports incomplete delivery, register `ILibDuktape_readableStream_WriteData_Flush()` as its completion callback.
7. If all destinations complete, emit `data` to listeners when present.
8. If no consumer is ready, buffer the data when a pause handler exists.
9. Invoke the pause handler whenever delivery cannot safely continue.

```mermaid
flowchart TD
    Start["Write Data"] --> Valid["Validate Stream And Length"]
    Valid --> Paused{{"Already Paused?"}}
    Paused -->|"Yes"| Queue["Copy To Paused Queue"]
    Paused -->|"No"| Pipes["Dispatch To Pipes"]
    Pipes --> Native["Native WriteSink"]
    Pipes --> Script["JavaScript write Method"]
    Native --> Complete{{"All Writes Complete?"}}
    Script --> Complete
    Complete -->|"No"| Pause["Pause Producer"]
    Complete -->|"Yes"| Listener{{"data Listener Exists?"}}
    Listener -->|"Yes"| Emit["Emit data"]
    Listener -->|"No"| Store["Buffer Or Finish"]
    Queue --> Resume["Wait For Resume"]
    Pause --> Resume
    Resume --> Flush["Flush Buffered Data"]
    Flush --> Pipes
```

`ILibDuktape_readableStream_WriteData_Flush()` decrements the pending destination count. Once the final destination completes, it clears the in-progress state and attempts to flush queued data. This prevents the producer from resuming before every attached destination has accepted the current write.

## Pause, Resume, And Buffering

Pausing is both a JavaScript-visible state and a native flow-control signal. `pause()` sets `paused` and calls the configured pause handler. A write received while paused is copied into a linked queue rather than being lost.

`resume()` calls `ILibDuktape_readableStream_resume_flush()`. The flush routine first checks whether a consumer exists. It then removes queued nodes one at a time and resubmits each payload through the normal dispatch path. If a write cannot complete, the remaining queue is retained and the stream remains paused. When the queue drains, the resume handler is called.

The implementation also pauses temporarily when a native callback arrives from a non-chain thread and JavaScript must be invoked on the chain thread. On Windows, an APC and an additional event-loop dispatch protect against reentrant Winsock calls. On other platforms, `Duktape_RunOnEventLoop()` performs the context switch.

## Piping And Unpiping

### Piping

`pipe()` adds the destination to both the JavaScript pipe array and the native linked list. If the destination exposes the writable-stream pointer property, the implementation caches its native writable state and avoids a JavaScript call for each chunk.

The optional pipe options are interpreted as follows:

- `dataTypeSkip`: stores a value used to bypass a matching data type when the destination is being dispatched.
- `end`: when false, prevents the readable stream from propagating `end` to the destination.

A pipe operation requested while another dispatch is active is deferred with a Duktape immediate. This avoids changing the destination list while it is being traversed. Once the pipe is installed, the destination receives a `pipe` event. A paused readable stream schedules a later resume so multiple chained pipe operations can finish first.

### Unpiping

`unpipe()` marks unpipe work as active and schedules removal on the next event-loop turn. Deferring the removal prevents a destination list from being modified from inside an active write callback.

When a specific destination is provided, only that linked-list node and its JavaScript array entry are removed. With no destination, all destinations receive `unpipe`, the linked list is cleared, and a new pipe array is installed. The stream is paused first when required to prevent writes from racing with removal.

## End And Close Semantics

`ILibDuktape_readableStream_WriteEnd()` is responsible for one-time end propagation. If called off the chain thread, it schedules itself on the chain. On the chain thread it:

1. Ignores duplicate end notifications using `endRelayed`.
2. Calls `end()` on each destination unless end propagation was disabled.
3. Emits the readable stream's `end` event.

`ILibDuktape_readableStream_Closed()` calls the end path, emits `close` when listeners exist, and then invokes `unpipe()` to detach downstream destinations. This makes closure terminal for the stream's active data flow.

## Threading And Lifetime Safety

The module assumes that Duktape calls occur on the Microstack chain thread. Native producers may, however, generate data on other threads. The implementation addresses this boundary with:

- `pipeLock` around pipe-list and dispatch-state changes.
- Atomic or lock-protected pending-write counters, depending on platform support.
- Chain-thread scheduling for JavaScript calls.
- Memory-canary checks before continuing with asynchronous state.
- Duktape heap references retained through the pipe array and deferred immediate objects.
- A finalizer that clears deferred immediates and frees paused data.

A caller integrating a native producer should provide valid pause and resume handlers whenever the source can be flow-controlled. Without those handlers, `pause()` and `resume()` report unsupported behavior and the module cannot reliably apply backpressure.

## Integration With Related Microscript Streams

Microscript Readablestream is a foundational stream primitive rather than a standalone transport. The module tree shows it alongside the following consumers and extensions:

- The Microscript Writablestream module provides writable destinations that can be recognized and dispatched through native write sinks.
- The Microscript Duplexstream module combines readable and writable behavior for bidirectional or transforming flows.
- The Microscript Httpstream, Fs, Childprocess, Memorystream, and Scriptcontainer modules expose stream-backed I/O surfaces that can use readable semantics.
- The Microscript Eventemitter and Eventemitter Impl modules supply event registration and event dispatch behavior.
- The Microscript Helpers and Duktape modules provide context, event-loop, buffer, and object-lifetime operations used by this implementation.
- Microstack Parsers supplies the chain, memory, locking, and event-loop infrastructure used to schedule work and protect shared state.

These relationships are implementation-level integrations inferred from the included headers and module tree; the Readablestream module does not define transport protocols or operating-system I/O itself.

## Operational Considerations

- Keep writes below `INT32_MAX`; larger payloads are rejected by the current implementation.
- Do not mutate the pipe list from a write callback. Use `pipe()` or `unpipe()` and allow the deferred operation to run.
- Ensure a producer honors the pause callback before submitting more data.
- Treat `end` as one-shot. Duplicate calls are intentionally ignored after the first relay.
- Use `_getBufferedWrites()` only when ownership of the queued data should be transferred into a single concatenated Buffer.
- Preserve the Duktape context and chain associated with the stream for the lifetime of all asynchronous callbacks.

## Source Layout

| File | Responsibility |
| --- | --- |
| `microscript/ILibDuktape_ReadableStream.h` | Native state structures, callback types, initialization APIs, write/end declarations, and convenience macros. |
| `microscript/ILibDuktape_ReadableStream.c` | Stream initialization, event and method registration, buffering, dispatch, backpressure, pipe management, end/close handling, and finalization. |
