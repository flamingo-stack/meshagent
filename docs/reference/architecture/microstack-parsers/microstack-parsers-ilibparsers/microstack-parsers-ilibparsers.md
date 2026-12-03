# Microstack Parsers Ilibparsers

The Microstack Parsers Ilibparsers module is the platform abstraction and utility layer behind the Microstack runtime. It combines event-chain scheduling, timers, memory ownership, collections, XML and HTTP parsing, URI and address handling, encoding helpers, file operations, threading, synchronization, and diagnostics in one C implementation.

The module is implemented in `microstack/ILibParsers.c` and exposes the data structures and functions declared by the corresponding ILib headers. It is a child of the [Microstack Parsers](../microstack-parsers.md) module. The companion `microstack-parsers-ilibparsers-2` module contains additional ILib data structures used by the same runtime surface, including HTTP packet, XML, transport, and platform I/O types.

## Purpose And Scope

Microstack components are organized as links in a chain. Each link can register callbacks that prepare descriptors, process readiness notifications, and release resources. Microstack Parsers Ilibparsers supplies the common machinery that makes those links portable across POSIX systems, macOS, Windows, and selected constrained environments.

Its responsibilities fall into six closely related areas:

- **Runtime orchestration:** Creates, starts, continues, wakes, stops, and destroys Microstack chains.
- **Event and timer coordination:** Dispatches pre-select and post-select callbacks, schedules lifetime callbacks, and supports safe changes to a running chain.
- **Data and memory utilities:** Provides canary-aware allocation helpers, linked lists, stacks, queues, sparse arrays, hash trees, and hash tables.
- **Protocol representation:** Parses and serializes XML nodes, HTTP packets, headers, URIs, and escaped text.
- **Network portability:** Enumerates interfaces, resolves names, converts IPv4 and IPv6 addresses, creates bound sockets, and normalizes address representations.
- **Platform services:** Abstracts threads, semaphores, reader-writer locks, filesystem access, crash diagnostics, logging, and encoding.

## Architectural Overview

The chain is the central integration point. Modules such as the web client, web server, asynchronous sockets, UDP sockets, process pipes, and WebRTC layers can use the same chain contract without implementing their own event loop.

```mermaid
flowchart TD
    App["MeshAgent Components"] --> Chain["ILib Base Chain"]
    Chain --> Poll["Platform Polling"]
    Chain --> Timer["Lifetime Monitor"]
    Chain --> Links["Chain Links"]
    Links --> Socket["Async Socket Modules"]
    Links --> Web["HTTP and Web Server Modules"]
    Links --> Other["Other Microstack Modules"]
    Chain --> Memory["Memory And Collections"]
    Web --> HTTP["HTTP Packet Helpers"]
    Web --> XML["XML Helpers"]
    Socket --> Address["Address And Interface Helpers"]
```

The module is mostly a foundational implementation rather than an application endpoint. It does not define a product-level API route. Instead, it supplies the structures and callbacks consumed by higher-level Microstack modules.

## Core Runtime Components

### Chain Lifecycle

`ILibCreateChain` and `ILibCreateChainEx` allocate an `ILibBaseChain`, initialize the link collections, and create the base lifetime monitor. `ILibAddToChain` appends a link before the chain starts. `ILibPrependToChain` inserts a link near the beginning of the chain, while `ILibChainSafeAdd` and `ILibChainSafeRemove` defer modifications until it is safe to change a running chain.

`ILibStartChain` owns the normal event-loop lifecycle. It repeatedly:

1. Invokes every link's pre-select callback.
2. Computes the shortest requested timeout.
3. Adds the platform wake mechanism to the read set or wait set.
4. Polls using POSIX `select` or the Windows wait-object path.
5. Invokes post-select callbacks for links whose descriptors are ready.
6. Executes event hooks and deferred destruction work.
7. Repeats until `ILibStopChain` sets the termination state.

On shutdown, the chain invokes destroy callbacks, releases links, stops optional watchdog support, destroys the base timer, closes platform resources, and frees the chain itself. The base timer is deliberately destroyed last because other links may still remove their timers during cleanup.

```mermaid
flowchart TD
    Create["Create Chain"] --> Add["Add Chain Links"]
    Add --> Start["Start Chain"]
    Start --> Pre["Run Pre-Select Callbacks"]
    Pre --> Wait["Poll Descriptors Or Handles"]
    Wait --> Post["Run Post-Select Callbacks"]
    Post --> Deferred["Process Deferred Changes"]
    Deferred --> Continue{{"Termination Requested?"}}
    Continue -->|"No"| Pre
    Continue -->|"Yes"| Destroy["Run Destroy Callbacks"]
    Destroy --> Free["Release Chain Resources"]
```

### Continuation Mode

`ILibChainContinue` exposes a bounded form of the event loop. It uses the same pre-select and post-select contract but can operate on a selected module array and return on timeout, explicit termination, an invalid continuation state, or an empty descriptor set. `ILibChainEndContinue` changes the continuation state and wakes the chain so that a blocked poll returns promptly.

### Wakeups And Thread Affinity

On POSIX systems, the chain uses a nonblocking termination pipe. `ILibForceUnBlockChain` writes to the pipe, causing the poll to return and allowing pending work to be observed. On Windows, it uses an APC and wait-object state.

Callbacks that mutate chain membership are expected to run on the Microstack thread. When a caller is on another thread, safe operations schedule work through the chain timer or platform wake mechanism. `ILibChainRunOnMicrostackThreadEx3` provides the general-purpose dispatch path and supports a separate abort callback for shutdown before delivery.

## Lifetime Monitoring And Timers

`ILibCreateLifeTime` creates a chain link whose pre-select callback checks an ordered list of `LifeTimeMonitorData` records. Each record contains an expiration tick, associated data, callback, destroy callback, source metadata, and optional diagnostic text.

`ILibLifeTimeAddEx4` removes an existing entry for the same data object and inserts the new entry in expiration order. A zero-millisecond delay represents an immediately eligible callback. The monitor reduces the chain poll timeout to the next expiration and dispatches due callbacks on the Microstack thread.

Timer removal from another thread is deferred through a deletion queue. This avoids changing the active timer list concurrently with timer dispatch. `ILibLifeTimeFlush` invokes destroy callbacks for pending entries, while `ILibLifeTimeDestroy` releases the monitor collections.

```mermaid
sequenceDiagram
    participant Caller
    participant Timer as "Lifetime Monitor"
    participant Chain as "Microstack Chain"
    participant Callback
    Caller->>Timer: "Register data and delay"
    Timer->>Chain: "Shorten poll timeout"
    Chain->>Timer: "Pre-select check"
    Timer->>Callback: "Dispatch when expired"
    Callback-->>Timer: "Return"
    Timer->>Timer: "Release timer record"
```

Timer callbacks execute on the chain thread and should not block. A caller that needs to perform work elsewhere should dispatch to a worker thread or use another asynchronous chain link.

## Memory Management

The implementation has several allocation modes:

- **Smart allocations:** `ILibMemoryInit`, `ILibMemorySmartAllocate`, and related functions maintain headers, sizes, optional extra memory, memory types, and canaries.
- **Container plus extra memory:** `ILibMemoryAllocate` places a container and optional trailing storage in one allocation. Chain links and packet structures use this layout for associated state.
- **Temporary allocations:** `ILibMemoryAllocateTemp` attaches an allocation to the base timer so it is freed after a scheduled lifetime event.
- **Reserved-memory allocations:** The `AllocateA` helpers carve structures from a caller-provided arena. This is used by packet and hash-tree constructors that accept reserved memory.
- **Secure release:** `ILibMemoryFree` clears allocation headers and optional extra blocks before returning heap memory. `ILibMemorySecureZero` selects OpenSSL cleansing, Windows secure zeroing, or a platform fallback.

Ownership is important because many parsers deliberately avoid copying input. XML nodes, parser results, and parsed HTTP fields can point into the original input buffer. The input must remain alive until the derived structure is destroyed. Use `ILibClonePacket` when an HTTP packet must outlive its receive buffer.

## Collections And Synchronization

### Linked Lists, Queues, And Stacks

`ILibLinkedList` is the primary intrusive-style container. Its root tracks head, tail, count, a tag, and a spin lock. Nodes can carry caller-defined trailing memory, which supports chain event hooks and Windows wait metadata. Sorted insertion accepts a comparison callback and can return a replaced value.

`ILibQueue` is a linked-list queue with locking helpers. `ILibCircularQueue` is a fixed-capacity ring backed by contiguous extra memory and is useful when predictable allocation is preferred. The stack helpers use singly linked nodes and are used by XML validation and other nested parsing operations.

### Hash Structures And Sparse Storage

The module contains two distinct keyed structures:

- **Hash trees:** String-keyed, optionally case-insensitive lists used by XML namespace tables and HTTP header lookup. Entries store a key, length, data pointer, and optional extended value.
- **Advanced hash tables:** Support a pointer key, a string key, custom hash functions, configurable bucketizers, enumeration, clear callbacks, and locking. They are used for chain-associated state.
- **Sparse arrays:** Map integer indexes to values. A bucket stores a direct entry when possible and changes to a sorted collision list when multiple indexes share a bucket.

The structures store pointers rather than owning arbitrary user data. Destroy callbacks are available for advanced tables, but callers remain responsible for choosing the correct data ownership policy.

### Reader-Writer Locks

`ILibReaderWriterLock` gives readers shared access while serializing writers. Pending writers block new readers, preventing writer starvation. Destruction marks the lock as exiting, releases waiters, waits for them to observe the exit state, and then destroys the semaphores.

## XML Parsing And Namespace Processing

`ILibParseXML` tokenizes an XML buffer into a flat linked sequence of start and end nodes. It preserves pointers into the source buffer rather than copying element names or content. Empty elements receive a synthetic matching end node so consumers can process all elements consistently.

`ILibProcessXMLNodeList` validates nesting with a stack and populates parent, peer, starting-tag, and closing-tag relationships. It reports invalid closing order and incomplete documents. `ILibGetXMLAttributes` parses attributes, including namespace prefixes and quoted values. `ILibXMLBuildNamespaceLookupTable` records declarations on each start node, and `ILibXMLLookupNamespace` walks from a node toward its parents to resolve the nearest declaration.

`ILibReadInnerXML` returns a pointer and length for the content between a start element and its matching end element. Cleanup is explicit: use `ILibDestructXMLNodeList` and `ILibDestructXMLAttributeList` for parser-created structures.

```mermaid
flowchart LR
    Input["XML Buffer"] --> Parse["Parse XML Tokens"]
    Parse --> Process["Validate And Link Nodes"]
    Process --> Attributes["Read Attributes"]
    Process --> Namespaces["Build Namespace Tables"]
    Namespaces --> Resolve["Resolve Namespace Scope"]
    Process --> Inner["Read Inner XML"]
    Process --> Cleanup["Destroy Node List"]
```

## HTTP Packet And URI Handling

The HTTP helpers represent both request and response messages with `packetheader` and related field nodes. `ILibParsePacketHeader` parses the start line and CRLF-delimited fields. It recognizes response lines beginning with `HTTP`, otherwise treating the first three tokens as method, target, and version. Header values are trimmed and indexed in a case-insensitive hash tree. Continuation lines are combined into an owned value when necessary.

`ILibCreateEmptyPacketEx` creates an owned packet, while `ILibSetDirective`, `ILibSetStatusCode`, `ILibSetVersion`, and `ILibAddHeaderLine` populate it. `ILibGetHeaderLineEx` returns a pointer into the packet representation; scratch-pad variants copy the value into a shared buffer and therefore are not suitable for retaining results across calls. `ILibGetRawPacket` serializes a packet and fragments oversized header values using continuation lines. `ILibDestructPacket` releases the packet and any owned fields.

URI helpers split supported `http`, `https`, `ws`, and `wss` schemes into address, port, and path components. `ILibParseUriEx` supplies defaults of port 80 for non-TLS schemes and 443 for TLS schemes, handles bracketed IPv6 literals, and can resolve host names into a socket address. The returned address and path strings are caller-owned when requested.

## Encoding And Text Utilities

The module provides length-aware and in-place helpers for common wire formats:

- `ILibHTTPEscapeEx` and `ILibInPlaceHTTPUnEscapeEx` encode and decode HTTP path characters.
- `ILibXmlEscapeEx` and `ILibInPlaceXmlUnEscapeEx` handle the XML entities for quotes, apostrophes, angle brackets, and ampersands.
- `ILibBase64Encode` and `ILibBase64Decode` operate on binary buffers and tolerate encoded stream padding and noise according to the implementation's decoder rules.
- String functions cover trimming, case conversion, prefix and suffix tests, searching, replacement, copying, concatenation, and numeric conversion.
- `ILibDecompressString` expands the compact string-block format used for embedded description documents.

Most functions expose explicit lengths, but several also expect a terminating null byte when they inspect or return strings. Callers should provide adequate output capacity using the corresponding length helper where available.

## Network And Address Portability

The networking layer normalizes platform differences in Winsock, POSIX sockets, macOS interfaces, and constrained builds. Interface functions enumerate IPv4 addresses, IPv6 interface indexes, and IPv6 addresses while filtering loopback or inactive interfaces according to their parameters. Some non-Windows IPv6 paths are intentionally limited and may return no address list or a placeholder index.

Address helpers include:

- `ILibInetPton` and `ILibInetNtop` wrappers with a Windows fallback for older systems.
- `ILibResolveEx2` and `ILibResolveEx3` for IPv4 and IPv6 name resolution.
- `ILibMakeIPv6Addr` for IPv4-to-IPv6 mapping.
- `ILibMakeHttpHeaderAddr` for bracketed IPv6 or ordinary IPv4 text.
- `ILibGetAddrBlob` and `ILibGetAddrFromBlob` for compact address serialization.
- `ILibInetCompare` for family, address, and port comparisons.
- `ILibIsLoopback` and `ILibIsIPv4MappedAddr` for address classification.
- `ILibGetSocket` for creating and binding a socket with platform-specific options.

IPv6 support is detected lazily by `ILibDetectIPv6Support` and cached in the global support flag. Code that creates IPv6 sockets should account for a negative or unsupported result before binding.

## Filesystem, Threads, And Diagnostics

Filesystem helpers read, write, append, copy, and delete files, with UTF-8-to-wide conversion on Windows. The file-backed linked list stores a compact root and records in a bounded file, allowing append and reload operations without keeping all records in memory.

Thread functions provide platform-neutral creation, joining, timed joining, and termination. macOS and selected POSIX configurations use an internal thread record to emulate timed join behavior. The chain records its owning thread so code can test affinity with `ILibIsRunningOnChainThread`.

Diagnostics include allocation counters, critical logging, optional remote logging, watchdog detection, crash handlers, stack walking, and address-to-line translation. The watchdog compares pre-select and post-select progress and can report a stuck Microstack thread. Diagnostic paths are platform-conditional and may be disabled by build flags such as `_NOILIBSTACKDEBUG`.

## Platform Behavior

The source uses compile-time branches to preserve one API across several environments:

| Environment | Event Waiting | Thread And Signal Behavior | Address Behavior |
| --- | --- | --- | --- |
| POSIX | `select` plus a wake pipe | `pthread`, signal-to-pipe dispatch, optional `addr2line` | `getifaddrs`, `ioctl`, and `getaddrinfo` |
| macOS | POSIX-style chain polling with dispatch semaphore wrappers | Apple-specific thread record and semaphore handling | `getifaddrs` and system control APIs |
| Windows | `WaitForMultipleObjectsEx`, APCs, and Winsock events | Windows handles, APC dispatch, and Winsock initialization | Winsock address APIs and adapter enumeration |
| Constrained builds | Reduced or stubbed platform paths | Feature-dependent | May omit IPv6 or interface discovery |

Build flags also control TLS cleansing, remote logging, memory tracking, watchdog support, crash diagnostics, and global lock behavior. Consumers should use the same feature definitions as the rest of the Microstack build; mixing incompatible flags can change structure layouts and available APIs.

## Typical Processing Flows

### Receive And Parse An HTTP Message

```mermaid
sequenceDiagram
    participant Socket as "Async Socket"
    participant Chain as "Microstack Chain"
    participant Parser as "HTTP Parser"
    participant Consumer as "Protocol Consumer"
    Socket->>Chain: "Report readable descriptor"
    Chain->>Socket: "Run post-select callback"
    Socket->>Parser: "Pass receive buffer"
    Parser->>Parser: "Parse start line and headers"
    Parser-->>Consumer: "Return packet representation"
    Consumer->>Parser: "Read headers or body"
    Consumer->>Parser: "Destroy packet when finished"
```

### Schedule Work On The Chain Thread

```mermaid
flowchart TD
    Worker["Worker Thread"] --> Dispatch["Schedule Chain Callback"]
    Dispatch --> Wake["Wake Poll"]
    Wake --> ChainThread["Microstack Thread"]
    ChainThread --> Callback["Run Callback"]
    Callback --> Release["Release Dispatch State"]
```

## Ownership And Safety Guidelines

- Keep the source buffer alive while using parsed XML nodes, parser results, or un-cloned HTTP fields.
- Destroy parser result lists with `ILibDestructParserResults`; do not free their fields independently.
- Use packet clone operations when data must survive a receive-buffer reuse.
- Free strings returned by functions that document caller ownership, including URI address and path results, file reads, string copies, and raw packet serialization.
- Treat scratch-pad results as transient and thread-sensitive. Copy them if the value must be retained.
- Add or remove links through the safe chain APIs once the chain is running.
- Do not block the Microstack thread from a timer, pre-select, post-select, or destroy callback.
- Hold collection locks only for the shortest required operation and pair every lock with its matching unlock.
- Use the platform feature flags consistently across all translation units that include ILib structures.

## Component Inventory

The supplied core component set consists of private and public implementation structures in `microstack/ILibParsers.c`, including:

- Chain state: `ILibBaseChain`, `ILibBaseChainSafeData`, `ILibChainSubChain`, `ILibChainLinkHook`, `ILibChainSignalHandlerData`, and `ILibChainWaitHandleInfo`.
- Timer state: `ILibLifeTime` and `LifeTimeMonitorData`.
- Collections: `HashNode`, `HashNodeRoot`, `HashNodeEnumerator`, `ILibLinkedListNode`, `ILibLinkedListNodeRoot`, `ILibQueueNode`, `ILibStackNode`, `ILibCircularQueueRecord`, `ILibSparseArrayNode`, and `ILibSparseArrayRoot`.
- Synchronization: `ILibReaderWriterLockData`.
- Network and platform records: `addrinfo`, `ifaddrs`, `ifconf`, `ifreq`, `in6addr`, `inaddr`, `sigaction`, `tm`, and `rlimit`.
- Web-server support: `ILibWebServerSession`.

The companion module `microstack-parsers-ilibparsers-2` supplies the additional packet, XML, transport, memory, file-backed-list, and platform socket structures that complete this API family.

## Summary

Microstack Parsers Ilibparsers is the shared systems foundation for MeshAgent's Microstack stack. Its most important design property is the integration of portable event-driven execution with non-owning protocol parsers and reusable low-level collections. Understanding chain ownership, callback thread affinity, parser buffer lifetimes, timer cancellation, and platform build flags is essential when extending any module that depends on this implementation.
