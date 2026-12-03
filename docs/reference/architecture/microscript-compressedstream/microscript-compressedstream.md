# Microscript Compressedstream

The Microscript Compressedstream module exposes zlib-backed compression and decompression to the Duktape-based Microscript runtime. It provides streaming duplex objects for incremental data processing, convenience functions for one-shot raw DEFLATE operations, and native C helpers for callers that already manage input and output buffers.

The module is implemented by `microscript/ILibDuktape_CompressedStream.c`. Its primary native state object is `ILibDuktape_CompressorStream`, which connects a Duktape object to an `ILibDuktape_DuplexStream`, a zlib `z_stream`, and a running CRC-32 value.

## Purpose and Scope

Microscript Compressedstream serves three related use cases:

- **Streaming compression:** `createCompressor()` accepts input chunks and emits compressed chunks.
- **Streaming decompression:** `createDecompressor()` accepts compressed chunks and emits decompressed chunks.
- **One-shot conversion:** `deflate()` and `inflate()` collect stream output into a single Duktape buffer.
- **Native buffer conversion:** `ILibDeflate()` and `ILibInflate()` operate directly on C buffers and report output length, capacity errors, and CRC mismatches.

The implementation uses zlib for the actual DEFLATE and INFLATE state machines. The stream layer supplies event delivery, writable input, readable output, end handling, and backpressure integration.

## Architecture Overview

```mermaid
flowchart LR
    Script["Microscript Code"] --> Loader["Duktape Module Loader"]
    Loader --> Module["compressed-stream Module"]
    Module --> Compressor["Compressor Duplex Stream"]
    Module --> Decompressor["Decompressor Duplex Stream"]
    Compressor --> Zlib["zlib Deflate State"]
    Decompressor --> ZlibInflate["zlib Inflate State"]
    Compressor --> Output["Readable Data Events"]
    Decompressor --> Output
    Module --> OneShot["One-Shot Helpers"]
    OneShot --> Native["ILibDeflate and ILibInflate"]
```

`ILibDuktape_CompressedStream_init()` registers the `compressed-stream` module with the Duktape module-search system. When the module is loaded, `ILibDuktape_CompressedStream_PUSH()` creates the module object and installs its four public methods.

## Module API

The module object is identified internally as `compressedStream`. It exposes the following methods:

| Method | Role | Output model |
| --- | --- | --- |
| `createCompressor(options)` | Create an incremental compressor | Duplex stream with `data` events |
| `createDecompressor(options)` | Create an incremental decompressor | Duplex stream with `data` events |
| `deflate(buffer)` | Compress one buffer using raw DEFLATE | One collected buffer |
| `inflate(buffer)` | Decompress one buffer using raw INFLATE | One collected buffer |

The stream constructors return Duktape objects initialized through the shared duplex-stream implementation. The objects expose the stream behavior supplied by that implementation, including input writes, ending, readable data events, and pause/resume behavior.

## Native State Model

The `ILibDuktape_CompressorStream` structure is used for both compression and decompression despite its name.

| Field | Description |
| --- | --- |
| `ctx` | Duktape context used to access the owning JavaScript object and retained buffers |
| `object` | Duktape heap reference for the stream object |
| `ds` | Underlying `ILibDuktape_DuplexStream` instance |
| `Z` | zlib `z_stream` state for `deflate()` or `inflate()` |
| `crc` | CRC-32 accumulated over bytes emitted by the stream |

Native state is stored in a Duktape buffer property. A finalizer releases the zlib state if the stream is garbage-collected before an explicit end operation completes.

```mermaid
classDiagram
    class ILibDuktape_CompressorStream {
        duk_context* ctx
        void* object
        ILibDuktape_DuplexStream* ds
        z_stream Z
        uint32_t crc
    }
    class ILibDuktape_DuplexStream {
        writable input
        readable output
        pause and resume callbacks
        end callback
    }
    class z_stream {
        avail_in
        next_in
        avail_out
        next_out
        allocator state
    }
    ILibDuktape_CompressorStream --> ILibDuktape_DuplexStream : owns
    ILibDuktape_CompressorStream --> z_stream : maintains
```

## Streaming Compression

`createCompressor(options)` creates a duplex stream and initializes zlib with either `deflateInit()` or `deflateInit2()`.

When an options object is supplied, the implementation reads these properties:

| Property | Default when options are supplied | zlib meaning |
| --- | --- | --- |
| `LEVEL` | `Z_DEFAULT_COMPRESSION` | Compression level |
| `STRATEGY` | `Z_DEFAULT_STRATEGY` | Deflate strategy |
| `WBITS` | `-MAX_WBITS` | Window and wrapper configuration |

Without an options object, the constructor uses `deflateInit()` and therefore uses zlib's normal default wrapper configuration. With an options object, the default `WBITS` is `-MAX_WBITS`, which selects raw DEFLATE behavior.

Each write is processed by `ILibDuktape_Compressor_Write()` in 16 KiB output increments. Produced bytes are sent to the duplex stream's readable side and included in the running CRC-32. If the downstream side pauses, the write returns `ILibTransport_DoneState_INCOMPLETE`; otherwise it returns `ILibTransport_DoneState_COMPLETE`.

Ending a compressor calls `deflate(..., Z_FINISH)` until all final bytes are emitted, sends the readable end notification, releases the zlib state, and removes the native state property from the Duktape object.

## Streaming Decompression

`createDecompressor(options)` creates a duplex stream and initializes zlib with either `inflateInit()` or `inflateInit2()`.

When an options object is supplied, the implementation reads `WBITS`, defaulting to `-15`. Without an options object, it uses `inflateInit()`. The `WBITS` setting controls whether the input is interpreted as raw DEFLATE or as a zlib-wrapped stream.

`ILibDuktape_deCompressor_Write()` passes incoming bytes to `inflate()` and emits decompressed output in 16 KiB increments. The CRC-32 is calculated over decompressed bytes, not over the compressed input. If downstream backpressure occurs while input remains, the unconsumed bytes are copied into the stream's private resume buffer.

When the duplex stream resumes, `ILibDuktape_deCompressor_Resume()` retrieves that saved buffer and continues inflating it. Once the pending input is consumed and output delivery is no longer paused, the resume buffer is deleted and the stream is marked ready.

Ending a decompressor flushes the inflate state with `Z_FINISH`, emits remaining output, sends the readable end notification, releases the zlib state, and removes the native state property.

## Backpressure and Resume Flow

Both streaming directions use the duplex-stream callbacks to avoid losing data when the consumer pauses. Compression can return incomplete status to its upstream writer. Decompression additionally persists unconsumed compressed bytes in a Duktape buffer because `inflate()` may have accepted only part of an input chunk.

```mermaid
flowchart TD
    Input["Input Chunk"] --> Transform["Deflate or Inflate"]
    Transform --> Produced["Produced Output"]
    Produced --> Consumer["Duplex Stream Consumer"]
    Consumer --> Decision{{"Consumer Paused?"}}
    Decision -->|"No"| Ready["Mark Stream Ready"]
    Decision -->|"Yes"| Save["Save Remaining Input"]
    Save --> Resume["Resume Callback"]
    Resume --> Transform
    Ready --> Next["Accept Next Chunk"]
```

The readable side is initially marked paused. Installing a `data` listener invokes `ILibDuktape_CompressedStream_resume_newListener()`, which calls the stream's `resume()` method so output can flow once a consumer is attached.

## One-Shot JavaScript Helpers

`deflate(buffer)` and `inflate(buffer)` provide synchronous convenience behavior over the streaming API:

1. Create a compressor or decompressor with raw-window configuration.
2. Register a data sink that appends each emitted chunk to the stream's `_buf` property.
3. End the stream with the supplied input buffer.
4. Return the accumulated `_buf` buffer.

The helper uses a Duktape buffer-concatenation path, so callers receive one buffer instead of handling multiple `data` events. These helpers are intended for complete buffers rather than long-lived incremental flows.

The source passes an option named `WBIT` in the helper's module expression, while the stream constructors read `WBITS`. The helper still selects raw DEFLATE behavior because the constructor's default for `WBITS` when an options object is present is `-MAX_WBITS` for compression and `-15` for decompression. Code relying on custom window settings should use the stream constructors and the `WBITS` spelling directly.

## Native Buffer Helpers

### `ILibDeflate`

```c
int ILibDeflate(
    char *buffer,
    size_t bufferLen,
    char *compressed,
    size_t *compressedLen,
    uint32_t *crc
);
```

`ILibDeflate()` performs raw DEFLATE using a 15-bit negative window setting. It can be used in sizing mode by passing `compressed == NULL`; in that mode, `compressedLen` is updated with the required output size. If an output buffer is supplied, the initial value of `*compressedLen` is treated as its capacity and the function updates it to the number of bytes produced.

The function returns `0` on success and `1` when the supplied output capacity is insufficient or zlib initialization fails. The optional CRC pointer receives the CRC-32 of the compressed output bytes.

### `ILibInflate`

```c
int ILibInflate(
    char *buffer,
    size_t bufferLen,
    char *decompressed,
    size_t *decompressedLen,
    uint32_t crc
);
```

`ILibInflate()` performs raw INFLATE using a negative maximum window setting. It supports the same sizing pattern: passing `decompressed == NULL` counts the output bytes without copying them. When a destination buffer is supplied, the initial `*decompressedLen` is treated as capacity and the value is replaced with the number of bytes produced.

The return values are:

| Return value | Meaning |
| --- | --- |
| `0` | Successful decompression and, when requested, CRC match |
| `1` | zlib initialization or destination-capacity failure |
| `2` | The supplied nonzero CRC does not match the CRC of decompressed output |

The CRC argument is compared against the CRC of decompressed bytes. Passing zero disables CRC comparison.

## CRC Reporting

Each streaming object exposes a `crc` getter. The getter returns the native stream state's accumulated CRC-32. For a compressor, it covers compressed bytes emitted by the compressor. For a decompressor, it covers decompressed bytes emitted to the readable side. The getter is observational; the streaming implementation does not automatically compare it with an expected value.

## Error and Lifetime Behavior

The implementation reports zlib processing failures through the duplex stream's error return path. During decompression, a non-`Z_OK` and non-`Z_STREAM_END` result causes the readable side to end rather than emitting additional output. During compression, an unsuccessful `deflate()` result returns `ILibTransport_DoneState_ERROR`.

There are two cleanup paths:

- **Explicit end:** the end callback flushes output, sends the stream end notification, calls `deflateEnd()` or `inflateEnd()`, and removes the native state property.
- **Garbage collection:** the Duktape finalizer calls the corresponding zlib end function when native state is still attached.

Consumers should end streams after all input has been written. This is especially important for compressors because final DEFLATE bytes may be produced only during the finishing phase.

## Dependencies and Integration Points

The module is assembled from the following code families:

- **Duktape:** supplies `duk_context`, JavaScript object creation, heap references, buffers, methods, getters, and finalizers.
- **zlib:** supplies `z_stream`, `deflateInit*`, `deflate`, `deflateEnd`, `inflateInit*`, `inflate`, `inflateEnd`, and `crc32`.
- **Duktape helpers:** provide buffer properties, module registration, error creation, instance methods, event getters, and finalizers.
- **Duplex, readable, and writable stream layers:** provide stream initialization, input callbacks, output delivery, pause/resume state, and end signaling.
- **Event emitter support:** detects a new `data` listener and starts output delivery.
- **Microstack memory utilities:** provide memory sizing, scratch-buffer support, and canary checks used by stream state handling.

```mermaid
flowchart TD
    Runtime["Duktape Runtime"] --> Compressed["Microscript Compressedstream"]
    Compressed --> DuktapeHelpers["Duktape Helpers"]
    Compressed --> Duplex["Duplex Stream Layer"]
    Compressed --> Events["Event Emitter Layer"]
    Compressed --> ZlibLib["zlib"]
    Compressed --> Memory["Microstack Memory Utilities"]
    Duplex --> Readable["Readable Stream Behavior"]
    Duplex --> Writable["Writable Stream Behavior"]
```

## Operational Guidance

- Use the streaming constructors for large payloads, network data, or pipelines where backpressure matters.
- Attach a `data` listener before expecting readable output; the module starts the readable side when that listener is registered.
- Use `WBITS` consistently when configuring stream constructors.
- End both compressors and decompressors so zlib can flush pending data and release state.
- Treat `crc` as a checksum of emitted bytes in the direction being processed, not as an automatic integrity check.
- For native helpers, initialize the length argument with the destination capacity when providing a destination buffer.
- Use a sizing call before allocation when the output capacity is not known.

## Limitations and Maintenance Notes

- The stream state type is named `ILibDuktape_CompressorStream` for both directions; the decompressor uses the same structure with inflate callbacks.
- The implementation uses fixed 16 KiB stack buffers for transform output. It loops until zlib no longer fills the output buffer, which keeps individual writes bounded while allowing larger inputs.
- Raw DEFLATE is the default for constructor calls that provide an options object and for the one-shot helpers. Callers exchanging data with systems that expect zlib or gzip wrappers must select compatible zlib window settings and framing.
- The one-shot helpers accumulate output in a Duktape buffer and therefore are less suitable for unbounded input than the streaming API.
