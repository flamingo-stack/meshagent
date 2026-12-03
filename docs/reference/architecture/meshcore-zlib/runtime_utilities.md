# Runtime Utilities

The Runtime Utilities module contains target-dependent support code for the zlib implementation embedded in MeshAgent. It provides version and build metadata, error-string translation, portable memory operations, allocator hooks, and a compatibility table for normalized 16-bit pointers.

The indexed core components are `ptr_table` and `ptr_table_s` from `meshcore/zlib/zutil.c`. These structures are only compiled for the Turbo C 16-bit allocation path. The same source file also supplies shared utility functions used by the compression, decompression, and gzip-facing portions of zlib.

## Purpose and Scope

Runtime Utilities sits below the zlib pipelines. It does not implement compression or decompression itself. Instead, it supplies the platform-sensitive services those pipelines need:

- Reports the zlib version and compile-time feature flags.
- Converts zlib status codes into stable human-readable messages.
- Provides byte-copy, byte-compare, and zero-fill fallbacks when the platform lacks `memcpy` support.
- Allocates and frees zlib work buffers through portable or platform-specific hooks.
- Preserves the original form of normalized far pointers on legacy 16-bit Turbo C targets.
- Provides optional debug failure handling when `ZLIB_DEBUG` is enabled.

The module is compiled as C source and is guarded extensively by preprocessor feature switches. Consequently, the exact runtime behavior depends on the target ABI, available C library functions, and zlib build configuration.

## Position in the Zlib Runtime

Runtime Utilities is shared infrastructure for the three documented zlib areas in this directory. The compression and decompression pipelines consume its allocation and memory helpers, while the gzip and public API layer uses its version and error-reporting functions.

```mermaid
flowchart TD
    Api["Gzip and Public API"] --> Utility["Runtime Utilities"]
    Compress["Compression Pipeline"] --> Utility
    Decompress["Decompression Pipeline"] --> Utility
    Utility --> Version["Version and Compile Flags"]
    Utility --> Errors["Error Messages"]
    Utility --> Memory["Memory and Buffer Helpers"]
    Utility --> Legacy["Legacy Pointer Compatibility"]
```

For the neighboring implementation areas, see [Compression Pipeline](compression_pipeline.md), [Decompression Pipeline](decompression_pipeline.md), and [Gzip and Public API](gzip_and_public_api.md).

## Component Model

### Indexed Components

| Component | Role | Availability |
| --- | --- | --- |
| `ptr_table_s` | Structure containing an original pointer and its normalized replacement pointer. | Defined only for the Turbo C 16-bit path. |
| `ptr_table` | Alias for `struct ptr_table_s`. | Defined only for the Turbo C 16-bit path. |

The pointer table is declared as a local implementation detail in `zutil.c`. It is not a public zlib API and is not present in ordinary modern builds.

### Supporting Facilities in the Same Source File

The source file also contains the following facilities, although they are not represented as separate indexed components:

- `zlibVersion()` returns the compile-time `ZLIB_VERSION` value.
- `zlibCompileFlags()` encodes ABI sizes and selected compile-time options in a bit field.
- `zError()` maps a zlib result code to an entry in `z_errmsg`.
- `zmemcpy()`, `zmemcmp()`, and `zmemzero()` provide fallback memory operations when `HAVE_MEMCPY` is absent.
- `zcalloc()` and `zcfree()` provide allocation hooks unless a platform-specific implementation is selected.
- `z_error()` prints a diagnostic and terminates the process in debug builds.

## Architecture and Conditional Compilation

The implementation selects platform behavior at compile time. The normal path uses the host allocator, while legacy configurations substitute specialized allocation logic.

```mermaid
flowchart LR
    Source["zutil.c"] --> Guards{"Target and Feature Guards"}
    Guards --> Standard["Standard Allocation"]
    Guards --> Turbo["Turbo C 16-bit Allocation"]
    Guards --> Microsoft["Microsoft 16-bit Allocation"]
    Guards --> MemoryFallback["Memory Operation Fallbacks"]
    Standard --> Host["malloc, calloc, and free"]
    Turbo --> Table["ptr_table and ptr_table_s"]
    Turbo --> FarMemory["farmalloc and farfree"]
    Microsoft --> Heap["_halloc and _hfree"]
    MemoryFallback --> ByteOps["Byte Copy, Compare, and Zero"]
```

The principal guards are:

- `Z_SOLO` excludes gzip-specific support and the allocator section from builds that only need a reduced zlib subset.
- `SYS16BIT` enables legacy 16-bit branches.
- `__TURBOC__` selects the normalized far-pointer implementation.
- `M_I86` selects the Microsoft 16-bit heap implementation.
- `HAVE_MEMCPY` controls whether zlib's internal memory-operation fallbacks are compiled.
- `ZLIB_DEBUG` enables diagnostic state and the terminating `z_error()` helper.
- Feature macros such as `ZLIB_WINAPI`, `DYNAMIC_CRC_TABLE`, `NO_GZIP`, and `FASTEST` contribute to the compile flags returned by `zlibCompileFlags()`.

## Pointer Compatibility Table

### Why the Table Exists

In the Turbo C 16-bit configuration, large allocations can be returned as far pointers whose segment and offset representation is unsuitable for zlib's normalized-buffer expectations. The implementation allocates extra space, adjusts the returned pointer to a zero offset, and stores both representations:

- `org_ptr` is the pointer returned by the underlying allocator and must be passed back to `farfree()`.
- `new_ptr` is the normalized pointer exposed to the zlib caller.

The table has a fixed capacity of `MAX_PTR`, which is 10 entries. This represents the historical 640 KiB limit described by the source comments.

### Allocation Flow

```mermaid
flowchart TD
    Request["zcalloc request"] --> Size{"Buffer below 65520 bytes?"}
    Size -->|"Yes"| Direct["Call farmalloc with requested size"]
    Size -->|"No"| Extra["Call farmalloc with 16 extra bytes"]
    Direct --> Usable{"Pointer has nonzero offset?"}
    Usable -->|"Yes"| ReturnDirect["Return pointer directly"]
    Usable -->|"No"| Capacity["Check table capacity"]
    Extra --> Capacity
    Capacity -->|"Full or allocation failed"| Null["Return NULL"]
    Capacity -->|"Available"| Record["Record org_ptr"]
    Record --> Normalize["Normalize pointer to segment:0"]
    Normalize --> Save["Record new_ptr and advance next_ptr"]
    Save --> ReturnNormalized["Return normalized pointer"]
```

The table is a compact compatibility mechanism rather than a general allocator registry. It is local to the translation unit, uses a linear search during release, and is explicitly not protected for concurrent access. The source notes that this assumption matched the non-preemptive MSDOS environment for which the branch was written.

### Freeing a Pointer

`zcfree()` distinguishes small objects from normalized large-buffer pointers by inspecting the pointer representation. Small objects are passed directly to `farfree()`. For a normalized pointer, the function searches `table` for a matching `new_ptr`, frees the associated `org_ptr`, shifts later entries down, and decrements `next_ptr`.

If no matching normalized pointer is found, the implementation invokes the zlib assertion mechanism with `zcfree: ptr not found`. This indicates allocator state corruption or an invalid pointer supplied to the compatibility layer.

## Standard Allocation Paths

When neither legacy allocator branch defines `MY_ZCALLOC`, the module supplies the default hooks:

- `zcalloc()` ignores the opaque allocator argument.
- On platforms where `uInt` is wider than two bytes, it calls `malloc()` with a checked-width multiplication expression.
- On platforms where `uInt` is two bytes, it calls `calloc(items, size)`.
- `zcfree()` ignores the opaque argument and calls `free()`.

These hooks allow the rest of zlib to use one allocator interface while the implementation adapts to the target platform. They do not add ownership tracking or automatic reclamation beyond the matching `zcfree()` call.

## Memory Operation Fallbacks

When `HAVE_MEMCPY` is not defined, the source provides internal implementations:

- `zmemcpy()` copies exactly `len` bytes and returns immediately for a zero-length request.
- `zmemcmp()` compares bytes in order and returns zero for equality, `-1` when the first differing byte in the left operand is smaller, or `1` when it is greater.
- `zmemzero()` writes zero to exactly `len` bytes and returns immediately for a zero-length request.

These routines are deliberately simple and portable. They are used only when the platform does not provide the expected memory primitive configuration; they are not intended to replace optimized implementations on normal targets.

## Version, Build Flags, and Errors

### Version Reporting

`zlibVersion()` returns the compile-time `ZLIB_VERSION` constant. It does not calculate a version at runtime and does not inspect the loaded environment.

`zlibCompileFlags()` reports build characteristics in a `uLong` bit field. The low groups encode the sizes of `uInt`, `uLong`, `voidpf`, and `z_off_t`. Additional bits describe options such as debug support, assembler optimizations, Windows API mode, dynamic CRC tables, gzip exclusions, the fastest compression mode, and formatted-output compatibility.

Consumers should treat the result as a zlib compatibility descriptor and interpret it using the corresponding zlib header definitions. The value is not a general-purpose feature-negotiation protocol.

### Error Translation

The `z_errmsg` table contains text for standard zlib status codes, including:

| Status | Message |
| --- | --- |
| `Z_NEED_DICT` | `need dictionary` |
| `Z_STREAM_END` | `stream end` |
| `Z_OK` | an empty string |
| `Z_ERRNO` | `file error` |
| `Z_STREAM_ERROR` | `stream error` |
| `Z_DATA_ERROR` | `data error` |
| `Z_MEM_ERROR` | `insufficient memory` |
| `Z_BUF_ERROR` | `buffer error` |
| `Z_VERSION_ERROR` | `incompatible version` |

`zError(err)` delegates to the `ERR_MSG` macro, which selects the appropriate entry. Callers should use the returned text for diagnostics and retain the numeric status code for programmatic handling.

## Runtime Process Flows

### Buffer Lifecycle

```mermaid
sequenceDiagram
    participant Pipeline as Compression or Decompression Pipeline
    participant Utility as Runtime Utilities
    participant Allocator as Target Allocator
    Pipeline->>Utility: Request work buffer
    Utility->>Allocator: Allocate target-sized buffer
    Allocator-->>Utility: Return pointer
    Utility-->>Pipeline: Return usable buffer
    Pipeline->>Pipeline: Process input or output
    Pipeline->>Utility: Release work buffer
    Utility->>Allocator: Free original allocation
    Allocator-->>Utility: Complete release
```

On the Turbo C path, Runtime Utilities inserts the pointer-table record between the target allocator and the pipeline. On standard targets, the allocation and release calls pass through directly to the host C library.

### Diagnostic Flow

```mermaid
flowchart TD
    Operation["Zlib Operation"] --> Result["Numeric Result Code"]
    Result --> Translate["zError"]
    Translate --> Message["Human-Readable Message"]
    Message --> Log["Caller Diagnostic"]
    Result --> DebugCheck{"Debug assertion or fatal condition?"}
    DebugCheck -->|"Yes"| DebugError["z_error prints and exits"]
    DebugCheck -->|"No"| Continue["Caller handles status"]
```

## Safety and Operational Considerations

- The Turbo C pointer table has a hard capacity of 10 entries. A full table causes `zcalloc()` to return `NULL` for allocations that require normalization.
- The legacy table is not thread-safe. It is appropriate only for the execution model assumed by the historical target branch.
- `zcfree()` must receive the pointer returned by the matching `zcalloc()` path. Passing an unrelated normalized pointer can trigger the assertion path.
- Allocation-size arithmetic is performed using `size_t` casts in the standard path, but callers remain responsible for supplying sensible `items` and `size` values.
- `ZLIB_DEBUG` changes failure behavior by enabling diagnostics that write to standard error and terminate the process. Production builds should account for this difference when enabling debug configuration.
- The Windows CE compatibility definition of `errno` is a platform workaround; its value is documented by the source as always zero and not useful for error reporting.

## Maintenance Guidance

Changes to Runtime Utilities should be evaluated against all conditional compilation branches, not only the default host build. In particular:

1. Preserve the pairing between normalized pointers and their original allocator pointers.
2. Keep `zlibCompileFlags()` synchronized with any new compile-time compatibility option.
3. Preserve the numeric ordering expected by the `z_errmsg` and `ERR_MSG` mapping.
4. Test both the host memory primitives and the fallback implementations when changing buffer semantics.
5. Treat `ptr_table` and `ptr_table_s` as private compatibility structures rather than expanding them into a public interface.

## Summary

Runtime Utilities is the portability layer beneath MeshAgent's embedded zlib implementation. Its most specialized behavior is the Turbo C pointer table, which maps normalized 16-bit far pointers back to the original allocations. Its broader responsibilities—allocation hooks, memory fallbacks, version and compile-flag reporting, and error translation—allow the compression, decompression, and gzip-facing code to use consistent zlib services across substantially different target environments.
