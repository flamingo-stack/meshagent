# Microscript Simpledatastore

The Microscript Simpledatastore module exposes the native `ILibSimpleDataStore` key/value database to Duktape scripts. It provides file-backed storage, an optional shared datastore, string and buffer access, key enumeration, deletion, and compaction. The JavaScript-facing adapter is implemented by `ILibDuktape_SimpleDataStore_Enumerator` and the surrounding functions in `microscript/ILibDuktape_SimpleDataStore.c`.

The module is a bridge rather than an independent storage engine. Duktape owns the script-visible object and method dispatch, while `ILibSimpleDataStore` owns the file, indexes, cache, record layout, and persistence lifecycle.

## Responsibilities

- Register the `SimpleDataStore` module with the Duktape module search system.
- Create datastore instances from a filesystem path or expose a process-provided shared datastore.
- Translate JavaScript strings and buffers into native key/value operations.
- Apply script-context GUID prefixes when a datastore is used by an isolated script context.
- Convert native reads into either JavaScript strings or Node.js-compatible buffer objects.
- Enumerate only the keys visible to the current script context.
- Expose mutation operations only for writable instances.
- Close privately created datastores through a Duktape finalizer.

## Architecture Overview

```mermaid
flowchart TD
    Script["Duktape script"] --> Module["SimpleDataStore module"]
    Module --> Adapter["ILibDuktape SimpleDataStore adapter"]
    Adapter --> Context["Duktape context and heap stash"]
    Adapter --> Native["ILibSimpleDataStore API"]
    Native --> Root["ILibSimpleDataStore Root"]
    Root --> File["Datastore file"]
    Root --> KeyTable["Key table"]
    Root --> Cache["Value cache"]
```

### Component Responsibilities

| Component | Responsibility |
| --- | --- |
| Duktape context | Holds JavaScript objects, buffers, functions, and the optional shared datastore pointer. |
| `SimpleDataStore` module object | Supplies `Create()` and `Shared()` entry points. |
| Datastore instance object | Stores the native datastore pointer under an internal property and receives instance methods. |
| `ILibDuktape_SimpleDataStore_Enumerator` | Carries the Duktape context, output count, and context GUID prefix while `Keys` is enumerated. |
| `ILibSimpleDataStore_Root` | Tracks the file handle, path, key table, cache table, file sizes, error state, and warning/error callbacks. |
| Record headers | Describe persisted records, including node size, key length, value length, and a SHA-384-sized value hash field. |
| Table and cache entries | Map keys to value offsets and lengths, and retain cached values with their hashes. |

## Module Registration and Construction

`ILibDuktape_SimpleDataStore_init()` registers the module name `SimpleDataStore`. If the host supplies a shared native datastore, the function stores its pointer in the Duktape heap stash under an internal `_sharedDB` property.

Requiring the module produces an object with two constructor-style operations:

- `Create(path[, options])` creates or opens a datastore at `path`.
- `Shared()` returns an instance bound to the datastore supplied by the JavaScript engine, when one is available.

The `Create()` implementation reads `options.readOnly` when the second argument is an object. A missing option or a false value creates a writable instance. A true value creates a read-only instance.

```mermaid
sequenceDiagram
    participant S as Script
    participant M as SimpleDataStore module
    participant D as Duktape adapter
    participant N as Native datastore
    S->>M: Create(path, options)
    M->>D: ILibDuktape_SimpleDataStore_Create
    D->>N: CreateEx2(path, flags, readOnly)
    N-->>D: Native datastore pointer
    D-->>S: Datastore instance
```

For `Shared()`, the adapter does not create a second native datastore. It retrieves `_sharedDB` from the heap stash and marks the returned object with an internal shared-instance property. Shared instances therefore do not own the native datastore lifetime and do not install the private-instance finalizer.

## JavaScript API

The following methods are installed on a datastore instance. `Delete`, `Put`, `PutCompressed`, and `Compact` are omitted from read-only instances.

### `Create(path[, options])`

Creates a file-backed datastore.

- `path` must be a string and identifies the datastore file.
- `options.readOnly` is interpreted as an integer boolean when the options argument is an object.
- The method returns a datastore object, or `null` if `Shared()` is requested without an available shared datastore.

The native datastore pointer is stored in an internal, non-public property. Scripts should use the exposed methods rather than relying on that implementation detail.

### `Shared()`

Returns a wrapper around the datastore placed in the Duktape heap stash by the host. The shared wrapper uses the same operations as a normal instance, but it does not close the native datastore when the wrapper is finalized.

### `Put(key, value)`

Stores a value under `key`, replacing the existing value when the key already exists.

- `key` must be a JavaScript string.
- A string value is read as a string and includes its terminating byte in the native length passed by the adapter.
- A non-string value is read through the Duktape buffer helper, so buffer-like values can be persisted as binary data.
- The return value is the integer result from the native `ILibSimpleDataStore_PutEx()` operation.
- If the datastore is associated with a script context GUID, the native key is stored as `GUID/key`, while the script continues to use the unprefixed key.

An invalid key produces a Duktape error with the message `SimpleDataStore.Put(): 'key' invalid parameter`.

### `PutCompressed(key, value)`

Stores the value through `ILibSimpleDataStore_PutCompressed()`. Its argument handling and context-prefix behavior match `Put()`. The adapter selects this native operation by installing the method with its internal `compressed` property set.

Compression is therefore an operation-level choice. It does not change the public key namespace or the retrieval methods.

### `Get(key)`

Retrieves a value by key.

- The key is required to be a string.
- A missing key returns `null`.
- A successful native read is first represented as a buffer and then converted by calling that buffer's `toString()` method.
- A failed second read, including a size mismatch, returns `null`.

Because `Get()` performs the string conversion in Duktape, callers should use `GetBuffer()` when the stored value must remain binary or when conversion behavior should be controlled by the caller.

### `GetBuffer(key)`

Retrieves the raw value as a Node.js-compatible buffer object.

The adapter performs a two-stage native read: it first asks for the required size, allocates a fixed Duktape buffer, and then reads the value into it. If the key is absent or the number of bytes written differs from the expected size, the method returns `null`.

### `Delete(key)`

Deletes the specified key through `ILibSimpleDataStore_DeleteEx()`. The adapter applies the current context GUID prefix before deletion. The native delete result is not returned; the JavaScript method returns no value.

The implementation obtains the key with `duk_get_lstring()`. Callers should therefore pass a string key even though this method does not perform the same explicit validation message used by `Put()`.

### `Compact()`

Requests native datastore compaction through `ILibSimpleDataStore_Compact()`. The integer native result is returned to the script. Compaction removes storage occupied by blocks that are no longer active, allowing the file representation to be reclaimed or reorganized by the native datastore implementation.

### `Keys`

`Keys` is exposed as an event-style getter and returns an array of visible key strings.

The adapter calls `ILibSimpleDataStore_EnumerateKeys()` and supplies `ILibDuktape_SimpleDataStore_Keys_EnumerationSink()` as the callback. For a context-scoped datastore, the sink accepts keys beginning with the current `GUID/` prefix and strips that prefix before adding each key to the JavaScript array. Keys belonging to another context are not returned. Without a context GUID, all native keys are returned unchanged.

The enumeration state is held in `ILibDuktape_SimpleDataStore_Enumerator`:

- `ctx` identifies the Duktape context receiving the array entries.
- `count` is the next JavaScript array index.
- `GuidHex` contains the effective prefix, including the separator when context isolation is active.
- `GuidHexLen` records the prefix length used for matching and stripping.

## Key Namespacing and Isolation

The adapter uses `Duktape_GetContextGuidHex()` to determine whether the current datastore operation is associated with an execution-context GUID. When a GUID is present, writes and deletes transform a script key as follows:

```text
script key:  settings
native key:  4A1B.../settings
```

Reads apply the same transformation, and `Keys` reverses it for returned entries. This gives multiple script contexts a logical private namespace while allowing them to share one native datastore file.

```mermaid
flowchart LR
    Logical["Script key"] --> Prefix["Add context GUID and slash"]
    Prefix --> NativeKey["Native datastore key"]
    NativeKey --> Storage["Shared datastore file"]
    Storage --> Match["Enumerate matching prefix"]
    Match --> Strip["Remove prefix"]
    Strip --> Result["Visible Keys entry"]
```

The prefixing behavior is implemented in the adapter, not in the native datastore. Consequently, direct native users of `ILibSimpleDataStore` do not automatically receive this Duktape context isolation.

## Read-Only and Shared Lifetime Behavior

A read-only instance still supports retrieval and key enumeration. It does not receive `Delete`, `Put`, `PutCompressed`, or `Compact` methods. The native datastore is opened with the read-only flag passed to `ILibSimpleDataStore_CreateEx2()`.

A privately created writable or read-only instance receives a Duktape finalizer. When Duktape finalizes the object, the finalizer retrieves the internal native pointer and calls `ILibSimpleDataStore_Close()`.

A shared instance is different:

1. The host places the native pointer in the Duktape heap stash.
2. `Shared()` retrieves that pointer and wraps it.
3. The wrapper is marked as shared.
4. The wrapper does not install the close-owning finalizer.

This prevents a script wrapper from closing a datastore whose lifetime belongs to the host or JavaScript engine.

## Native Storage Model

The native dependency represented by `ILibSimpleDataStore_Root` maintains:

- A file handle and file path.
- A key table mapping keys to `ILibSimpleDataStore_TableEntry` records.
- A cache table containing `ILibSimpleDataStore_CacheEntry` values.
- Current file size, dirty size, minimum dirty size, and warning threshold values.
- Error state and optional warning and write-error callbacks.
- A scratch buffer used by native datastore operations.

A table entry records the value length, a value hash, and the value's file offset. Cache entries retain a value hash, value length, and inline value bytes. Persisted record headers additionally describe node size, key length, value length, and hash data. The source exposes 32-bit, 64-bit, and newer record-header variants, allowing the native implementation to interpret its supported on-disk layouts.

The Microscript adapter does not parse these records directly. It delegates storage, lookup, caching, deletion, enumeration, and compaction to the native API.

## Read and Write Flow

```mermaid
flowchart TD
    Start["Script calls Put or Get"] --> Validate["Validate or require key"]
    Validate --> Context["Resolve context GUID"]
    Context --> Transform["Transform logical key"]
    Transform --> NativeCall["Call native datastore API"]
    NativeCall --> WritePath{{"Write operation?"}}
    WritePath -->|"yes"| ResultCode["Return native status"]
    WritePath -->|"no"| Size["Query value size"]
    Size --> Missing{{"Value exists?"}}
    Missing -->|"no"| Null["Return null"]
    Missing -->|"yes"| Buffer["Allocate Duktape buffer"]
    Buffer --> Read["Read native value"]
    Read --> Convert{{"Get or GetBuffer?"}}
    Convert -->|"Get"| String["Call buffer toString"]
    Convert -->|"GetBuffer"| Raw["Return buffer object"]
```

For writes, the adapter chooses compressed or uncompressed native storage based on the method installed on the current function. For reads, it separates allocation from data retrieval so it can return a correctly sized buffer and detect a short or inconsistent native read.

## Internal Cached-Value Helpers

The source also contains two internal conversion helpers for cached native values:

- The object sink creates a JavaScript object whose properties map cached keys to cached values.
- The array sink creates command-style strings in the form `--key=value` after extracting the value portion from a JSON representation.

These helpers call `ILibSimpleDataStore_Cached_GetValues()`. They are native adapter utilities and are not installed as public instance methods by `ILibDuktape_SimpleDataStore_Create()`.

## Operational Considerations

- Use `GetBuffer()` for binary data; `Get()` intentionally converts the result to a string.
- Treat native integer return values as implementation-defined status or result codes unless the native datastore API documents their exact meanings.
- Do not assume `Keys` includes keys outside the current context when GUID isolation is active.
- Avoid closing a shared datastore from script code; its lifetime is controlled by the host.
- Use `Compact()` when the datastore has accumulated deleted or replaced records and storage reclamation is required.
- Pass a valid string path to `Create()` and ensure the host process has the required filesystem permissions.

## Source Components

The Microscript Simpledatastore module is centered on the following source components:

- `meshagent.microscript.ILibDuktape_SimpleDataStore::ILibDuktape_SimpleDataStore_Enumerator` — transient state for context-aware key enumeration.
- `meshagent.microstack.ILibSimpleDataStore::ILibSimpleDataStore_Root` — native datastore ownership, file state, indexes, cache, and error tracking.
- `meshagent.microstack.ILibSimpleDataStore::ILibSimpleDataStore_TableEntry` — native key-to-value location metadata.
- `meshagent.microstack.ILibSimpleDataStore::ILibSimpleDataStore_CacheEntry` — cached value metadata and bytes.
- `meshagent.microstack.ILibSimpleDataStore::ILibSimpleDataStore_RecordHeader_32`, `ILibSimpleDataStore_RecordHeader_64`, and `ILibSimpleDataStore_RecordHeader_NG` — persisted record representations.

Together, these components form a thin Duktape binding over a compact native datastore with optional compression, caching, compaction, and script-context key isolation.
