# Microstack Simpledatastore

The Microstack Simpledatastore module provides a compact, file-backed key/value store for native Microstack components. It maintains an in-memory index of keys, appends records to a data file, validates values with SHA-384 hashes, supports compressed values, and can rebuild or compact the file after restart. It can also operate as an in-memory cache when no file path is supplied or when a write failure forces the store into read-only mode.

## Purpose and Scope

Microstack Simpledatastore is designed for small, durable configuration and state data rather than a relational database. Its central implementation is `microstack/ILibSimpleDataStore.c`, which defines the store lifecycle, record format, indexing, integrity checks, cache behavior, deletion, enumeration, and compaction.

The module exposes opaque datastore handles through the `ILibSimpleDataStore` API. Internally, an `ILibSimpleDataStore_Root` owns the file, path, hash tables, size accounting, warning callbacks, and error callbacks.

## Architecture Overview

```mermaid
flowchart TD
    Caller["Microstack component"] --> API["ILibSimpleDataStore API"]
    API --> Root["ILibSimpleDataStore_Root"]
    Root --> KeyTable["Key table: key to record metadata"]
    Root --> CacheTable["Optional cache table"]
    Root --> DataFile["Append-only data file"]
    Root --> Integrity["SHA-384 and CRC-32C validation"]
    Root --> Compaction["Temporary-file compaction"]
    Root --> Callbacks["Warning and write-error callbacks"]
```

The data file is authoritative for persistent records. The key table is reconstructed from the file when the store is opened, so the process can locate values without scanning the file for every read. The cache table is used for cache-only stores and as a fallback after a persistent write error.

## Core Components

### Store Root

`ILibSimpleDataStore_Root` is the private runtime container. It contains:

- `dataFile`, the open file stream, or `NULL` for a cache-only store.
- `filePath`, used for reopening, compaction, and corruption recovery.
- `scratchPad`, a fixed 4096-byte parsing workspace.
- `keyTable`, mapping keys to `ILibSimpleDataStore_TableEntry` records.
- `cacheTable`, mapping keys to `ILibSimpleDataStore_CacheEntry` values when caching is active.
- `fileSize`, `dirtySize`, `minimumDirtySize`, and `warningSize` for storage accounting.
- Warning and write-error callback handlers.
- State flags for errors and whether the file was created during initialization.

### Key Table Entries

`ILibSimpleDataStore_TableEntry` is the in-memory index value for a persistent record. It stores the value length, the SHA-384 value hash, and the byte offset at which the value begins in the data file. The index therefore supports direct reads after a key lookup.

### Cache Entries

`ILibSimpleDataStore_CacheEntry` stores a value and its SHA-384 hash inline. Cache entries are used when the datastore has no file, and they also preserve writes that cannot be persisted. `ILibSimpleDataStore_Cached_GetValues` enumerates these entries through the normal value callback interface.

### JSON Cache Workspace

`ILibSimpleDateStore_JSONCache` contains a buffer, an offset, and a buffer length for JSON-oriented cache handling. The structure is part of the module’s internal data model; the supplied implementation excerpt does not expose a separate public JSON API for it.

### Record Header Variants

The module recognizes three packed record-header layouts:

- `ILibSimpleDataStore_RecordHeader_NG`, the current format.
- `ILibSimpleDataStore_RecordHeader_32`, a legacy 32-bit layout with reserved alignment bytes.
- `ILibSimpleDataStore_RecordHeader_64`, a legacy 64-bit layout with a larger reserved area.

The current record contains a node size, key length, value length, a 48-byte SHA-384 hash, and a variable-length key followed by the value.

## Persistent Record Format

A current record is laid out as follows:

```text
4 bytes    Node size
4 bytes    Key length
4 bytes    Value length
48 bytes   SHA-384 value hash
Variable   Key bytes
Variable   Value bytes
```

Integer header fields are written in network byte order. The value offset stored in the in-memory index points immediately after the key bytes. A record with a zero-length value represents deletion when it is replayed during index reconstruction.

Records are append-only. Updating a key writes a new record, leaving the previous record as dirty data. Deleting a key appends a tombstone record. Compaction later copies only the current live entries into a temporary file.

## Initialization and Recovery

`ILibSimpleDataStore_CreateEx2` allocates the root container, optionally copies the file path, opens the file, creates the key table, and rebuilds the index. If no file path is supplied, the store is initialized without a data file and behaves as a cache-only store.

When rebuilding, `ILibSimpleDataStore_RebuildKeyTable`:

1. Clears the existing key table and determines the file size.
2. Attempts to read records using the current format.
3. Validates each value with SHA-384, while recognizing compressed records through a CRC-32C suffix on the key.
4. Applies records in file order, so the latest value or tombstone wins.
5. Tracks superseded value bytes as dirty data.
6. Falls back to the legacy 32-bit and 64-bit layouts when no current-format records are found.
7. Compacts a legacy store into the current format.
8. Detects trailing corruption, copies the original file to a `.corrupt.db` path, and truncates the active file to the last valid offset.

```mermaid
flowchart TD
    Open["Open datastore file"] --> Scan["Scan records from offset zero"]
    Scan --> Header["Read and normalize header"]
    Header --> Hash["Hash value with SHA-384"]
    Hash --> Valid{{"Record valid?"}}
    Valid -->|"Yes"| Apply["Apply value or tombstone to key table"]
    Valid -->|"Compressed key marker"| ApplyCompressed["Accept compressed record"]
    Valid -->|"No"| Recovery["Restore last valid position"]
    Apply --> More{{"More records?"}}
    ApplyCompressed --> More
    More -->|"Yes"| Scan
    More -->|"No"| Ready["Datastore ready"]
    Recovery --> Legacy{{"Legacy format?"}}
    Legacy -->|"Yes"| Convert["Read legacy records and compact"]
    Legacy -->|"No"| Corrupt["Report or truncate corruption"]
    Convert --> Ready
    Corrupt --> Ready
```

## Read and Write Flow

### Writing Values

`ILibSimpleDataStore_PutEx2` accepts a key, value, lengths, and an optional precomputed value hash.

- Without `vhash`, the module computes SHA-384 over the value.
- With `vhash`, the value is treated as compressed data and the key receives a CRC-32C suffix so compressed and uncompressed entries are distinguishable.
- If the key already exists with the same hash, the write is skipped.
- Otherwise, a new record is appended and the in-memory entry is replaced.
- If the write fails, the value is placed in the cache, the file is reopened read-only, and the configured write-error handler is called.

`ILibSimpleDataStore_PutCompressed` deflates a value, hashes the uncompressed bytes, and delegates persistence to `ILibSimpleDataStore_PutEx2`. Reads verify the hash after inflation, so compression does not weaken content validation.

### Reading Values

`ILibSimpleDataStore_GetEx` first checks the cache table, then the persistent key table. It can determine the required decompressed size when the caller supplies a `NULL` buffer. When a buffer is supplied, the function only copies data if the buffer is large enough. A spare byte receives a terminating zero when space permits, but values are length-based and are not required to be strings.

`ILibSimpleDataStore_GetInt` reads a value into the module scratch buffer and parses it as a 32-bit integer, returning the caller’s default when the key is absent, oversized, or invalid for the available buffer.

`ILibSimpleDataStore_GetHashEx` returns the stored SHA-384 hash reference for a key. `ILibSimpleDataStore_GetHashSize` reports the hash size, which is 48 bytes.

```mermaid
sequenceDiagram
    participant Client as Caller
    participant Store as Simpledatastore
    participant Cache as Cache table
    participant Index as Key table
    participant File as Data file
    Client->>Store: GetEx(key, buffer, capacity)
    Store->>Cache: Look up key
    alt Cached value exists
        Cache-->>Store: Value or compressed value
        Store-->>Client: Copy or inflate value
    else No cached value
        Store->>Index: Look up key metadata
        Index-->>Store: Value offset, length, hash
        Store->>File: Seek and read value bytes
        File-->>Store: Stored bytes
        Store->>Store: Verify or inflate, then verify SHA-384
        Store-->>Client: Value length or zero on failure
    end
```

## Deletion and Enumeration

`ILibSimpleDataStore_DeleteEx` removes the key from the in-memory index and appends a zero-length tombstone record. It also checks for the CRC-32C-suffixed form used by compressed values. The deleted value bytes remain in the file until compaction.

`ILibSimpleDataStore_EnumerateKeys` enumerates live keys from the key table. The enumeration callback receives the logical key; the CRC-32C suffix is removed before the callback is invoked for compressed entries.

Cache values can be enumerated with `ILibSimpleDataStore_Cached_GetValues`. That path inflates compressed cached entries before invoking the value callback.

## Compression and Integrity Model

The module uses two integrity markers for different purposes:

- SHA-384 authenticates the logical value. For compressed records, the hash is calculated over the uncompressed value.
- CRC-32C identifies a compressed-key encoding. It is appended to the stored key and allows lookups to try the logical key and its compressed representation.

On startup, ordinary records are accepted only when their stored SHA-384 matches the bytes read from disk. A compressed record is accepted when its key suffix has the expected CRC-32C, after which the compressed value is validated when read and inflated.

## Compaction

Repeated updates and deletions create obsolete records. `ILibSimpleDataStore_Compact` rewrites live entries into a temporary file named by appending `.tmp` to the configured path. During enumeration, each live value is copied in 4096-byte chunks, and its in-memory offset is updated to the new location.

After a successful rewrite, the module closes the old files, replaces the original file with the temporary file, reopens the datastore, and updates the file size. Compaction is skipped when there is no file path or when `dirtySize` is below `minimumDirtySize`.

```mermaid
flowchart LR
    Live["Live key table"] --> Temp["Write current records to .tmp"]
    Temp --> Copy["Copy values in 4096-byte chunks"]
    Copy --> Verify["Stop on write or read error"]
    Verify -->|"Success"| Replace["Replace original data file"]
    Verify -->|"Failure"| Abort["Keep original file"]
    Replace --> Reopen["Reopen and refresh offsets"]
```

## File Access and Locking

Persistent writable stores use an exclusive non-blocking file lock on POSIX systems. Read-only stores open without creating a file and do not request the writable lock. Windows uses platform file handles and UTF-8-to-wide path conversion.

`ILibSimpleDataStore_ReOpenReadOnly` releases the current handle and reopens the configured path in read-only mode. This transition is used after a persistent write error so subsequent reads can continue while new writes are retained in the cache.

`ILibSimpleDataStore_Lock` and `ILibSimpleDataStore_UnLock` protect the in-memory key table through the underlying Microstack hash-table lock. Callers should use these functions when coordinating enumeration or mutation across threads.

## Configuration and Lifecycle API

The implementation provides the following lifecycle and configuration operations:

- `ILibSimpleDataStore_CreateEx2`: create a persistent or cache-only store.
- `ILibSimpleDataStore_Close`: destroy tables, release cached entries, unlock and close the file, and free the root.
- `ILibSimpleDataStore_Exists`: test whether a path exists.
- `ILibSimpleDataStore_WasCreatedAsNew`: determine whether opening created the file.
- `ILibSimpleDataStore_IsCacheOnly`: determine whether no data file is attached.
- `ILibSimpleDataStore_ConfigWriteErrorHandler`: register persistence-failure notification.
- `ILibSimpleDataStore_ConfigSizeLimit`: register a callback when file size exceeds a configured limit.
- `ILibSimpleDataStore_ConfigCompact`: set the minimum dirty-byte threshold for compaction.
- `ILibSimpleDataStore_Lock` and `ILibSimpleDataStore_UnLock`: coordinate access to the key table.

## Operational Considerations

- Values and keys are length-delimited. Callers should not assume values are null-terminated unless they provide spare buffer capacity and accept the convenience terminator.
- Keys and values are limited to `INT32_MAX` bytes by the public operations shown in the implementation.
- A failed persistent write does not silently disappear: it is moved to the cache and the optional error handler is invoked.
- Compaction requires a configured file path and should be scheduled according to the application’s dirty-data policy.
- A datastore is single-writer at the file level on POSIX systems because writable open uses an exclusive lock.
- Integrity failures cause reads or startup parsing to fail rather than returning unverified data.
- The implementation depends on Microstack hash tables, memory helpers, file helpers, crypto SHA-384 support, and deflate/inflate helpers. Those facilities are provided by neighboring Microstack components in the module tree; their implementation details are outside this module’s supplied source excerpt.

## Typical Usage Sequence

```text
Create the datastore
Configure write-error, size-warning, and compaction policies
Load or rebuild the key index
Read, write, delete, or enumerate values
Compact when dirty data reaches the configured threshold
Close the datastore
```

The Microstack Simpledatastore module therefore combines an append-only persistence layer with an indexed read path, explicit integrity checks, compatibility handling for legacy files, and a cache fallback suitable for embedded agent workloads.
