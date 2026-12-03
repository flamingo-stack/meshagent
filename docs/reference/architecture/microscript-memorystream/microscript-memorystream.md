# Microscript Memorystream

The Microscript Memorystream module provides an in-memory byte accumulator for the Duktape-based Microscript runtime. It exposes a `MemoryStream` constructor that behaves as a duplex stream, collects bytes written to it, and makes the accumulated bytes available through a `buffer` property.

The implementation is centered in `microscript/ILibDuktape_MemoryStream.c`. It combines a Duktape object, a dynamically resized native buffer, and an `ILibDuktape_DuplexStream` instance. The module is registered under the name `MemoryStream`, so Microscript code can load it with `require('MemoryStream')`.

## Purpose And Scope

Microscript Memorystream is useful when a script needs stream-compatible output but the final result must be retained as one contiguous byte buffer. Typical uses include assembling encoded data, collecting a response body, or building a binary payload before passing it to another API.

The module is deliberately narrow:

- It stores bytes in memory rather than writing to a file or socket.
- It accepts stream writes through the duplex-stream integration.
- It exposes the bytes written so far through `buffer`.
- It provides big-endian integer helpers for 8-bit, 16-bit, and 32-bit values.
- It grows its backing allocation when the current capacity is insufficient.

There is no evidence in the implementation that the module performs persistence, compression, encryption, or network transport. Those concerns remain with the stream or protocol modules that consume the resulting buffer.

## Architecture Overview

The public Duktape object is the boundary between Microscript and the native implementation. Its private properties retain the native state and the dynamic Duktape buffer. The duplex-stream object forwards write and end events into the memory accumulator.

```mermaid
flowchart TD
    Script["Microscript Code"] -->|"require('MemoryStream')"| Loader["Duktape Module Search"]
    Loader -->|"constructor"| Object["MemoryStream Object"]
    Object -->|"stream methods"| Duplex["ILibDuktape_DuplexStream"]
    Duplex -->|"OnWrite"| Accumulator["Memory Accumulator"]
    Accumulator -->|"resize and copy"| DynamicBuffer["Duktape Dynamic Buffer"]
    Object -->|"buffer getter"| Result["Node.js-Compatible Buffer View"]
```

### Native State

`ILibDuktape_MemoryStream` holds the state associated with one JavaScript-visible stream:

| Field | Role |
| --- | --- |
| `ctx` | Duktape context used to access the object and its dynamic buffer. |
| `initial` | Size-related state reserved by the structure. The constructor uses the requested initial size directly when allocating the buffer. |
| `s` | Pointer to the initialized `ILibDuktape_DuplexStream`. |
| `buffer` | Pointer to the current writable region of the dynamic buffer. |
| `bufferLen` | Number of meaningful bytes currently accumulated. |

The Duktape object stores the native state under the private property identified by `ILibDuktape_MemoryStream_Internal`. The allocated dynamic buffer is stored separately under `ILibDuktape_MemoryStream_MemoryBuffer`. These names begin with a non-printable marker, keeping implementation details out of the normal public property namespace.

## Module Registration And Construction

`ILibDuktape_MemoryStream_Init()` registers a module-search handler for `MemoryStream`. When the runtime resolves that module, the handler pushes `ILibDuktape_MemoryStream_new` as the constructor function.

The constructor performs the following work:

1. Reads an optional integer argument as the initial allocation size, defaulting to 4096 bytes when no argument is supplied.
2. Creates the public Duktape object and identifies it as `memoryStream`.
3. Allocates native state and a dynamic backing buffer.
4. Initializes the duplex stream with the memory stream write and end callbacks.
5. Adds the `buffer` getter.
6. Adds `writeUInt8`, `writeUInt16BE`, and `writeUInt32BE` instance methods.

```mermaid
sequenceDiagram
    participant Script as Microscript
    participant Search as Module Search
    participant Constructor as MemoryStream Constructor
    participant Duplex as Duplex Stream
    participant Buffer as Dynamic Buffer
    Script->>Search: require('MemoryStream')
    Search->>Constructor: push constructor
    Script->>Constructor: new MemoryStream(initialSize)
    Constructor->>Buffer: allocate initial capacity
    Constructor->>Duplex: initialize write and end callbacks
    Constructor-->>Script: return stream object
```

The constructor accepts a caller-supplied initial size, but the implementation does not validate that value against a positive minimum before passing it to the dynamic-buffer allocator. Callers should therefore use a non-negative, reasonable allocation size and allow the default when no special capacity is needed.

## Write Path And Buffer Growth

The duplex stream invokes `ILibDuktape_MemoryStream_OnWrite()` for each incoming chunk. The callback checks the remaining capacity before copying:

- If the current free space can hold the complete chunk, the bytes are copied directly.
- If the chunk is larger than the current allocation, the allocation is resized to the current capacity plus the chunk length.
- Otherwise, the allocation is doubled.
- The chunk is copied at the current `bufferLen` offset.
- `bufferLen` is advanced by the number of copied bytes.
- The callback reports `ILibTransport_DoneState_COMPLETE`.

This preserves write order and ensures that the exposed buffer contains only the meaningful prefix of the allocation, not unused capacity.

```mermaid
flowchart TD
    Start["Incoming Write Chunk"] --> Capacity{"Enough Capacity?"}
    Capacity -->|"Yes"| Copy["Copy at bufferLen"]
    Capacity -->|"No"| ChunkSize{"Chunk Exceeds Current Capacity?"}
    ChunkSize -->|"Yes"| GrowChunk["Resize to Capacity Plus Chunk"]
    ChunkSize -->|"No"| GrowDouble["Resize to Twice Capacity"]
    GrowChunk --> Copy
    GrowDouble --> Copy
    Copy --> Advance["Increase bufferLen"]
    Advance --> Complete["Return COMPLETE"]
```

The write callback uses the Duktape-managed buffer property while resizing. This is important because resizing can change the native pointer stored in `ms->buffer`; the callback refreshes that pointer from `Duktape_DynamicBuffer_Resize()` before copying the new data.

## Reading The Accumulated Buffer

The `buffer` property is implemented by `ILibDuktape_MemoryStream_buffer()`. When the property is read, the getter:

1. Retrieves the current object.
2. Locates its native `ILibDuktape_MemoryStream` state.
3. Retrieves the backing Duktape buffer.
4. Creates a buffer object beginning after the internal allocation header.
5. Limits the returned view to `bufferLen` bytes.

Consequently, consumers see the accumulated data, not the buffer's unused capacity. Reading the property does not reset the stream or remove data.

```mermaid
flowchart LR
    Read["Read stream.buffer"] --> Getter["buffer Getter"]
    Getter --> State["Native Stream State"]
    State --> Storage["Backing Dynamic Buffer"]
    State --> Length["bufferLen"]
    Storage --> View["Buffer View"]
    Length --> View
    View --> Caller["Accumulated Bytes"]
```

The returned object is created with `DUK_BUFOBJ_NODEJS_BUFFER`, which gives Microscript code a Node.js-compatible buffer representation within the Duktape integration.

## End Handling

`ILibDuktape_MemoryStream_OnEnd()` delegates to `ILibDuktape_DuplexStream_WriteEnd(ms->s)`. This preserves the duplex stream's end semantics and signals completion through the stream abstraction rather than directly manipulating the public Duktape object.

The end callback does not clear `buffer` or release the accumulated bytes. Consumers that need a final result should read `stream.buffer` after the producing stream has ended.

```mermaid
sequenceDiagram
    participant Producer as Producer Stream
    participant Duplex as Duplex Stream
    participant Memory as MemoryStream
    Producer->>Duplex: write bytes
    Duplex->>Memory: OnWrite(chunk)
    Memory-->>Duplex: COMPLETE
    Producer->>Duplex: end
    Duplex->>Memory: OnEnd()
    Memory->>Duplex: WriteEnd()
    Duplex-->>Producer: end propagated
    Producer->>Memory: read buffer
```

## Big-Endian Integer Helpers

The constructor installs three methods through `ILibDuktape_CreateInstanceMethodWithIntProperty()`:

| Method | Encoded width | Encoding |
| --- | ---: | --- |
| `writeUInt8(value)` | 1 byte | Direct byte assignment. |
| `writeUInt16BE(value)` | 2 bytes | Host-to-network conversion with `htons`. |
| `writeUInt32BE(value)` | 4 bytes | Host-to-network conversion with `htonl`. |

All three methods share `ILibDuktape_MemoryStream_writeBE()`. The method reads the width from its hidden `size` property, converts the integer into a temporary stack buffer, creates an external Duktape buffer over that temporary data, and invokes the instance's normal `write` method. This funnels integer output through the same duplex write path as ordinary byte chunks.

```mermaid
flowchart TD
    Integer["writeUInt16BE or writeUInt32BE"] --> Width["Read Hidden Size"]
    Width --> Convert["Convert to Network Byte Order"]
    Convert --> External["Create Temporary External Buffer"]
    External --> Write["Invoke Instance write"]
    Write --> Accumulate["Normal Memory Accumulation"]
```

If the hidden size is not 1, 2, or 4, the helper returns an error through `ILibDuktape_Error()`. The installed public methods use only supported widths.

## Component Relationships

The module has a small dependency surface:

- **Duktape** supplies the JavaScript context, object properties, buffer objects, external buffers, and native function bindings.
- **Duktape Helpers** supply buffer allocation, dynamic-buffer resizing, property access, instance-method creation, object identification, and error handling.
- **Duktape DuplexStream** supplies the stream-facing write and end lifecycle.
- **ILibParsers memory utilities** supply the allocation-size query used to determine remaining capacity.
- **Microscript module search** supplies registration under the `MemoryStream` module name.

```mermaid
flowchart LR
    MemoryStream["Microscript Memorystream"] --> Duktape["Duktape Runtime"]
    MemoryStream --> Helpers["Duktape Helpers"]
    MemoryStream --> Duplex["Duktape DuplexStream"]
    MemoryStream --> Parsers["ILibParsers Memory Utilities"]
    MemoryStream --> Search["Duktape Module Search"]
```

The related stream components in the module tree provide the broader stream model. Microscript Memorystream specifically uses the duplex-stream abstraction; it does not duplicate readable or writable stream state management in its own native structure.

## Lifecycle And Ownership

A stream instance owns its native state through a Duktape-managed buffer attached to the public object. The native state retains the Duktape context and the current buffer pointer. As writes cause the dynamic buffer to grow, the pointer is updated to the new allocation returned by the resize helper.

The implementation does not expose a manual free function. Cleanup is therefore expected to follow the lifetime rules of the Duktape object and its managed buffer. Code using the module should avoid retaining native pointers outside the stream object's lifecycle.

## Operational Considerations

### Memory Use

The complete payload remains resident in memory, and capacity can exceed the meaningful data length because growth is geometric in the common case. Choose an initial size near the expected payload when the approximate size is known, but avoid unnecessarily large allocations.

### Ordering

Writes are appended in callback order. The module does not sort, deduplicate, or transform ordinary byte chunks.

### Binary Data

The accumulator is byte-oriented. Text encoding is not performed by this module; callers must encode text before writing it if a particular character encoding is required.

### Integer Range

The helper methods accept a Duktape integer and place its low-width representation into the selected output width. Callers should provide values appropriate for the requested unsigned width and should not rely on the helper to perform application-level range validation.

### Error Handling

The only explicit error path in the shown implementation is an unsupported internal width in `ILibDuktape_MemoryStream_writeBE()`. Stream and Duktape errors may also be reported by the underlying duplex-stream and helper layers.

## Usage Pattern

The implementation's documented public contract is equivalent to the following usage pattern:

```javascript
const MemoryStream = require('MemoryStream');
const stream = new MemoryStream();

stream.writeUInt16BE(0x1234);
stream.writeUInt8(0x56);

const bytes = stream.buffer;
```

The example illustrates construction, binary writes, and retrieval of the accumulated buffer. The exact availability of additional inherited stream methods is provided by `ILibDuktape_DuplexStream` and its writable-stream integration.

## Source Components

The module's core definitions are:

- `meshagent.microscript.ILibDuktape_MemoryStream::ILibDuktape_MemoryStream`, the native per-instance state structure.
- `meshagent.microscript.ILibDuktape_MemoryStream::ILibDuktape_DuplexStream`, the stream integration structure used by the memory stream implementation.

The implementation file is `microscript/ILibDuktape_MemoryStream.c`. The module tree identifies related Microscript stream modules, including the duplex, readable, writable, compressed, encryption, and HTTP stream implementations, but this document only describes behavior verified in the supplied MemoryStream source.
