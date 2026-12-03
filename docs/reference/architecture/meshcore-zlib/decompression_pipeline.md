# Decompression Pipeline

The Decompression Pipeline is the internal DEFLATE decoder in the MeshAgent zlib implementation. It accepts a zlib, gzip, or raw DEFLATE byte stream and incrementally produces uncompressed bytes. The implementation is organized around a resumable state machine, a bit accumulator, Huffman decoding tables, and a sliding window for back-references.

This module is an implementation detail of the `meshcore-zlib` module. Applications should use the public zlib interface rather than the internal structures documented here. The sibling compression pipeline produces DEFLATE blocks; the gzip and public API layer supplies the stream-facing types and entry points that invoke decompression.

## Responsibilities

The Decompression Pipeline is responsible for:

- Recognizing zlib, gzip, and raw DEFLATE wrapping modes.
- Parsing optional gzip metadata and validating gzip header checksums.
- Reading stored, fixed-Huffman, and dynamic-Huffman DEFLATE blocks.
- Expanding literals and length-distance matches into caller-provided output buffers.
- Maintaining a sliding window of up to 32 KiB for matches that refer to prior output.
- Building and using fixed or dynamic decoding tables.
- Validating zlib Adler-32 or gzip CRC-32 checks and gzip output length.
- Suspending and resuming cleanly when input or output buffers are exhausted.
- Handling preset dictionaries, stream copying, reset, synchronization, and memory cleanup.
- Providing a fast decoding path for sufficiently large input and output buffers.

## Module Structure

The module is implemented by four core components distributed across three source files:

| Component | Source | Role |
| --- | --- | --- |
| `meshagent.meshcore.zlib.inflate::inflate_state` | `meshcore/zlib/inflate.h` | Persistent decoder state and state-machine modes. |
| `meshagent.meshcore.zlib.inflate::internal_state` | `meshcore/zlib/inflate.c` | Stream lifecycle, block decoding, validation, recovery, and utility operations. |
| `meshagent.meshcore.zlib.inffast::inflate_state` | `meshcore/zlib/inffast.c` | High-throughput literal and match decoding using the same state. |
| `meshagent.meshcore.zlib.inftrees::code` | `meshcore/zlib/inftrees.h` | Compact entries used by literal, length, and distance decoding tables. |

The components are tightly coupled. `inflate_state` owns the buffers and tables, `inflate.c` drives the state machine, `inffast.c` accelerates the most common decoding loop, and `inftrees.h` defines the table-entry format consumed by both decoding paths.

## Architecture Overview

```mermaid
flowchart TD
    StreamApi["Public zlib stream API"] --> Inflate["inflate() state machine"]
    Inflate --> Header["Wrapper and header parsing"]
    Inflate --> Blocks["DEFLATE block decoder"]
    Inflate --> Checks["Trailer and checksum validation"]
    Blocks --> Tables["Fixed or dynamic Huffman tables"]
    Tables --> CodeEntry["inftrees code entries"]
    Blocks --> Fast["inflate_fast()"]
    Blocks --> Slow["Incremental decoder"]
    Fast --> Output["Output buffer"]
    Slow --> Output
    Fast --> Window["Sliding window"]
    Slow --> Window
    Window --> Output
    Checks --> Result["Stream result"]
    Output --> Result
```

The stream API owns the input and output pointers, availability counters, allocator callbacks, checksum value, and public return code. The internal state retains everything needed to continue after a partial call, including the current mode, bit accumulator, partially decoded match, dynamic table construction progress, and sliding-window position.

## Persistent Decoder State

`inflate_state` is approximately 7 KiB before its optional sliding window. Its fields fall into several functional groups:

### Stream And Wrapper State

- `strm` points back to the owning zlib stream and is checked on every operation.
- `mode` identifies the current state-machine mode.
- `wrap` selects zlib, gzip, or raw processing and controls checksum validation.
- `flags` stores gzip method and flag bits.
- `head` optionally receives parsed gzip header metadata.
- `last` records whether the current DEFLATE block is the final block.

### Integrity And Dictionary State

- `check` holds the active Adler-32 or CRC-32 value.
- `total` tracks output produced by the decoder.
- `havedict` records whether a required preset dictionary has been supplied.
- `dmax` stores the maximum permitted match distance when strict validation is enabled.
- `sane` controls handling of distances that reach beyond available history.

### Sliding Window State

- `window` is the allocated history buffer.
- `wbits` and `wsize` describe the configured window size.
- `whave` is the amount of valid history currently available.
- `wnext` is the circular write position.

The window is allocated lazily. Streams that can decode entirely from their current output buffer may avoid allocating it. Once a match needs prior output that is no longer in the current output buffer, or once a resumable call needs history preserved, `updatewindow()` creates or updates the circular buffer.

### Bit And Match State

- `hold` is the input bit accumulator and `bits` is the number of valid bits in it.
- `length` tracks stored-byte or match copy progress.
- `offset` is the distance for a match.
- `extra` is the number of extra bits still required by a length or distance code.
- `back` records how many bits were consumed while decoding the most recent code.
- `was` retains the original match length for diagnostic marking.

### Huffman Table State

- `lencode` and `distcode` point to literal/length and distance tables.
- `lenbits` and `distbits` are the root index widths.
- `lens`, `work`, and `codes` support dynamic table construction.
- `ncode`, `nlen`, and `ndist` describe the dynamic header.
- `have` records progress while reading code lengths.
- `next` points to the next free table entry.

## State Machine

The decoder retains one of the modes declared in `inflate.h`. Most transitions can suspend and resume because the mode and all intermediate counters are stored in `inflate_state`.

```mermaid
flowchart LR
    Head["HEAD"] -->|"gzip"| Gzip["FLAGS, TIME, OS, EXLEN, EXTRA, NAME, COMMENT, HCRC"]
    Head -->|"zlib"| DictCheck["DICTID or TYPE"]
    Head -->|"raw"| BlockType["TYPEDO"]
    Gzip --> BlockType
    DictCheck -->|"dictionary required"| Dict["DICT"]
    DictCheck -->|"ready"| BlockType
    Dict --> BlockType
    BlockType --> Stored["STORED"]
    BlockType --> Dynamic["TABLE, LENLENS, CODELENS"]
    BlockType --> Codes["LEN"]
    BlockType --> Trailer["CHECK"]
    Stored --> Copy["COPY"]
    Copy --> BlockType
    Dynamic --> Codes
    Codes --> Literal["LIT"]
    Codes --> Length["LENEXT"]
    Length --> Distance["DIST, DISTEXT"]
    Distance --> Match["MATCH"]
    Match --> Codes
    Literal --> Codes
    Trailer --> LengthCheck["LENGTH"]
    LengthCheck --> Done["DONE"]
    BlockType --> Error["BAD"]
    Codes --> Error
    Match --> Error
```

The implementation intentionally uses fall-through between related cases. For example, a `LEN` result flows into `LENEXT`, `DIST`, and `MATCH` when a length-distance pair is being expanded. If an input or output limit is reached, the decoder jumps to its common return path and preserves the mode for the next call.

## Input And Output Processing

The main `inflate()` loop loads stream pointers and the bit accumulator into local variables for speed. The `PULLBYTE()` and `NEEDBITS()` macros refill the accumulator only when necessary. `BITS()` reads low-order bits and `DROPBITS()` consumes them. `BYTEBITS()` aligns processing for stored blocks.

On return, `RESTORE()` writes local values back into the public stream and persistent state. The common `inf_leave` path then:

1. Updates the sliding window when history must be retained.
2. Computes input and output progress.
3. Updates total input and output counters.
4. Updates the active checksum for newly produced output.
5. Encodes decoder progress in `data_type`.
6. Converts no-progress or unfinished `Z_FINISH` calls into `Z_BUF_ERROR` when appropriate.

```mermaid
sequenceDiagram
    participant Caller
    participant Inflate as Inflate State Machine
    participant Tables as Huffman Tables
    participant Window as Sliding Window
    participant Output as Output Buffer
    Caller->>Inflate: Provide input and output buffers
    Inflate->>Inflate: Load pointers and bit accumulator
    Inflate->>Tables: Decode block type and symbols
    Tables-->>Inflate: Literal or length-distance instruction
    Inflate->>Output: Write literal or expanded match
    Inflate->>Window: Preserve recent output when required
    Inflate-->>Caller: Return progress or stream status
    Caller->>Inflate: Resume with additional buffers
```

A caller may therefore provide small buffers without changing decompression semantics. The decoder stops at safe boundaries within stored copies, literal writes, match copies, header fields, and bit-code reads.

## DEFLATE Block Decoding

### Stored Blocks

For a stored block, the decoder aligns to the next byte boundary, reads a 16-bit length and its complement, and copies the literal bytes directly. The complement check prevents malformed stored lengths from being accepted. Copying is limited by both available input and available output, so `COPY` can resume with a reduced `state->length`.

### Fixed-Huffman Blocks

Fixed blocks use the canonical DEFLATE code lengths defined by the format. `fixedtables()` either includes generated tables from `inffixed.h` or builds them once when `BUILDFIXED` is enabled. The resulting literal/length table uses a nine-bit root and the distance table uses a five-bit root.

### Dynamic-Huffman Blocks

Dynamic blocks first provide the number of literal/length codes, distance codes, and code-length codes. The decoder reads code-length values in the prescribed permutation, builds a code-length table, and expands repeat codes 16, 17, and 18. It then builds the literal/length and distance tables with `inflate_table()`.

The implementation rejects invalid table sizes, missing end-of-block codes, invalid repeated code lengths, and table construction failures. This validation occurs before symbol decoding begins, preventing partially constructed tables from being used.

## Huffman Table Representation

The `code` structure is a four-byte table entry:

- `op` identifies a literal, table link, length or distance instruction, end-of-block marker, or invalid code.
- `bits` is the number of bits consumed by this entry or table level.
- `val` is a literal byte, a base length, a base distance, or an offset to a secondary table.

A table lookup can therefore resolve a symbol immediately or follow a second-level table. Extra bits are then read for variable length and distance values. The same representation supports both the regular decoder and `inflate_fast()`.

## Match Expansion And Sliding History

A length-distance pair copies bytes from either:

1. The output already produced during the current call, or
2. The circular sliding window from earlier calls or earlier output.

The decoder first determines whether the requested distance is within the output generated in the current call. If it is, copying begins at `put - offset`. Otherwise, it maps the distance through `wnext` and `wsize` into the circular window. A match may cross the boundary between the window and current output, so the implementation can copy a prefix from the window and the remainder directly from output.

Overlapping copies are intentional and required by DEFLATE. The byte-at-a-time loops reproduce repeated patterns when the source and destination ranges overlap.

## Fast Decoding Path

When at least six input bytes and 258 output bytes are available, `inflate()` temporarily delegates the code-and-match loop to `inflate_fast()`. These thresholds cover the maximum bit consumption and output length of one length-distance pair, allowing the fast path to avoid most per-symbol input and output checks.

`inflate_fast()` copies the relevant state into local variables, decodes literals and matches using direct table indexing, and unrolls common copy operations. It returns to the regular state machine when it reaches an end-of-block marker, encounters malformed data, or approaches its input and output safety limits. It then returns unused whole bytes to the stream and restores the bit accumulator.

The fast path is an optimization rather than a separate decoding model. Both paths use the same tables, window semantics, distance validation, and error states.

## Wrapper Parsing And Integrity Checks

### Raw DEFLATE

A negative `windowBits` value selects raw mode. The decoder skips wrapper parsing and starts at `TYPEDO`.

### zlib Streams

The zlib header is validated for compression method, window size, and header divisibility by 31. If the preset-dictionary flag is present, the decoder reads the dictionary Adler-32 and enters `DICT`. `inflateSetDictionary()` verifies the supplied dictionary before placing it into the sliding window.

At the end of the stream, the decoder validates the Adler-32 trailer when checksum validation is enabled.

### gzip Streams

The gzip path parses method and flags, modification time, operating-system metadata, optional extra data, file name, and comment. Header CRC validation is performed when requested. Parsed metadata can be exposed through `inflateGetHeader()`.

After the DEFLATE payload, the decoder validates the CRC-32 trailer and the 32-bit uncompressed length trailer. Successful completion reaches `DONE` and returns `Z_STREAM_END`.

## Lifecycle And Recovery Operations

The implementation exposes lifecycle operations through the zlib API:

- `inflateInit_()` and `inflateInit2_()` allocate and configure decoder state.
- `inflateResetKeep()` resets parsing and counters while retaining suitable allocations.
- `inflateReset()` additionally clears sliding-window contents and positions.
- `inflateReset2()` changes wrapper mode and window configuration.
- `inflateEnd()` releases the window and state allocation.
- `inflateCopy()` duplicates the stream, decoding state, Huffman tables, and window.
- `inflateGetDictionary()` exports the current history bytes.
- `inflateSetDictionary()` installs and, when required, verifies a preset dictionary.
- `inflateSync()` searches for the stored-block synchronization marker after a data error.
- `inflateSyncPoint()` reports whether the decoder is at a stored-block synchronization point.
- `inflateValidate()` enables or disables trailer validation.
- `inflateMark()` reports recent bit and match progress for diagnostics.
- `inflateCodesUsed()` reports dynamic table usage.

Error states are deliberately sticky until reset. `BAD` represents malformed stream data, `MEM` represents an allocation failure, and `SYNC` represents synchronization scanning. This prevents accidental continuation after a failed decode.

## Error Handling

The main validation failures include:

- Invalid zlib or gzip header checks.
- Unsupported compression methods or flags.
- Invalid window sizes.
- Missing or invalid preset dictionaries.
- Invalid stored-block lengths.
- Invalid dynamic code-length repetitions.
- Missing end-of-block codes.
- Invalid literal, length, or distance codes.
- Distances beyond available history or the configured strict maximum.
- Incorrect data checks or gzip length checks.
- Invalid stream pointers, allocators, or state ownership.

Return values distinguish recoverable buffer pressure from terminal conditions. `Z_OK` indicates progress or a valid incomplete operation, `Z_BUF_ERROR` indicates that more input or output capacity is needed without progress, `Z_NEED_DICT` requests a preset dictionary, `Z_DATA_ERROR` indicates malformed data, `Z_MEM_ERROR` indicates allocation failure, and `Z_STREAM_END` indicates successful completion.

## Performance And Memory Characteristics

The implementation favors streaming and bounded memory use:

- The decoder uses caller-owned input and output buffers.
- The history window is allocated only when needed and is normally at most 32 KiB.
- Huffman tables are stored in compact four-byte entries.
- Local register copies reduce repeated structure access in the hot loop.
- The fast path handles the majority of decoding work for sufficiently large buffers.
- Large output buffers reduce window copying because only the most recent history must be retained at return.

The `BUILDFIXED` option trades a small amount of startup work and potential initialization synchronization concerns for a smaller compiled image. It should be evaluated carefully in threaded builds because the one-time fixed-table construction is not designed as a general thread-safe initialization mechanism.

## Maintenance Considerations

The internal headers explicitly warn that these structures are not application interfaces. Changes to mode values, table root widths, `code` layout, or `ENOUGH` sizing can affect correctness and memory safety. In particular:

- If root table widths change, the maximum table-size constants must be recalculated.
- Any change to window indexing must preserve overlap-copy behavior and circular wrap-around.
- Every new suspension point must preserve enough state for a later call to resume exactly.
- Wrapper changes must keep checksum initialization and trailer validation consistent.
- Fast-path changes must maintain the same state and pointer invariants as the regular decoder.
- Error transitions should remain sticky until an explicit reset or synchronization operation.

For the broader zlib module, consult the compression pipeline for DEFLATE block production and the gzip and public API layer for stream construction, wrapper-facing types, and application entry points. Those references are intentionally described by role here because this documentation set does not assume that sibling documentation files are present in the same checkout.
