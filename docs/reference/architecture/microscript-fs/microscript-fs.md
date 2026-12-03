# Microscript Fs

The Microscript Fs module provides the Duktape JavaScript runtime with a Node.js-style file-system interface. It bridges JavaScript calls to platform file APIs, manages descriptor and stream state, integrates asynchronous I/O with the Microstack event loop, and exposes file-change notifications through an EventEmitter-compatible watcher.

The implementation is in [`microscript/ILibDuktape_fs.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_fs.c). The module is registered under the JavaScript module name `fs` and is initialized by `ILibDuktape_fs_init`.

## Purpose And Scope

Microscript Fs covers five related responsibilities:

- File-descriptor lifecycle management, including opening, closing, seeking, and descriptor-to-`FILE*` mapping.
- Synchronous file and directory operations.
- Callback-based descriptor reads and writes that cooperate with the event loop.
- Readable and writable file streams with pause, resume, backpressure, and automatic closing.
- Platform-specific file watching on Windows, Linux, and macOS.

The module is a native C adapter around Duktape. JavaScript-visible objects and callbacks are stored in Duktape properties, while native resources are held in buffers, platform handles, and Microstack registrations.

## Architecture Overview

```mermaid
flowchart TD
    Script["Microscript JavaScript"] --> FsModule["fs Module"]
    FsModule --> DescriptorLayer["Descriptor Layer"]
    FsModule --> FileOps["File And Directory Operations"]
    FsModule --> StreamLayer["Read And Write Streams"]
    FsModule --> WatchLayer["File Watchers"]
    DescriptorLayer --> NativeFiles["POSIX Descriptors Or Windows Handles"]
    FileOps --> NativeFiles
    StreamLayer --> Readable["Readable Stream"]
    StreamLayer --> Writable["Writable Stream"]
    Readable --> EventLoop["Microstack Event Loop"]
    Writable --> EventLoop
    WatchLayer --> EventLoop
    WatchLayer --> PlatformNotify["inotify, kqueue, Or ReadDirectoryChangesW"]
    EventLoop --> EventEmitter["Duktape EventEmitter"]
    EventEmitter --> Script
```

### Runtime Registration

`ILibDuktape_fs_init` registers the `fs` module with the Duktape module-search system. When JavaScript evaluates `require('fs')`, `ILibDuktape_fs_PUSH` creates the module object and installs methods, constants, internal tables, and the module finalizer.

The module initializes these important internal stores:

- A next-descriptor counter, starting at `65535` for descriptors backed by C `FILE*` values.
- A descriptor table mapping JavaScript-visible integer descriptors to native `FILE*` pointers.
- A pending buffer-descriptor callback queue.
- A Windows handle table when running on Windows.
- Read and write descriptor-event tables for pending nonblocking operations.
- A Microstack chain pointer used to detach watcher and event-loop resources during finalization.

## Component Relationships

```mermaid
flowchart LR
    FsPush["ILibDuktape_fs_PUSH"] --> FsMethods["fs Methods"]
    FsMethods --> DescriptorInfo["Descriptor State"]
    FsMethods --> ReadState["Read Stream State"]
    FsMethods --> WriteState["Write Stream State"]
    FsMethods --> WatchState["Watcher State"]
    ReadState --> ReadableApi["ILibDuktape_ReadableStream"]
    WriteState --> WritableApi["ILibDuktape_WritableStream"]
    WatchState --> Emitter["ILibDuktape_EventEmitter"]
    DescriptorInfo --> Parsers["ILibParsers Chain And Hashtable"]
    DescriptorInfo --> ProcessPipe["ILibProcessPipe On Windows"]
    WatchState --> RemoteLog["ILibRemoteLogging"]
    FsMethods --> Duktape["Duktape Context And Buffers"]
```

The module depends directly on the Duktape runtime, Microstack parser and chain facilities, process-pipe support for Windows watcher dispatch, the readable and writable stream adapters, the EventEmitter implementation, and remote logging for selected watcher diagnostics.

## Public Module Surface

All methods are installed on the object returned by `require('fs')`. The exact availability of some methods depends on the target platform and compile-time feature flags.

| Method | Role | Platform Notes |
| --- | --- | --- |
| `openSync` | Opens a path and returns a descriptor | Uses `fopen` mapping for string flags; uses native descriptors or Windows handles for numeric flags |
| `closeSync` | Closes a descriptor or mapped handle | Supports mapped `FILE*` descriptors and Windows handle state |
| `readSync` | Reads bytes into a buffer | Supports offset, length, and position options |
| `writeSync` | Writes bytes from a buffer | Supports offset, length, and position arguments |
| `read` | Performs callback-based descriptor reads | Uses immediate callbacks, descriptor events, or Windows overlapped I/O |
| `write` | Performs callback-based descriptor writes | Handles partial writes and deferred completion |
| `readFileSync` | Reads an entire file into a buffer | Returns a Node.js-compatible Duktape buffer object |
| `writeFileSync` | JavaScript polyfill that opens, writes, and closes | Applies `chmodSync` on POSIX when a mode is supplied |
| `copyFile` | JavaScript polyfill using read and write streams | Completion is reported by the destination stream's `close` event |
| `copyFileSync` | JavaScript polyfill using whole-file read and write | Performs a synchronous copy through buffers |
| `readdirSync` | Lists directory entries | Omits `.` and `..`; Windows adds path and volume handling |
| `statSync` | Returns file metadata | Provides size, timestamps, and file or directory predicates |
| `existsSync` | Tests whether a path can be stat'ed | Converts a successful `statSync` call to `true` |
| `createReadStream` | Creates a readable file stream | Supports `fd`, `flags`, `start`, `end`, and `autoClose` |
| `createWriteStream` | Creates a writable file stream | Supports `fd`, `flags`, and `autoClose` |
| `watch` | Watches a path and emits change events | Disabled when `_NOFSWATCHER` is defined |
| `renameSync` | Renames a path | Uses the native rename operation for the target platform |
| `unlinkSync` | Removes a file, and on Windows may remove a directory | Uses `remove` or the Windows directory fallback |
| `mkdirSync` | Creates a directory | Uses mode `0777` on POSIX; Windows uses the wide-character API |
| `rmdirSync` | Removes a directory | Uses the platform directory-removal API |
| `chmodSync` | Changes permissions | POSIX only |
| `chownSync` | Changes owner and group | POSIX only |
| `readDrivesSync` | Lists mounted drive information | Windows only; returns an empty array on other platforms |

The module also exposes `constants` containing `O_RDONLY`, `O_WRONLY`, `O_RDWR`, and `O_NONBLOCK`. Windows supplies a module-local emulation value for `O_NONBLOCK` because Windows handles do not use POSIX nonblocking descriptors in the same way.

## Descriptor Management

### Descriptor Classes

Microscript Fs supports two native descriptor paths:

1. **Mapped stream descriptors.** String-based open flags call `ILibDuktape_fs_openSyncEx`, which opens a C `FILE*`, stores it in the module's descriptor table, and returns an integer greater than or equal to the mapped descriptor range.
2. **Native descriptors or handles.** Numeric flags call the platform open API. POSIX returns the native integer descriptor. Windows returns a value derived from a `HANDLE` and stores `ILibDuktape_WindowsHandle_Data` in the Windows handle table.

`ILibDuktape_fs_getFilePtr` resolves mapped descriptors by converting the integer to a property key and looking up the stored pointer. `closeSync` removes the mapping and calls `fclose`, or closes the native descriptor or Windows overlapped resources.

### Descriptor Safety

The implementation rejects invalid descriptors and reports errors through Duktape exceptions. A buffer-descriptor object is treated as an in-memory source rather than a native descriptor, so closing it is a no-op. Windows read and write operations reject a second operation while the corresponding callback is still active.

## Synchronous I/O Flow

```mermaid
sequenceDiagram
    participant JS as "JavaScript"
    participant FS as "fs Method"
    participant Native as "Native File API"
    participant Buffer as "Duktape Buffer"
    JS->>FS: "openSync(path, flags)"
    FS->>Native: "Open path"
    Native-->>FS: "Descriptor or FILE pointer"
    FS-->>JS: "Integer descriptor"
    JS->>FS: "readSync or writeSync"
    FS->>Buffer: "Validate offset and length"
    FS->>Native: "Read or write bytes"
    Native-->>FS: "Byte count or error"
    FS-->>JS: "Byte count or exception"
    JS->>FS: "closeSync(descriptor)"
    FS->>Native: "Close resource"
```

`readSync` and `writeSync` validate buffer sizes before accessing memory. Optional positions cause a seek before the operation. For mapped `FILE*` resources, the implementation uses `fread` and `fwrite`; direct descriptors use platform read and write calls where applicable.

## Asynchronous Descriptor I/O

The callback-based `read` and `write` methods first attempt the native operation immediately.

- If the operation completes, the callback is scheduled or invoked with an error status, byte count, buffer, and options.
- If a POSIX operation would block, the module registers the descriptor with `DescriptorEvents` and retains pending operation state in the fs module.
- Partial writes retain the unwritten suffix and continue after the descriptor becomes writable.
- Windows uses overlapped structures and Microstack chain callbacks for asynchronous reads and writes.
- Buffer-descriptor reads are queued and dispatched with `ILibDuktape_Immediate` to unwind recursive call paths and avoid stack growth.

```mermaid
flowchart TD
    Start["Callback-Based I/O"] --> Attempt["Attempt Native Read Or Write"]
    Attempt --> Complete{{"Completed?"}}
    Complete -->|"Yes"| Callback["Dispatch Callback"]
    Complete -->|"No, Would Block"| Register["Register Descriptor Event"]
    Register --> Pending["Store Buffer And Callback"]
    Pending --> Ready["Event Loop Reports Readable Or Writable"]
    Ready --> Retry["Retry Or Consume Partial Data"]
    Retry --> Complete
    Complete -->|"Fatal Error"| Error["Dispatch Error Callback"]
```

## File Streams

### Read Streams

`createReadStream` opens or adopts a mapped descriptor and creates a readable stream backed by `ILibDuktape_readableStream`. `ILibDuktape_fs_readStreamData` retains the Duktape context, file pointer, descriptor, byte range, auto-close setting, and a 4096-byte native buffer.

The stream begins paused. `resume` reads chunks with `fread` until it reaches the requested end position, encounters end-of-file, or downstream processing pauses the stream. A consumer can use the stream's unshift behavior to return unconsumed bytes; the module preserves those bytes for the next loop iteration. At graceful end, the stream emits its end behavior and, when `autoClose` is enabled, closes the descriptor and emits `close`.

### Write Streams

`createWriteStream` creates an `ILibDuktape_WritableStream` whose write handler calls `fwrite`. The stream's end handler closes the descriptor when `autoClose` is enabled and emits `close`. A finalizer repeats the close protection if the JavaScript object is collected before an explicit end operation.

### Stream Lifecycle

```mermaid
stateDiagram-v2
    [*] --> Opened
    Opened --> Paused: "createReadStream"
    Paused --> Reading: "resume"
    Reading --> Paused: "downstream backpressure"
    Reading --> Ended: "EOF or requested range complete"
    Opened --> Writing: "createWriteStream write"
    Writing --> Closed: "end and autoClose"
    Ended --> Closed: "autoClose"
    Paused --> Closed: "finalizer with autoClose"
    Writing --> Closed: "finalizer with autoClose"
    Closed --> [*]
```

## File Metadata And Path Operations

`statSync` returns an object with `size`, `ctime`, `mtime`, and `atime`. POSIX additionally exposes `uid`, `gid`, and a read-only `mode`. The returned object provides `isFile()` and `isDirectory()` predicates implemented through a cached return value attached to the generated method.

Timestamp conversion produces UTC-shaped ISO text using the platform-specific file-time representation. Windows obtains attributes through `GetFileAttributesExW`; POSIX uses `stat` and classifies regular files, directories, and block devices.

Path operations are synchronous and map directly to native APIs. On non-Windows builds, `ILibDuktape_fs_fixLinuxPath` normalizes paths for the module's expected path convention and removes a trailing wildcard used by directory enumeration. Windows converts UTF-8 strings to wide-character paths and applies a path-normalization polyfill for JavaScript callers.

## File Watching

`watch` returns an EventEmitter-compatible `fs.fsWatcher` object with a `change` event and a `close` method. The watcher stores its path and native state in `ILibDuktape_fs_watcherData`. Garbage collection invokes the same close path to release native registrations.

### Platform Implementations

| Platform | Notification API | Integration |
| --- | --- | --- |
| Windows | `ReadDirectoryChangesW` with overlapped I/O | A Windows event handle is registered with the Microstack chain; `ILibProcessPipe` supports dispatch management |
| Linux | `inotify` | One shared nonblocking inotify descriptor is attached to the Microstack chain and maps watch descriptors through an `ILibHashtable` |
| macOS | `kqueue` and `kevent` | A worker thread monitors vnode events and communicates descriptor changes through a pipe and semaphores |
| FreeBSD or disabled watcher builds | Not installed by this implementation path | `watch` is omitted or platform-specific behavior is unavailable |

Watcher events are normalized into JavaScript callbacks with an event type such as `change` or `rename`, a filename where available, and a detail object containing a platform-derived `changeType`. Linux and Windows report additions, removals, and modifications. macOS also distinguishes delete, write, attribute, link, extend, and rename notifications.

```mermaid
flowchart TD
    WatchCall["fs.watch(path)"] --> Platform["Platform Watch Setup"]
    Platform --> Linux["Linux inotify"]
    Platform --> Mac["macOS kqueue Worker"]
    Platform --> Windows["Windows ReadDirectoryChangesW"]
    Linux --> Chain["Microstack Event Loop"]
    Mac --> Chain
    Windows --> Chain
    Chain --> Decode["Decode Native Notification"]
    Decode --> Emit["Emit change Event"]
    Emit --> Listener["JavaScript Listener"]
    Listener --> Close["watcher.close()"]
    Close --> Cleanup["Remove Native Watch"]
```

Closing a watcher cancels or removes the platform registration. On macOS, close signals the worker thread through the unblocker pipe and waits for the worker to acknowledge shutdown. On Linux, it removes the inotify watch and its hashtable entry. On Windows, it cancels pending I/O, removes the wait handle, and closes the directory handle.

## Data And Resource Ownership

Native resources are associated with JavaScript objects through hidden properties and Duktape heap pointers. The ownership rules are:

- File streams own their descriptor only when `autoClose` is enabled.
- A supplied descriptor can be reused by a stream and remains open when `autoClose` is disabled.
- Pending asynchronous operations retain callback and buffer references until completion or error.
- Watcher finalizers call `close` so collection does not leave native event registrations behind.
- The fs module finalizer removes chain registrations and shuts down platform watcher dispatch state.

Callers should explicitly close descriptors and watchers when possible. Automatic finalization is a safety net, not a substitute for deterministic resource management.

## Error And Compatibility Behavior

Errors are reported as Duktape errors with operation-specific messages such as invalid paths, invalid descriptors, failed seeks, and failed native operations. Callback-based operations pass a numeric status followed by a byte count and buffer data according to the operation's callback convention.

The module intentionally provides a compatibility layer rather than a complete operating-system abstraction. Notable behavior includes:

- String open flags use C stream APIs and a module-managed descriptor table.
- Numeric open flags use direct native descriptors or Windows handles.
- `readFileSync`, `writeFileSync`, `copyFile`, and `copyFileSync` are JavaScript polyfills installed during module setup.
- Windows exposes private native methods `_statSync` and `_readdirSync`, then wraps them with normalized public methods.
- POSIX-only permission and ownership methods are omitted on Windows.
- Drive enumeration is meaningful only on Windows.
- File watching can be excluded at compile time with `_NOFSWATCHER`.

## Operational Considerations

When extending Microscript Fs, preserve the separation between Duktape object state and native resource state. New asynchronous operations must retain JavaScript references for the duration of the callback, unregister event-loop listeners after completion, and handle partial I/O rather than assuming one native call transfers the entire buffer.

Platform-specific code should also preserve the event-loop contract: Linux handlers must not block on the inotify descriptor, Windows callbacks must validate the native state and live Duktape context, and macOS watcher changes must be marshaled back to the Microstack thread before invoking JavaScript.

## Summary

Microscript Fs is the filesystem boundary for scripts running inside MeshAgent's Duktape environment. It combines synchronous filesystem primitives, callback-driven descriptor I/O, stream adapters, and native change notifications behind one `fs` module. Its central design is an event-loop-aware resource layer that normalizes Windows, Linux, and macOS behavior while preserving native asynchronous I/O characteristics.
