# Microstack Parsers Ilibparsers 2

## Overview

The Microstack Parsers Ilibparsers 2 module is the shared systems layer declared in `microstack/ILibParsers.h`. It defines the data contracts and public APIs used by the MicroStack runtime for event-chain scheduling, transport abstraction, memory management, string and URI parsing, HTTP packet handling, XML processing, collections, timing, networking, diagnostics, and threading.

This module is a foundational C interface rather than a standalone application. Its structures are intentionally lightweight and callback-oriented: callers provide buffers, handlers, and ownership decisions, while the library coordinates parsing, asynchronous I/O, lifecycle, and platform differences.

The module is organized around four cooperating concerns:

- **Runtime coordination:** chain links, event loops, timers, callbacks, and platform-specific wait handles.
- **Data representation:** parser results, HTTP packets, XML trees, socket addresses, and memory headers.
- **Reusable utilities:** allocation, collections, text conversion, encoding, compression, files, and time functions.
- **Operational support:** transport flow control, crash diagnostics, critical logging, and thread helpers.

## Source And Scope

The documented declarations are in `microstack/ILibParsers.h`. The module-specific core components are:

- `ILibChain_Link`
- `ILibChain_ReadEx_data`
- `ILibChain_WriteEx_data`
- `ILibHTTPPacket`
- `ILibLinkedList_FileBacked_Node`
- `ILibLinkedList_FileBacked_Root`
- `ILibMemory_Header`
- `ILibTransport`
- `ILibXMLAttribute`
- `ILibXMLNode`
- `ILib_DumpEnabledContext`
- `packetheader`
- `packetheader_field_node`
- `parser_result`
- `parser_result_field`
- `sockaddr`
- `sockaddr_in`
- `sockaddr_in6`
- `timespec`
- `timeval`

The header also declares the functions that create, populate, traverse, and destroy these structures. The structures should therefore be treated as part of a larger ABI contract: reserved fields and documented ownership flags must not be repurposed by callers.

## Architectural Role

Microstack Parsers Ilibparsers 2 sits below protocol-facing modules such as web clients, web servers, asynchronous sockets, and WebRTC integrations. It supplies shared mechanics rather than application-specific protocol policy.

```mermaid
flowchart LR
    App["MeshAgent Components"] --> Protocol["Protocol Modules"]
    Protocol --> Core["Microstack Parsers Ilibparsers 2"]
    Core --> Chain["Event Chain"]
    Core --> Parse["HTTP, XML, And String Parsers"]
    Core --> Memory["Memory And Collections"]
    Core --> Network["Socket And Address Helpers"]
    Core --> Platform["Windows And POSIX Adapters"]
```

The module is designed to be portable across Windows, Windows CE, POSIX systems, and Apple platforms. Conditional compilation supplies platform-specific socket types, semaphore implementations, wait-handle records, time functions, UTF conversion, and crash handling while preserving common call patterns.

## Core Data Model

### Chain Link And Event Integration

`ILibChain_Link` is the base embedding used by chain-managed modules. It contains callbacks for pre-select preparation, post-select processing, destruction, and descriptor data queries. It also stores the parent chain, optional extra memory, metadata, and a reserved liveness field.

`ILibChain_Link_Allocate` allocates a link with configurable structure and extra-memory sizes. `ILibChain_Link_GetExtraMemorySize` reports the configured extension area. The `ILibChain_IsLinkAlive` and `ILibChain_FreeLink` macros use the reserved field and memory canary to detect stale or released links.

```mermaid
flowchart TD
    Create["Allocate Chain Link"] --> Configure["Set Callbacks And Metadata"]
    Configure --> Add["Add Object To Chain"]
    Add --> Select["Pre-Select Callback"]
    Select --> Wait["Wait For I/O Or Timer"]
    Wait --> Post["Post-Select Callback"]
    Post --> Select
    Add --> Destroy["Destroy Callback"]
    Destroy --> Release["Release Link And Memory"]
```

`ILibChain_ReadEx_data` and `ILibChain_WriteEx_data` hold the state needed by Windows overlapped I/O. They associate buffers, file handles, `OVERLAPPED` records, completion handlers, user state, and write progress with a chain operation. These records are Windows-only and should be opaque to portable callers.

### Transport Abstraction

`ILibTransport` extends `ILibChain_Link` with function pointers for sending bytes, closing the transport, reporting pending bytes, and notifying callers when sending becomes possible again. `IdentifierFlags` identifies the concrete transport type without exposing its implementation.

The transport API makes ownership explicit through `ILibTransport_MemoryOwnership`:

- `CHAIN`: the MicroStack owns the buffer and releases it when finished.
- `STATIC`: the buffer remains externally owned and must remain valid.
- `USER`: the caller retains ownership, and the implementation copies when necessary.

`ILibTransport_DoneState` distinguishes incomplete, complete, and failed operations. This supports backpressure: callers can submit data, inspect pending bytes, and wait for the send-success callback before continuing.

```mermaid
sequenceDiagram
    participant Caller
    participant Transport
    participant Chain
    Caller->>Transport: Send buffer with ownership mode
    Transport->>Chain: Queue or write bytes
    alt Send completes immediately
        Transport-->>Caller: COMPLETE
    else Send is pending
        Transport-->>Caller: INCOMPLETE
        Chain-->>Transport: Writable event
        Transport-->>Caller: Send-OK callback
    else Send fails
        Transport-->>Caller: ERROR
    end
    Caller->>Transport: Close transport
```

### Memory Header

`ILibMemory_Header` precedes managed allocations and records the primary size, extra size, a canary, and the memory category. `ILibMemory_Types` identifies heap, stack, and other storage.

The memory API supports:

- Checked allocation with `ILibMemory_SmartAllocate` and `ILibMemory_SmartAllocateEx`.
- Reallocation and resizing of extra storage.
- Retrieval of raw pointers, primary size, extra size, memory type, and adjacent extra memory.
- Secure zeroing and release.
- Temporary chain-associated allocations.
- Stack-style allocation through `ILibMemory_AllocateA`.

The `UserAllocStrings`, `UserAllocVersion`, and related flags in protocol structures are separate ownership controls for strings. They must be set consistently when a caller manually assigns memory rather than using the module's setter functions.

## Parsing And Protocol Structures

### String Parser Results

`parser_result` is the result container returned by `ILibParseString` and `ILibParseStringAdv`. It tracks the first and last `parser_result_field` and the total token count. Each field contains a pointer and length for a token plus a link to the next token.

Parsing is length-aware. Token data generally refers to the input buffer rather than a newly allocated copy, so the input must remain valid until `ILibDestructParserResults` has completed and any consumer has finished reading the fields.

Supporting APIs include trimming, case-sensitive or case-insensitive prefix and suffix checks, index searches, replacement, case conversion, numeric conversion, text fragmentation, URI parsing, Base64 encoding and decoding, and decompression.

```mermaid
flowchart TD
    Input["Length-Bounded Input"] --> Split["ILibParseString Or Advanced Parser"]
    Split --> Result["parser_result"]
    Result --> Field["parser_result_field Chain"]
    Field --> Consume["Read Data And Length"]
    Consume --> Destroy["ILibDestructParserResults"]
```

### HTTP Packet Representation

`ILibHTTPPacket` represents an HTTP request or response. It stores the directive and target for requests, status code and status text for responses, version, body, source and receiving address metadata, and a linked list of headers.

`packetheader_field_node` stores one header name and value with explicit lengths, an allocation flag, and a pointer to the next field. `ILibCreateEmptyPacketEx` creates a packet, while `ILibSetDirective`, `ILibSetVersion`, and `ILibSetStatusCode` populate its start line. Header insertion, lookup, deletion, cloning, raw serialization, and destruction are provided by the packet API.

The parser and serializer are length-aware and support HTTP escaping and in-place unescaping. `MAX_HEADER_LENGTH` limits the allowed HTTP header length to 800 bytes at the interface level.

```mermaid
flowchart LR
    Bytes["HTTP Bytes"] --> Parse["ILibParsePacketHeader"]
    Parse --> Packet["ILibHTTPPacket"]
    Packet --> Headers["packetheader_field_node List"]
    Packet --> Body["Body And Length"]
    Packet --> Inspect["Lookup, Clone, Or Modify"]
    Inspect --> Serialize["ILibGetRawPacket"]
    Serialize --> BytesOut["HTTP Bytes"]
```

The packet stash functions provide an auxiliary key-value area for associating application state with a packet without adding fields to the public structure.

### XML Nodes And Attributes

`ILibXMLNode` models an XML tree using pointers to children, parents, peers, starting tags, and closing tags. It stores the local name, namespace prefix, tag state, and parser-reserved fields. `ILibXMLAttribute` forms a linked list of attributes associated with a node, including local name, prefix, value, lengths, and parent pointer.

The expected XML processing sequence is:

1. Parse a buffer with `ILibParseXML`.
2. Call `ILibProcessXMLNodeList` to populate traversal pointers and validate well-formedness.
3. Call `ILibXML_BuildNamespaceLookupTable` when namespace resolution is required.
4. Read inner XML and attributes.
5. Destroy the node and attribute lists.

XML strings are views into the original input buffer. The parser does not copy or allocate the element names, prefixes, values, or inner content for normal traversal. The input buffer must remain alive for the complete read phase. Copy values that need to outlive the parsed buffer. `ILibXmlEscapeEx` and `ILibInPlaceXmlUnEscapeEx` provide serialization helpers.

```mermaid
flowchart TD
    XmlInput["XML Buffer"] --> ParseXml["ILibParseXML"]
    ParseXml --> Process["ILibProcessXMLNodeList"]
    Process --> Namespace["Build Namespace Lookup When Needed"]
    Namespace --> Traverse["Traverse Nodes And Attributes"]
    Traverse --> Copy["Copy Values That Must Outlive Buffer"]
    Traverse --> Dispose["Destroy XML Lists"]
```

## Runtime Services

### Chain Lifecycle

The chain API creates an event-driven execution context with `ILibCreateChain` or `ILibCreateChainEx`. Objects are added with normal or safe-add operations, started with `ILibStartChain`, and stopped or destroyed through the corresponding lifecycle functions.

The chain coordinates descriptor readiness, timers, signal handlers, metadata, module enumeration, and callbacks executed on the chain thread. `ILibChain_RunOnMicrostackThreadEx3` schedules work onto that thread and supports an abort handler for shutdown. `ILibChain_GetContinuationState`, `ILibChain_Continue`, and `ILibChain_EndContinue` support continuation-style execution where the caller controls bounded event-loop progress.

```mermaid
stateDiagram-v2
    [*] --> Created
    Created --> Configured: Add modules and handlers
    Configured --> Running: Start chain
    Running --> Running: Process I/O and timers
    Running --> Stopping: Stop chain
    Running --> Destroying: Destroy chain
    Stopping --> Destroying
    Destroying --> [*]
```

### Lifetime Monitor

The lifetime service schedules callbacks after a specified delay. `ILibCreateLifeTime` attaches a monitor to a chain, and `ILibLifeTime_AddEx4` registers data, expiration, callback, destroy callback, source metadata, and optional diagnostic metadata.

Callbacks run on the thread that called `ILibStartChain`. Callers can remove events by data object, flush all events, inspect expiration, count pending entries, and retrieve metadata for the currently triggered item. A destroy callback should release any event data that is no longer needed.

### Collections

The header exposes several collection families:

- **Stack:** push, pop, peek, clear, and create operations.
- **Queue:** ordinary linked queues with locking, count, head, and tail access.
- **Circular queue:** fixed entry size and capacity for bounded producer-consumer workloads.
- **Linked list:** insertion, removal, sorted insertion, search, shallow copy, tags, extended node memory, and locking.
- **Sparse array:** indexed values with configurable bucketization, enumeration, movement, and optional destruction callbacks.
- **Hashtable:** dual key support, configurable hashing and bucketing, lookup, removal, enumeration, clearing, and locking.
- **Hash tree:** string-keyed entries with optional case-insensitive behavior and an enumerator.
- **File-backed linked list:** persistent records stored through a file-backed root and variable-length nodes.

`ILibLinkedList_FileBacked_Root` stores flags, maximum size, and head and tail offsets. `ILibLinkedList_FileBacked_Node` stores the next offset, payload length, and flexible payload bytes. The file-backed API supports creation, append, sequential reading, reset, reload, save, emptiness checks, and close.

## Networking And Platform Adaptation

The module defines or consumes `sockaddr`, `sockaddr_in`, and `sockaddr_in6` to represent generic, IPv4, and IPv6 addresses. Helpers cover local address enumeration, socket creation, IPv4-mapped address detection, loopback checks, address comparison, binary address conversion, name resolution, IPv6 support detection, and portable text conversion through `ILibInet_ntop` and `ILibInet_pton`.

Address handling is normalized around IPv6-capable `sockaddr_in6` storage for resolution APIs. Callers should use `ILibInet_StructSize` when serializing an address whose family may be IPv4 or IPv6.

`timespec` and `timeval` support platform-neutral timeout and elapsed-time calculations. The module also provides local time, timestamp, uptime, daylight-saving, timezone, and time serialization and parsing helpers.

Platform conditionals provide the following adaptations:

- Windows handles, Winsock socket types, semaphores, UTF-16 conversion, wait handles, and overlapped I/O.
- POSIX file descriptors, pthread identifiers, signals, semaphores, and native networking headers.
- Apple dispatch semaphores and Apple-specific synchronization behavior.
- Windows and POSIX crash-handler entry points.

## Diagnostics And Threading

Critical logging records messages, source locations, user error values, and optional masks. Crash support exposes platform-specific installation and exception-processing functions, along with crash identifiers and dump paths. `ILibChain_Debug`, `ILibChain_DebugDelta`, and `ILibChain_DebugOffset` assist with chain and memory diagnostics.

Thread helpers create normal threads, join them, perform timed joins, convert milliseconds to POSIX timespec values, and terminate the current thread. Chain callbacks remain distinct from general-purpose threads: chain-owned callbacks are expected to run under the chain's scheduling and shutdown rules.

## Typical Processing Flows

### HTTP Request Flow

```mermaid
sequenceDiagram
    participant Socket
    participant Chain
    participant Parser
    participant Handler
    Socket->>Chain: Signal readable data
    Chain->>Parser: Provide buffer and length
    Parser->>Parser: Parse start line and headers
    Parser-->>Handler: ILibHTTPPacket
    Handler->>Parser: Read or update headers and body
    Handler->>Parser: Serialize response packet
    Parser-->>Chain: Response bytes and ownership mode
    Chain-->>Socket: Send through transport
```

### Scheduled Work Flow

```mermaid
sequenceDiagram
    participant Owner
    participant Lifetime
    participant Chain
    Owner->>Lifetime: Register callback and delay
    Lifetime->>Chain: Install timer deadline
    Chain-->>Lifetime: Timer becomes due
    Lifetime-->>Owner: Invoke callback on chain thread
    Owner->>Lifetime: Remove, reschedule, or flush event
```

## Ownership And Safety Rules

1. Keep parser input buffers alive while parser results, HTTP fields, or XML nodes are in use.
2. Use explicit lengths; do not assume every view is null-terminated.
3. Match every create operation with its corresponding destroy or close operation.
4. Respect transport memory ownership and keep static buffers valid until the transport no longer references them.
5. Use packet setter functions when possible so allocation flags remain consistent.
6. Treat `Reserved`, `Reserved2`, `HeaderTable`, `ReservedMemory`, and reserved chain fields as implementation-owned.
7. Serialize or copy socket addresses using the address family and the correct structure size.
8. Run chain-owned work through the chain scheduling APIs when thread affinity matters.
9. Copy XML values that must survive destruction of the source buffer or node list.
10. Apply the supplied escaping functions when constructing XML or HTTP content from external input.

## API Surface Summary

| Area | Representative APIs | Primary Structures |
|---|---|---|
| Chain execution | `ILibCreateChain`, `ILibAddToChain`, `ILibStartChain`, `ILibStopChain` | `ILibChain_Link`, `ILibChain_ReadEx_data`, `ILibChain_WriteEx_data` |
| Transport | `ILibTransport_Send`, `ILibTransport_Close`, `ILibTransport_PendingBytesToSend` | `ILibTransport` |
| Memory | `ILibMemory_SmartAllocate`, `ILibMemory_SmartReAllocate`, `ILibMemory_Free` | `ILibMemory_Header` |
| String parsing | `ILibParseString`, `ILibParseUriEx`, `ILibBase64Encode` | `parser_result`, `parser_result_field` |
| HTTP | `ILibParsePacketHeader`, `ILibAddHeaderLine`, `ILibGetRawPacket` | `ILibHTTPPacket`, `packetheader`, `packetheader_field_node` |
| XML | `ILibParseXML`, `ILibProcessXMLNodeList`, `ILibGetXMLAttributes` | `ILibXMLNode`, `ILibXMLAttribute` |
| Collections | `ILibLinkedList_*`, `ILibSparseArray_*`, `ILibHashtable_*` | Linked-list, sparse-array, and hash structures |
| Timing | `ILibCreateLifeTime`, `ILibLifeTime_AddEx4`, `ILibLifeTime_Remove` | `timespec`, `timeval` |
| Networking | `ILibResolveEx3`, `ILibGetSocket`, `ILibInet_ntop` | `sockaddr`, `sockaddr_in`, `sockaddr_in6` |
| Diagnostics | `ILibCriticalLog`, `ILibChain_Debug`, crash handlers | `ILib_DumpEnabledContext` |

## Maintenance Guidance

Changes to this header can affect every protocol and runtime component that embeds or consumes its structures. Preserve structure layout, callback signatures, ownership semantics, conditional compilation behavior, and reserved fields unless the corresponding implementation and all consumers are updated together.

When extending the module, prefer additive APIs and new reserved-compatible fields over changing existing members. Validate both Windows and POSIX builds, exercise chain shutdown paths, test parser behavior with non-null-terminated slices, and include ownership tests for heap, static, user-owned, and file-backed data.