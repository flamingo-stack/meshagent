# Compression Pipeline

The Compression Pipeline is the DEFLATE encoder within the MeshCore zlib implementation. It transforms an input byte stream into stored, static-Huffman, or dynamic-Huffman DEFLATE blocks while maintaining streaming state, checksums, wrapper metadata, sliding-window history, and pending output. The implementation is distributed across `meshcore/zlib/deflate.c`, `meshcore/zlib/deflate.h`, and `meshcore/zlib/trees.c`.

This module is an internal implementation component. Applications should use the public zlib API rather than the structures declared in `deflate.h`.

## Purpose and Scope

The Compression Pipeline provides the stateful encoder behind zlib-compatible compression. Its responsibilities are to:

- Validate and initialize a compression stream.
- Read input incrementally into a bounded sliding window.
- Find repeated strings using rolling hashes and hash chains.
- Select literals or length-distance matches according to compression level and strategy.
- Represent block symbols as literal/length and distance frequencies.
- Build canonical static or dynamic Huffman trees.
- Emit stored, fixed-tree, or dynamic-tree DEFLATE blocks.
- Produce zlib or, when enabled, gzip headers and trailers, or raw DEFLATE output.
- Buffer output when the caller supplies insufficient output space.
- Support flushing, parameter changes, dictionaries, stream reset, state copying, and cleanup.

## Module Structure

```mermaid
flowchart TD
    DeflateC["deflate.c: stream orchestration and match selection"] --> DeflateH["deflate.h: internal state and tree types"]
    TreesC["trees.c: Huffman trees and block emission"] --> DeflateH
    DeflateC --> TreesC
    Input["Input byte stream"] --> DeflateC
    DeflateC --> Output["Stored or Huffman-coded DEFLATE output"]
```

### Core Components

| Component | Role |
| --- | --- |
| `config` and `config_s` | Compression-level tuning records that associate lazy-match thresholds with a compression function. |
| `ct_data` and `ct_data_s` | A literal, length, distance, or bit-length tree entry containing frequency/code and parent/length data. |
| `deflate_state` and `internal_state` | The complete mutable encoder state, including stream status, window, hash tables, pending output, match buffers, trees, and bit buffers. |
| `tree_desc` and `tree_desc_s` | Descriptors for dynamic trees and their corresponding static-tree metadata. |
| `static_tree_desc` and `static_tree_desc_s` | Descriptions of static trees, extra-bit tables, element counts, and maximum code lengths. |

The `static_tree_desc_s` definition in `trees.c` supplies the concrete metadata used by literal/length, distance, and bit-length trees. The corresponding type is referenced by `tree_desc` in `deflate.h`.

## Architecture Overview

The pipeline has four cooperating layers:

1. **Stream control** in `deflate.c` validates calls, writes wrappers, manages flush modes, and coordinates block production.
2. **LZ77 matching** in `deflate.c` stores recent input in a sliding window and converts repeated substrings into length-distance pairs.
3. **Symbol accumulation** in `deflate_state` records literals, lengths, distances, and their frequencies in `l_buf`, `d_buf`, `dyn_ltree`, and `dyn_dtree`.
4. **Huffman serialization** in `trees.c` constructs trees, chooses a block representation, writes codes to the bit buffer, and transfers complete bytes to pending output.

```mermaid
flowchart LR
    Stream["z_stream"] --> State["deflate_state"]
    State --> Window["Sliding window"]
    Window --> Matcher["Hash chains and match search"]
    Matcher --> Symbols["Literal and length-distance symbols"]
    Symbols --> Trees["Huffman tree construction"]
    Trees --> Block["Stored, static, or dynamic block"]
    Block --> Bits["Bit buffer and pending buffer"]
    Bits --> Destination["Caller output buffer"]
```

## Stream State and Memory Layout

`deflate_state` is the central object. It points back to the caller's `z_stream` and owns all allocations needed by compression.

### Stream Status

The `status` field moves through wrapper and compression phases:

- `INIT_STATE`: a zlib header is still to be written.
- `GZIP_STATE`, `EXTRA_STATE`, `NAME_STATE`, `COMMENT_STATE`, and `HCRC_STATE`: gzip metadata is being emitted when gzip support is enabled.
- `BUSY_STATE`: normal DEFLATE blocks are being generated.
- `FINISH_STATE`: the finish operation has started or completed.

The `wrap` field selects raw DEFLATE, zlib wrapping, or gzip wrapping. A negative `wrap` value prevents the trailer from being emitted more than once after `Z_FINISH`.

### Input Window

The encoder uses a two-window organization:

- `window` stores current input and trailing history.
- `w_size`, `w_bits`, and `w_mask` describe the configured window.
- `strstart` identifies the current string position.
- `lookahead` counts valid bytes available for matching.
- `block_start` marks the beginning of the current output block.
- `high_water` identifies initialized bytes used to make lookahead reads safe for match routines.

When the active region approaches the end of the window, `fill_window` copies the upper half down, adjusts positions, and calls `slide_hash` to repair hash-chain indexes.

### Pending Output

Compressed bits first enter `bi_buf`, then complete bytes enter `pending_buf`. `pending_out` identifies the next byte to copy to the caller's `next_out` buffer. `flush_pending` performs bounded copies and updates `total_out`, `avail_out`, and the pending pointers. This separation lets the encoder continue safely when output space is smaller than a header, block, or trailer.

## Initialization and Configuration

`deflateInit_` is the convenience entry point. It calls `deflateInit2_` with the DEFLATED method, default window and memory settings, the default strategy, and a zlib wrapper.

`deflateInit2_` performs the following operations:

1. Validates the zlib version and stream size.
2. Installs default allocators when appropriate.
3. Normalizes the default compression level.
4. Interprets `windowBits` as raw, zlib, or gzip wrapping.
5. Validates method, window size, memory level, compression level, and strategy.
6. Allocates `deflate_state`, the sliding window, the `prev` links, the hash heads, and the overlaid pending/literal buffers.
7. Stores the selected level, strategy, and method.
8. Calls `deflateReset`, which initializes the match subsystem and Huffman state.

The configuration table maps levels to matching behavior:

| Level range | Function | Behavior |
| --- | --- | --- |
| `0` | `deflate_stored` | Copies input into stored blocks without compression. |
| `1` through `3` | `deflate_fast` | Uses direct match selection with limited insertion and no lazy evaluation. |
| `4` through `9` | `deflate_slow` | Uses lazy evaluation to compare a current match with the next position. |

The table also supplies `good_length`, `max_lazy`, `nice_length`, and `max_chain`. Higher levels generally search longer chains and accept more work for improved compression.

`deflateParams` can change the level or strategy while a stream is active. If the change affects the compression function, it first emits a block boundary when necessary. `deflateTune` directly replaces the match-search thresholds.

## Input Processing and Match Discovery

### Window Filling

`fill_window` keeps enough lookahead for the match routines. It reads from `z_stream.next_in` through `read_buf`, which updates the input checksum and byte counters. It then inserts newly available strings into the hash table.

The rolling hash is updated with `UPDATE_HASH`. In normal builds, `head` points to the newest string for a hash value and `prev` links older strings with that hash. `INSERT_STRING` adds each candidate string and returns the previous chain head.

```mermaid
flowchart TD
    Need["Lookahead is insufficient"] --> Space["Compute free window space"]
    Space --> Slide{{"Window requires sliding?"}}
    Slide -->|"Yes"| Move["Move recent history downward"]
    Move --> Repair["Adjust positions and slide hash chains"]
    Slide -->|"No"| Read["Read input into window"]
    Repair --> Read
    Read --> Hash["Update rolling hash and insert strings"]
    Hash --> Ready["Resume match selection"]
```

### Longest Match Search

`longest_match` follows the hash chain for the current string and compares candidate strings byte by byte. It tracks the best match, stops at `nice_match`, and limits work with `max_chain_length`. The search never considers a match beyond the allowed distance or beyond available lookahead.

The `FASTEST` build uses a single candidate and does not maintain the full chain. Normal builds retain the chain and can use lazy evaluation. The optional `ASMV` path can replace the match routine with an assembly implementation.

### Compression Strategies

`deflate` dispatches to a strategy-specific function:

- `deflate_stored` emits uncompressed stored blocks and is selected at level `0`.
- `deflate_fast` emits a match as soon as it finds one, inserting only enough following strings to maintain useful history.
- `deflate_slow` delays a decision by one position and keeps a match only when it is not beaten by the next match.
- `deflate_rle` recognizes runs of the same byte and encodes them as distance-one matches without a hash table.
- `deflate_huff` emits every input byte as a literal, allowing Huffman coding without LZ77 matching.

```mermaid
flowchart TD
    Dispatch["deflate dispatch"] --> Level{{"Compression level is zero?"}}
    Level -->|"Yes"| Stored["deflate_stored"]
    Level -->|"No"| Strategy{{"Selected strategy"}}
    Strategy -->|"Huffman only"| Huffman["deflate_huff"]
    Strategy -->|"Run-length"| Rle["deflate_rle"]
    Strategy -->|"Normal level 1 to 3"| Fast["deflate_fast"]
    Strategy -->|"Normal level 4 to 9"| Slow["deflate_slow"]
    Stored --> Block["Block symbols and block flush"]
    Huffman --> Block
    Rle --> Block
    Fast --> Block
    Slow --> Block
```

## Symbol Tallying and Tree Construction

Each input decision becomes either a literal or a length-distance pair:

- A literal stores distance `0`, the byte value in `l_buf`, and increments the corresponding literal frequency.
- A match stores a distance in `d_buf`, a normalized length in `l_buf`, and increments the mapped length and distance frequencies.
- `_tr_tally_lit` and `_tr_tally_dist` provide optimized inline paths in non-debug builds.
- `_tr_tally` provides the general implementation and can request an early block flush when the literal buffer is full.

At block flush time, `trees.c` builds three related trees:

1. The literal/length tree.
2. The distance tree.
3. The bit-length tree used to describe the first two trees compactly.

`build_tree` constructs a frequency heap, combines the least frequent nodes, computes bounded bit lengths with `gen_bitlen`, and assigns canonical bit codes with `gen_codes`. `scan_tree` and `send_tree` compress repeated code lengths using repeat codes `16`, `17`, and `18`.

```mermaid
flowchart LR
    Tally["Literal and match frequencies"] --> LiteralTree["Literal/length tree"]
    Tally --> DistanceTree["Distance tree"]
    LiteralTree --> Scan["Scan tree lengths"]
    DistanceTree --> Scan
    Scan --> BitLengthTree["Bit-length tree"]
    LiteralTree --> Choose["Compare encoded sizes"]
    DistanceTree --> Choose
    BitLengthTree --> Choose
    Choose --> Encoded["Selected block encoding"]
```

## Block Selection and Encoding

`_tr_flush_block` compares the estimated sizes of stored, static-Huffman, and dynamic-Huffman representations.

- **Stored block:** selected when copying the source bytes costs no more than compressed output, or when compression is disabled.
- **Static tree block:** selected when the fixed canonical trees are no larger than dynamic trees, or when `Z_FIXED` is requested.
- **Dynamic tree block:** selected when its block-specific trees provide the best size.

The block header records the block type and whether it is the final block. `compress_block` then emits literals and length-distance pairs, followed by the end-of-block code. `bi_flush` moves complete bytes out of the bit buffer; `bi_windup` pads the final block to a byte boundary.

Stored blocks carry a length and its one's complement. Static blocks use the predefined literal/length and distance trees. Dynamic blocks include the tree counts, bit-length-code lengths, compressed literal/length tree, compressed distance tree, and block data.

## Public Stream Operation

The main `deflate` function is a resumable state machine:

```mermaid
sequenceDiagram
    participant Caller
    participant Deflate
    participant Window
    participant Trees
    participant Output
    Caller->>Deflate: Provide next_in, avail_in, next_out, avail_out, flush
    Deflate->>Deflate: Validate stream state and flush mode
    Deflate->>Output: Flush pending bytes when present
    Deflate->>Deflate: Write zlib or gzip header when required
    Deflate->>Window: Fill lookahead and select matches
    Window->>Trees: Tally literals and length-distance pairs
    Trees->>Output: Emit selected DEFLATE block
    Deflate->>Output: Flush pending bytes to caller buffer
    Deflate-->>Caller: Return status and updated counters
```

Important flush behavior includes:

- `Z_NO_FLUSH`: continue accumulating input and blocks.
- `Z_BLOCK`: finish the current block without forcing byte alignment beyond normal block handling.
- `Z_PARTIAL_FLUSH`: emit an empty static block and align as required.
- `Z_SYNC_FLUSH` and `Z_FULL_FLUSH`: emit a stored marker block; full flush also clears match history.
- `Z_FINISH`: close the final block, write the wrapper trailer when enabled, and return `Z_STREAM_END` after all pending output is delivered.

The function returns `Z_OK` when more input or output space may be needed, `Z_BUF_ERROR` for ineffective repeated calls or unavailable buffers, `Z_STREAM_ERROR` for invalid state or arguments, and `Z_STREAM_END` after a completed finish operation.

## Wrappers, Checksums, and Dictionaries

### Wrappers

The encoder supports three output modes:

- **Raw DEFLATE:** no wrapper or trailer.
- **zlib wrapper:** a zlib header, optional preset-dictionary Adler-32, compressed data, and an Adler-32 trailer.
- **gzip wrapper:** a gzip header, optional extra/name/comment fields and header CRC, compressed data, and a CRC-32 plus input-size trailer.

`deflateSetHeader` installs a caller-supplied gzip header. The gzip header is emitted incrementally through the extra, name, comment, and header-CRC states so large metadata does not require a single contiguous output buffer.

### Checksums

`read_buf` updates the stream checksum as input is consumed. The checksum is Adler-32 for zlib wrapping and CRC-32 for gzip wrapping. The same checksum is used for the corresponding trailer and, for gzip metadata, the optional header CRC.

### Preset Dictionaries

`deflateSetDictionary` inserts a caller-provided history into the sliding window and hash chains before normal input processing. For zlib wrapping it also records the dictionary Adler-32 in the header. `deflateGetDictionary` copies the current history into a caller-provided buffer and reports its length.

## Lifecycle and Recovery Operations

- `deflateResetKeep` resets counters, pending output, wrapper status, checksum state, and tree state while preserving allocations.
- `deflateReset` performs the same reset and reinitializes the LZ77 match tables.
- `deflateCopy` duplicates the stream and all mutable compression buffers, allowing an independent continuation from the same state.
- `deflatePending` reports pending byte and bit counts without consuming output.
- `deflatePrime` inserts caller-supplied bits into the bit buffer, subject to pending-buffer constraints.
- `deflateBound` estimates a safe upper bound for compressed output, including the configured wrapper.
- `deflateEnd` frees pending, hash, history, and state allocations. It reports a data error if the stream is ended while still busy.

## Error and Buffer Handling

The implementation is designed for incremental I/O. Callers must provide a non-null output pointer whenever output is requested and must provide a non-null input pointer when `avail_in` is nonzero. A zero `avail_out` is rejected.

Memory allocation failures during initialization or state copying trigger cleanup through `deflateEnd`. Pending output is never discarded: when the destination buffer fills, `deflate` returns with the remaining data still represented by `pending`, `pending_out`, and `pending_buf`.

The encoder also guards several invariants:

- Match distances remain within `MAX_DIST`.
- Match lengths remain between `MIN_MATCH` and `MAX_MATCH` when encoded as matches.
- Huffman codes do not exceed `MAX_BITS`; bit-length codes are limited by `MAX_BL_BITS`.
- Stored blocks do not exceed `MAX_STORED` bytes.
- The trailer is emitted at most once.

## Performance and Tuning Considerations

Compression level primarily changes search effort rather than the external stream format. Higher `max_chain_length`, `max_lazy_match`, and `nice_match` values can improve compression for redundant data but increase CPU time. Lower settings reduce latency and memory traversal.

The pipeline avoids unnecessary work in specialized modes:

- Stored mode can copy large blocks directly from input to output.
- RLE mode avoids hash maintenance.
- Huffman-only mode avoids match searching.
- The pending buffer overlays literal and distance storage to reduce allocation overhead.
- Match searches stop early after reaching a sufficiently good match.

Changing strategy or level mid-stream can require a block flush and, when leaving stored or specialized modes, rebuilding match history. This behavior preserves stream correctness while allowing adaptive tuning.

## Debugging and Verification Points

Debug builds can validate matches with `check_match`, track compressed bit counts, and assert that generated tree sizes agree with emitted bits. Useful inspection points are:

- `deflate_state.status` for wrapper and lifecycle progress.
- `strstart`, `lookahead`, `block_start`, and `insert` for window behavior.
- `head` and `prev` for hash-chain health.
- `last_lit`, `matches`, `dyn_ltree`, and `dyn_dtree` for symbol statistics.
- `opt_len` and `static_len` for block-representation decisions.
- `bi_buf`, `bi_valid`, `pending`, and `pending_out` for output stalls.
- `strm->total_in`, `strm->total_out`, `strm->adler`, and `strm->msg` for externally visible progress and errors.

## Relationship to Adjacent zlib Modules

The Compression Pipeline is the encoding half of the zlib implementation. The sibling Decompression Pipeline consumes the stored, static-Huffman, and dynamic-Huffman blocks produced here. The sibling Gzip and Public API module exposes the application-facing stream types and wrapper functions. Runtime Utilities supplies shared allocation, memory, and error helpers. These relationships are represented by the module tree; this document does not duplicate their implementation details.

## Source Files

- `meshcore/zlib/deflate.c` contains stream control, window management, hash-chain matching, strategy implementations, wrapper handling, and lifecycle operations.
- `meshcore/zlib/deflate.h` contains internal compression structures, constants, tally macros, and tree-operation declarations.
- `meshcore/zlib/trees.c` contains static-tree initialization, Huffman-tree construction, block-size comparison, bit emission, and block serialization.
