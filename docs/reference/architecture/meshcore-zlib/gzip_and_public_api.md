# Gzip And Public Api

The Gzip And Public Api module defines the public C interface and internal state model for the MeshAgent zlib integration. It covers stream-oriented deflate and inflate operations, gzip file access, checksum helpers, memory allocation hooks, stream metadata, and compatibility entry points.

The module is implemented by `meshcore/zlib/zlib.h` and `meshcore/zlib/gzguts.h`. The public declarations use zlib version 1.2.11 conventions. The internal declarations support the `gz*` file APIs by combining file descriptors, buffers, mode state, error state, and an embedded `z_stream`.

## Module Position

Gzip And Public Api is one of the public-facing parts of the `meshcore-zlib` module. It sits above the compression and decompression pipelines and provides the contracts that callers use to drive them. The pipeline modules contain the algorithm-specific state, while this module defines how applications configure streams, supply buffers, consume output, and work with gzip files.

- [Compression Pipeline](../compression_pipeline.md) contains the deflate-side state used by compression operations.
- [Decompression Pipeline](../decompression_pipeline.md) contains the inflate-side state used by decompression operations.

## Responsibilities

The module has five primary responsibilities:

1. Define `z_stream` and `gz_header`, the central data contracts for streaming and gzip metadata.
2. Expose basic and advanced deflate and inflate entry points.
3. Expose buffer-oriented convenience functions such as `compress()`, `uncompress()`, and their variants.
4. Expose stdio-like gzip file operations through the opaque `gzFile` handle.
5. Define the internal `gz_state` required to implement buffered gzip reads, writes, seeking, errors, and transparent input handling.

## Architecture Overview

```mermaid
flowchart TD
    Caller["MeshAgent Caller"] --> Public["zlib.h Public API"]
    Public --> Stream["z_stream Contract"]
    Public --> Gzip["gzFile Gzip API"]
    Stream --> Deflate["Compression Pipeline"]
    Stream --> Inflate["Decompression Pipeline"]
    Gzip --> State["gz_state Internal State"]
    State --> Deflate
    State --> Inflate
    State --> Files["File Descriptor and Buffers"]
    State --> Checks["Checksum and Error Reporting"]
```

The public header deliberately separates the application-visible stream contract from the implementation state. `z_stream.state` points to an opaque `internal_state`; callers update input and output cursors but should not modify implementation-owned fields.

## Core Data Structures

### `z_stream` And `z_stream_s`

`z_stream` is the state object passed to deflate and inflate functions. Its fields fall into four groups:

| Group | Fields | Purpose |
| --- | --- | --- |
| Input | `next_in`, `avail_in`, `total_in` | Identify available input and record bytes consumed. |
| Output | `next_out`, `avail_out`, `total_out` | Identify writable output and record bytes produced. |
| Diagnostics | `msg`, `data_type`, `adler` | Report the last message, data classification or decode state, and the running checksum. |
| Ownership | `state`, `zalloc`, `zfree`, `opaque` | Hold opaque implementation state and custom allocation callbacks. |

The caller initializes the allocation callbacks and input fields before initialization. If `zalloc` and `zfree` are null, the library installs its default allocation functions. During processing, callers must refresh `next_in` and `avail_in` when input is consumed and `next_out` and `avail_out` when output is consumed.

`total_in` and `total_out` support progress reporting. `adler` contains Adler-32 for zlib-wrapped streams and CRC-32 for gzip streams.

### `gz_header` And `gz_header_s`

`gz_header` carries RFC 1952 metadata for gzip streams:

- `text` identifies whether the payload is believed to be text.
- `time` stores the modification time.
- `xflags` and `os` describe gzip header attributes.
- `extra` and `extra_len` represent the optional extra field.
- `name` and `comment` represent optional zero-terminated metadata.
- `hcrc` indicates whether a header CRC is present or requested.
- `done` records whether header reading has completed.

`deflateSetHeader()` uses this structure when writing gzip data. `inflateGetHeader()` fills it while reading. Header storage is optional; gzip headers are validated even when the caller does not request that metadata.

### `gzFile_s` And `gzFile`

The public `gzFile` type is a pointer to a semi-opaque `gzFile_s`. The exposed fields exist primarily for the `gzgetc()` fast-path macro:

- `have` is the number of buffered bytes available.
- `next` points to the next buffered byte.
- `pos` is the current uncompressed position.

Applications should treat these fields as implementation details and use the `gz*` functions instead of modifying them.

### `gz_state`

`gz_state` is the internal state used by gzip file operations. It embeds the exposed `gzFile_s` view and an in-place `z_stream`, then adds:

- File lifecycle: `mode`, `fd`, and `path`.
- Buffering: `size`, `want`, `in`, and `out`.
- Read mode: `direct`, `how`, `start`, `eof`, and `past`.
- Write mode: `level` and `strategy`.
- Seeking: `skip` and `seek`.
- Errors: `err` and `msg`.

The `how` field selects one of three read behaviors: inspect for a gzip header, copy input transparently, or decompress a gzip stream. This enables `gzopen()` and `gzread()` to read ordinary files directly when they do not contain a gzip stream.

## Public API Surface

### Stream Initialization And Lifecycle

The basic lifecycle is initialize, process, and end:

- `deflateInit()` and `inflateInit()` initialize compression and decompression with defaults.
- `deflateInit2()` and `inflateInit2()` add control over window size, wrapper format, memory level, and strategy.
- `deflateEnd()` and `inflateEnd()` release dynamically allocated stream state.
- `deflateReset()`, `inflateReset()`, and `inflateReset2()` reuse stream objects without always reallocating their internal state.
- `deflateCopy()` and `inflateCopy()` duplicate a complete processing state for alternative compression attempts or decompression checkpoints.

Initialization performs version and structure-size compatibility checks through the suffixed implementation functions such as `deflateInit_()` and `inflateInit_()`.

### Compression And Decompression

`deflate()` consumes input from `next_in` and writes compressed bytes to `next_out`. `inflate()` performs the inverse operation. Both functions may make partial progress because either the input buffer can be exhausted or the output buffer can become full.

The flush values define processing boundaries:

- `Z_NO_FLUSH` allows normal buffering for efficiency.
- `Z_SYNC_FLUSH` makes all currently available data visible to a decoder.
- `Z_PARTIAL_FLUSH`, `Z_FULL_FLUSH`, and `Z_BLOCK` provide progressively more specialized block control.
- `Z_FINISH` completes a stream and eventually returns `Z_STREAM_END`.
- `Z_TREES` gives inflate callers visibility into deflate block headers.

A caller must continue calling the operation when it returns `Z_OK` with no output space or when `Z_FINISH` has not yet produced `Z_STREAM_END`. `Z_BUF_ERROR` is a recoverable indication that more input or output space is needed, not necessarily a fatal error.

### Wrapper And Window Selection

The `windowBits` argument to the advanced initialization functions selects both history-window size and wrapper behavior:

- Positive values from 8 through 15 select a zlib-wrapped stream.
- Negative values select raw deflate with no wrapper or automatic check value.
- Adding 16 selects gzip encoding or decoding.
- Adding 32 for inflate enables automatic zlib-or-gzip detection.

The compressor and decompressor must use compatible window sizes. Raw streams do not carry their window size, so the caller must coordinate that configuration outside the stream.

### Dictionaries And Advanced Control

The API supports specialized use cases through:

- `deflateSetDictionary()` and `inflateSetDictionary()` for shared preset dictionaries.
- `deflateGetDictionary()` and `inflateGetDictionary()` for retrieving sliding-window contents.
- `deflateParams()` for changing compression level or strategy between blocks.
- `deflateTune()` for expert-level deflate tuning.
- `deflateBound()` for sizing a one-shot compression destination.
- `deflatePending()` for inspecting buffered compressed output.
- `deflatePrime()` and `inflatePrime()` for bit-level stream composition.
- `inflateSync()` for searching for a possible full-flush recovery point after invalid input.
- `inflateMark()` for inspecting an inflate position useful to random-access implementations.
- `inflateBack()` with `inflateBackInit()` and `inflateBackEnd()` for callback-driven raw inflation.

These functions expose algorithm details and should be used only when the caller controls stream framing and recovery behavior.

### Buffer Convenience Functions

The convenience layer wraps the stream API with default allocation and configuration:

- `compress()` uses the default compression level.
- `compress2()` accepts an explicit compression level.
- `compressBound()` returns an upper bound for a destination buffer.
- `uncompress()` decompresses into a caller-provided destination.
- `uncompress2()` also reports the number of source bytes consumed.

These functions require the caller to provide adequate destination capacity. A decompressor generally needs an externally known uncompressed size or a sufficiently large destination buffer.

### Gzip File Operations

The `gz*` API presents gzip files through a stdio-like interface:

- `gzopen()` opens a path, while `gzdopen()` attaches a gzip handle to an existing file descriptor.
- `gzbuffer()` changes the internal buffer size before the first read or write.
- `gzsetparams()` changes write compression parameters after flushing prior data.
- `gzread()`, `gzfread()`, `gzgets()`, `gzgetc()`, and `gzungetc()` read uncompressed data.
- `gzwrite()`, `gzfwrite()`, `gzprintf()`, `gzputs()`, and `gzputc()` write uncompressed data that is compressed internally.
- `gzflush()` flushes pending output and can finish one gzip member.
- `gzseek()`, `gzrewind()`, `gztell()`, and `gzoffset()` provide logical and physical positioning.
- `gzeof()`, `gzdirect()`, `gzerror()`, and `gzclearerr()` expose status and recovery information.
- `gzclose()`, `gzclose_r()`, and `gzclose_w()` finish and release the handle.

A gzip file may contain concatenated gzip streams. The `gz*` read layer can continue across such streams, while the lower-level `inflate()` API stops at the end of one stream and requires an explicit reset for another.

## Data Flow

```mermaid
flowchart LR
    Input["Application Input"] --> InBuffer["next_in and avail_in"]
    InBuffer --> DeflateCall["deflate()"]
    DeflateCall --> OutBuffer["next_out and avail_out"]
    OutBuffer --> Compressed["zlib, gzip, or raw deflate bytes"]
    Compressed --> DecodeInput["inflate() Input"]
    DecodeInput --> InflateCall["inflate()"]
    InflateCall --> Plain["Uncompressed Output"]
    DeflateCall --> Checksum["Adler-32 or CRC-32"]
    InflateCall --> Checksum
```

For file access, `gz_state` adds buffering and file-descriptor management around the same stream operations. Reading first detects whether the source is gzip data; it then either copies bytes directly or routes them through inflate. Writing routes application bytes through deflate unless transparent writing was explicitly requested.

## Compression Process

```mermaid
sequenceDiagram
    participant App as Application
    participant Api as Gzip And Public Api
    participant Pipe as Compression Pipeline
    App->>Api: Initialize z_stream and allocation hooks
    Api->>Pipe: Create deflate state
    App->>Api: Provide input and output buffers
    Api->>Pipe: deflate with flush mode
    Pipe-->>Api: Update cursors, totals, checksum, and status
    Api-->>App: Consume produced compressed bytes
    App->>Api: Repeat until input is consumed
    App->>Api: Request Z_FINISH
    Api->>Pipe: Complete final block and trailer
    Pipe-->>App: Return Z_STREAM_END
    App->>Api: Call deflateEnd
```

The application owns the buffers and decides when to consume output. The compressor owns the opaque algorithm state and determines how much input can be processed on each call.

## Gzip Read Process

```mermaid
flowchart TD
    Open["gzopen or gzdopen"] --> Detect["Inspect input header"]
    Detect -->|"gzip magic found"| InflateMode["GZIP mode"]
    Detect -->|"no gzip header"| CopyMode["Transparent copy mode"]
    InflateMode --> Read["gzread or gzfread"]
    CopyMode --> Read
    Read --> More{{"More data requested?"}}
    More -->|"yes"| Read
    More -->|"no"| Status["EOF or error status"]
    Status --> Close["gzclose_r or gzclose"]
```

The internal `LOOK`, `COPY`, and `GZIP` constants represent the detection, transparent-copy, and decompression phases. The read buffer is separate from the public `gzFile_s` view, allowing the implementation to provide fast single-byte access while retaining full stream management internally.

## Error And Status Model

The return constants distinguish normal progress from failure:

- `Z_OK` indicates progress or successful setup.
- `Z_STREAM_END` indicates that a complete stream has finished.
- `Z_NEED_DICT` requests the preset dictionary identified by the checksum in `z_stream.adler`.
- `Z_DATA_ERROR` indicates malformed or checksum-invalid compressed data.
- `Z_STREAM_ERROR` indicates invalid parameters or inconsistent stream state.
- `Z_MEM_ERROR` indicates allocation failure.
- `Z_BUF_ERROR` indicates that no progress was possible with the supplied buffers or that more data is required.
- `Z_ERRNO` reports an underlying file-system error for gzip file operations.
- `Z_VERSION_ERROR` indicates an incompatible header and library version.

For gzip handles, `gzerror()` returns the zlib or file-system error and supplies a message. `gzclose()` can report a delayed `Z_BUF_ERROR` when the final read ended in the middle of a gzip stream. Callers should distinguish end of file from an actual error using `gzeof()` and `gzerror()` rather than relying only on a zero-byte read.

## Memory And Threading Considerations

The stream API supports caller-provided `zalloc`, `zfree`, and `opaque` values. The opaque value is passed back to allocation callbacks without interpretation. If a multi-threaded application supplies custom callbacks, those callbacks must be thread-safe.

The gzip file layer uses the library allocation functions defined through its internal support header. Its default buffer size is `GZBUFSIZE`, or 8,192 bytes. `gzbuffer()` may increase this size before the first I/O operation; the implementation allocates additional working space around the requested buffer size.

The module does not install signal handlers, and the public contract expects decoders to report malformed input through return codes rather than crashing. Callers should still validate lengths, destination capacity, file descriptors, and object lifetime.

## Compatibility And Platform Support

The headers include compatibility paths for large-file offsets, Windows and Cygwin builds, wide-character paths, platform-specific file-descriptor functions, and optional symbol prefixes. The `gzopen64()`, `gzseek64()`, `gztell64()`, and `gzoffset64()` forms are available when the corresponding large-file configuration is enabled.

`zlibCompileFlags()` reports compile-time choices such as pointer and integer sizes, optional gzip support, table-building behavior, and the formatting implementation used by `gzprintf()`. This is useful when an application needs to verify binary or feature compatibility at runtime.

## Integration Guidance

1. Choose the narrowest API that matches the use case. Use `compress()` or `uncompress()` for bounded buffers and the stream API for incremental data.
2. Initialize all caller-owned stream fields required by the selected initializer, especially allocation callbacks and input pointers.
3. Treat `next_*`, `avail_*`, and `total_*` as a producer-consumer contract. Move or consume output before calling again when `avail_out` reaches zero.
4. Select wrapper mode deliberately. Do not pass raw deflate to an API expecting a zlib or gzip wrapper.
5. Call the matching end function exactly once for every successful initialization.
6. Use `gzclose_r()` or `gzclose_w()` when static-link size matters and the operation is known to be read-only or write-only.
7. Use `gzerror()` when a convenience API returns zero, a negative value, or an ambiguous end-of-file result.
8. Configure `gzbuffer()` before the first operation on a `gzFile` handle.

## Component Inventory

| Component | Role |
| --- | --- |
| `z_stream` / `z_stream_s` | Public state for incremental compression and decompression. |
| `internal_state` | Opaque implementation state referenced by `z_stream`. |
| `gz_header` / `gz_header_s` | Gzip header metadata exchanged with advanced APIs. |
| `gzFile_s` in `zlib.h` | Small exposed view used by the `gzgetc()` fast path. |
| `gzFile_s` in `gzguts.h` | Internal aggregate containing exposed fields and gzip state. |
| `gz_state` | Internal gzip file lifecycle, buffering, stream, positioning, and error state. |

The two `gzFile_s` declarations serve different purposes: the public header exposes only the fields needed by the macro interface, while the internal header embeds that view inside the complete gzip implementation state.

## Limitations And Boundaries

- This module defines the API and state contracts; compression algorithms and inflate/deflate tables belong to the neighboring pipeline modules.
- `gzFile` is not a general read-write stream. The documented mode rejects simultaneous reading and writing through `+`.
- `inflate()` does not automatically continue into concatenated gzip members; the higher-level `gzread()` layer handles concatenated gzip streams.
- Seeking while reading may be emulated and can be slow. Seeking while writing is forward-only.
- `gzprintf()` has a bounded output length based on the configured gzip buffer and depends on the platform's secure formatting support.
- Internal structures, undocumented functions, and exposed `gzFile_s` fields should not be treated as stable extension points.
