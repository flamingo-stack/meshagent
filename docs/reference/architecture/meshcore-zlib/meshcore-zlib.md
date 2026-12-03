# Meshcore Zlib

Meshcore Zlib is the embedded zlib 1.2.11 compression subsystem used by MeshAgent. It provides streaming DEFLATE compression and inflation, zlib and raw-Deflate framing, optional gzip framing, checksum validation, dictionary support, and gzip-file convenience operations.

The module is implemented in C and is organized around a public stream interface in `zlib.h` and internal state machines that are not intended for application use. The supplied sources identify the implementation as zlib 1.2.11, released January 15, 2017.

## Purpose and Scope

Meshcore Zlib handles byte-oriented compression and decompression while allowing callers to process data incrementally. Its principal responsibilities are:

- Compress input through a sliding-window LZ77 matcher and DEFLATE block encoder.
- Build static or dynamic Huffman trees for compressed blocks.
- Decompress stored, fixed-Huffman, and dynamic-Huffman DEFLATE blocks.
- Maintain checksums using Adler-32 for zlib streams and CRC-32 for gzip streams.
- Support raw DEFLATE streams when an enclosing protocol supplies its own framing and integrity checks.
- Expose gzip-style file operations through the `gz*` interface when the build is not configured with `Z_SOLO`.
- Provide stream lifecycle, reset, copy, dictionary, flush, recovery, and introspection operations.

The structures declared in `deflate.h`, `inflate.h`, `inftrees.h`, and `gzguts.h` are implementation details. Consumers should use the declarations and functions exposed by `zlib.h` rather than depending on internal layout.

## Architecture Overview

The module has two symmetric streaming paths. Compression stores input in a sliding history window, records literals and matches, and converts those records into DEFLATE blocks. Decompression parses the wrapper and block headers, reconstructs Huffman tables when required, and copies literals or back-references into the caller's output buffer and the history window.

```mermaid
flowchart LR
    Input["Input bytes"] --> StreamIn["z_stream"]
    StreamIn --> Deflate["DEFLATE compressor"]
    Deflate --> Trees["Huffman tree selection"]
    Trees --> WrappedOut["zlib, gzip, or raw output"]
    WrappedOut --> StreamOut["Compressed bytes"]
    StreamOut --> Inflate["DEFLATE decompressor"]
    Inflate --> Tables["Fixed or dynamic decode tables"]
    Tables --> Output["Uncompressed bytes"]
    Output --> Checks["Adler-32 or CRC-32 validation"]
```

### Major Internal Layers

| Layer | Source area | Responsibility |
|---|---|---|
| Public stream interface | `zlib.h` | Defines `z_stream`, wrapper options, return codes, lifecycle functions, utility functions, and gzip-file APIs. |
| Compression state | `deflate.h`, `deflate.c` | Maintains the LZ77 window, hash chains, pending output, match search configuration, and stream status. |
| Compression trees | `trees.c` | Builds canonical Huffman trees, estimates block sizes, and emits stored, static, or dynamic blocks. |
| Decompression state | `inflate.h`, `inflate.c` | Implements wrapper detection, block parsing, checksum handling, dictionary handling, and the inflate state machine. |
| Fast decoding | `inffast.c`, `inftrees.h` | Uses table-driven literal, length, and distance decoding for buffers with sufficient input and output space. |
| Gzip support | `gzguts.h` and the gzip declarations in `zlib.h` | Holds file descriptors, buffers, gzip modes, headers, errors, and an embedded `z_stream`. |
| Portability utilities | `zutil.c` | Supplies version and compile-flag reporting, error text, memory functions, and platform-specific allocation behavior. |

## Compression Flow

A compressor is initialized with `deflateInit()` or `deflateInit2()`, which allocates and initializes `deflate_state`. The state contains a two-window sliding buffer, hash-chain indexes, literal and distance buffers, pending output, and the parameters that control match searching.

```mermaid
flowchart TD
    Start["Initialize deflate stream"] --> Window["Fill sliding window"]
    Window --> Strategy{"Compression strategy?"}
    Strategy -->|"Stored"| Stored["Emit stored block"]
    Strategy -->|"Huffman only"| Huff["Emit literal Huffman block"]
    Strategy -->|"Run length"| Rle["Find distance-one runs"]
    Strategy -->|"Default or fixed"| Match["Find LZ77 matches"]
    Match --> Tally["Tally literals and matches"]
    Huff --> Tally
    Rle --> Tally
    Stored --> Flush["Flush pending output"]
    Tally --> Trees["Build block trees"]
    Trees --> Choice{"Best block encoding?"}
    Choice -->|"Stored"| StoredBlock["Write stored block"]
    Choice -->|"Static"| StaticBlock["Write static Huffman block"]
    Choice -->|"Dynamic"| DynamicBlock["Write dynamic Huffman block"]
    StoredBlock --> Flush
    StaticBlock --> Flush
    DynamicBlock --> Flush
    Flush --> More{"More input or finish?"}
    More -->|"More input"| Window
    More -->|"Finish"| Trailer["Write wrapper trailer"]
    More -->|"Flush boundary"| Flush
    Trailer --> End["Return stream end"]
```

Compression levels select entries from `configuration_table`. Level zero stores input, levels one through three use fast matching, and levels four through nine use lazy match evaluation with progressively larger search limits. Strategies can instead force Huffman-only or run-length behavior, or prefer fixed trees.

The compressor tracks wrapper mode through `deflate_state.wrap`: raw output has no wrapper, normal output uses a zlib header and Adler-32 trailer, and gzip output uses a gzip header and CRC-32 and input-length trailer. `deflateBound()` accounts for the selected wrapper when calculating a conservative output size.

For detailed component responsibilities, see [Compression Pipeline](compression_pipeline.md).

## Decompression Flow

The decompressor uses `inflate_state`, a persistent state machine that can stop safely when input or output is exhausted. It delays allocation of the sliding window until the stream needs history beyond the current output buffer.

```mermaid
flowchart TD
    Init["Initialize inflate stream"] --> Header["Read zlib, gzip, or raw header"]
    Header --> Dict{"Preset dictionary required?"}
    Dict -->|"Yes"| Need["Return dictionary request"]
    Dict -->|"No"| Block["Read DEFLATE block header"]
    Need --> SetDict["Install matching dictionary"]
    SetDict --> Block
    Block --> Type{"Block type?"}
    Type -->|"Stored"| Copy["Copy stored bytes"]
    Type -->|"Fixed"| Fixed["Use fixed decode tables"]
    Type -->|"Dynamic"| Dynamic["Build decode tables"]
    Fixed --> Decode["Decode literals and matches"]
    Dynamic --> Decode
    Copy --> Next["Advance to next block"]
    Decode --> Next
    Next --> Last{"Last block?"}
    Last -->|"No"| Block
    Last -->|"Yes"| Trailer["Check checksum and length"]
    Trailer --> Result["Return stream end or data error"]
```

`inflate()` recognizes stored, fixed-code, and dynamic-code blocks. Dynamic blocks encode the code-length alphabet first; `inflate_table()` converts the transmitted lengths into compact `code` entries used by both the general decoder and `inflate_fast()`. The fast path is selected when at least six input bytes and 258 output bytes are available, avoiding repeated boundary checks for the common case.

The decoder validates zlib headers, gzip headers, optional gzip header CRCs, the final data checksum, and the gzip uncompressed length. Invalid codes, invalid stored lengths, missing end-of-block codes, and excessive distances transition the state to `BAD` and produce `Z_DATA_ERROR`.

For detailed component responsibilities, see [Decompression Pipeline](decompression_pipeline.md).

## Public Stream Model

`z_stream` is the application-facing state object. Callers provide `next_in`, `avail_in`, `next_out`, and `avail_out`, then repeatedly call `deflate()` or `inflate()` until the input is consumed and the desired output is available. The library updates totals, checksums, error messages, and the opaque internal state.

Typical lifecycle rules are:

1. Initialize allocation callbacks and stream pointers.
2. Call `deflateInit()` or `inflateInit()` for default zlib framing, or the `*Init2()` variant for raw or gzip framing and custom window settings.
3. Refill input and output buffers whenever `avail_in` or `avail_out` reaches zero.
4. Use `Z_NO_FLUSH` for normal streaming, and use other flush modes only at protocol or record boundaries.
5. Finish compression with `Z_FINISH` and continue calling until `Z_STREAM_END`.
6. Finish decompression when `Z_STREAM_END` is returned, or handle `Z_NEED_DICT`, `Z_DATA_ERROR`, `Z_MEM_ERROR`, and other documented results.
7. Call `deflateEnd()` or `inflateEnd()` to release internal allocations.

`Z_BUF_ERROR` is generally a progress condition rather than a permanent failure. The caller should provide more input or output space and retry where the API contract permits.

## Wrappers, Checksums, and Dictionaries

| Mode | Initialization | Wrapper | Integrity check |
|---|---|---|---|
| zlib | `windowBits` from 8 through 15 | zlib header and trailer | Adler-32 |
| raw DEFLATE | Negative `windowBits` | None | None supplied by this layer |
| gzip | `windowBits` above 15 for compression, or the corresponding gzip decode mode | gzip header and trailer | CRC-32 plus modulo-2^32 output length |

Preset dictionaries are installed with `deflateSetDictionary()` before compression begins. During decompression, `inflate()` can return `Z_NEED_DICT`; the caller must provide the matching dictionary through `inflateSetDictionary()`. The zlib wrapper uses the dictionary Adler-32 to identify the required dictionary.

The sliding window is normally up to 32 KiB. Compression uses hash chains over the window, while decompression uses a circular history buffer only when back-references cannot be satisfied from output already produced during the current call.

## Gzip File Operations

When gzip support is included, the `gz*` API provides a stdio-like interface over compressed files and file descriptors. `gz_state` combines file descriptor state, input and output buffers, transparent-copy handling, gzip mode, pending seeks, errors, and an embedded `z_stream`. The exposed `gzFile_s` portion contains only the fields needed by the `gzgetc()` macro.

The gzip layer can:

- Open paths or existing file descriptors.
- Read and write gzip streams.
- Transparently copy non-gzip input when reading.
- Read concatenated gzip streams.
- Configure buffering, compression level, and strategy.
- Flush, seek, rewind, report offsets, and expose errors.

For detailed public and gzip-state coverage, see [Gzip and Public API](gzip_and_public_api.md).

## Portability and Memory Management

`zutil.c` reports the library version and compile-time feature flags through `zlibVersion()` and `zlibCompileFlags()`. It also maps zlib error codes to stable messages and supplies `zmemcpy`, `zmemcmp`, and `zmemzero` fallbacks when the platform does not provide `memcpy` support in the expected form.

The normal allocator uses `malloc()` and `free()`. A legacy 16-bit Turbo C path keeps a `ptr_table` mapping between normalized and original large pointers so that normalized pointers can be restored before release. This path is conditional and does not affect normal modern builds.

For detailed utility coverage, see [Runtime Utilities](runtime_utilities.md).

## Error Handling and Recovery

The implementation distinguishes malformed data from resource and caller errors:

- `Z_STREAM_ERROR` indicates invalid parameters or an inconsistent stream object.
- `Z_DATA_ERROR` indicates malformed compressed data, invalid distances, or a failed checksum.
- `Z_MEM_ERROR` indicates allocation failure.
- `Z_BUF_ERROR` indicates that progress cannot continue with the current buffers or finish request.
- `Z_NEED_DICT` indicates that decompression is waiting for the preset dictionary identified by `strm->adler`.
- `Z_VERSION_ERROR` indicates an incompatible header and library version.

After a data error, `inflateSync()` can search for the stored-block marker associated with a full flush and attempt to resume at a later synchronization point. This is intended for specialized recovery scenarios, not as a replacement for validating complete input.

## Build and Maintenance Notes

- The code is an internal copy of zlib 1.2.11, and source comments retain the upstream licensing and algorithm references.
- `NO_GZIP` can remove gzip wrapper handling; `NO_GZCOMPRESS` can remove gzip compression support.
- `FASTEST` reduces the compression implementation to the lowest compression level.
- `BUILDFIXED` builds fixed decode tables at runtime and is not thread-safe during first-time table construction.
- `ZLIB_DEBUG`, `ASMV`, `ASMINF`, and other feature macros change diagnostics or implementation paths and are reflected by `zlibCompileFlags()`.
- Internal headers explicitly warn that applications should include and use `zlib.h` rather than relying on internal structures.

## Component Inventory

The documented core components are grouped below by responsibility:

- **Compression:** `config`, `config_s`, `ct_data`, `ct_data_s`, `deflate_state`, `internal_state`, `static_tree_desc`, `static_tree_desc_s`, `tree_desc`, and `tree_desc_s`.
- **Compression tree metadata:** `trees::static_tree_desc_s`.
- **Decompression:** `inflate_state` and `inflate::internal_state`.
- **Fast decoding:** `inffast::inflate_state`.
- **Decode tables:** `inftrees::code`.
- **Gzip and public stream structures:** `gzFile_s`, `gz_state`, `gz_header`, `gz_header_s`, `z_stream`, `z_stream_s`, and the public `internal_state` declaration.
- **Portability utilities:** `ptr_table` and `ptr_table_s`.

These groups cover the components supplied for Meshcore Zlib without exposing undocumented assumptions about consumers outside the module.
