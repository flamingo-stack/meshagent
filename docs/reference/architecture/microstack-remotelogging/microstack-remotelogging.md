# Microstack Remotelogging

## Purpose

The Microstack Remotelogging module provides a compile-time-optional, session-aware logging service for MeshAgent's Microstack layer. It formats diagnostic messages, routes them to connected consumers according to module and verbosity selections, accepts remote control commands, and can persist selected log traffic in a bounded file-backed store.

The implementation is in `microstack/ILibRemoteLogging.c`, with its public types, flags, callbacks, and conditional API in `microstack/ILibRemoteLogging.h`. The functional implementation is enabled only when `_REMOTELOGGING` is defined. Without that definition, the header replaces the logging API with no-op macros or neutral return values.

## Architectural Overview

Microstack Remotelogging has four primary responsibilities:

- **Message production:** `ILibRemoteLogging_printf` creates timestamped diagnostic records and associates them with a module and verbosity level.
- **Session management:** `ILibRemoteLogging_Module` tracks up to five active user contexts and the module flags selected for each context.
- **Command dispatch:** `ILibRemoteLogging_Dispatch` interprets two 16-bit network-order header fields and either changes a session's subscriptions or invokes a module command sink.
- **File persistence:** `ILibRemoteLogging_FileTransport` adapts the logging stream to an `ILibTransport` and stores records in an `ILibLinkedList_FileBacked_Root`.

```mermaid
flowchart TD
    Producer["Microstack or Agent Producer"] --> Logger["ILibRemoteLogging Module"]
    Logger --> Format["Timestamp and Format Record"]
    Format --> Session["Session Filter"]
    Session --> Output["OnWrite Output Sink"]
    Session --> FileTransport["File Transport"]
    FileTransport --> FileStore["File-Backed Log Store"]
    Controller["Remote Controller"] --> Dispatch["Dispatch Command"]
    Dispatch --> Session
    Dispatch --> Command["Registered Command Sink"]
    Command --> FileTransport
```

## Build And Availability Model

The module has two API modes:

| Build mode | Behavior |
| --- | --- |
| `_REMOTELOGGING` defined | Compiles the module state, session routing, printf-style logging, command dispatch, forwarding, and file transport. |
| `_REMOTELOGGING` not defined | Logging creation returns `NULL`, logging calls are no-ops, dispatch and deletion operations do nothing, and module checks return `0`. |

The public header always exposes `ILibRemoteLogging_ConvertAddress`, which delegates address formatting to `ILibInet_ntop2`. Hex conversion and the operational logging functions are active only in the `_REMOTELOGGING` build.

## Core Components

### `ILibRemoteLogging_Module`

`ILibRemoteLogging_Module` is the central runtime object. Its implementation-owned state contains:

- `LogSyncLock`, a semaphore protecting session and command-sink state.
- `LogFlags`, reserved module-level flag storage.
- `OutputSink`, the callback used to deliver formatted records.
- `RawForwardSink` and `RawForwardOffset`, which switch formatting into a forwarding mode.
- `CommandSink[15]`, indexed by the power-of-two position of a module flag.
- `Sessions[5]`, a fixed-size collection of active user contexts and their subscriptions.

`ILibRemoteLogging_Create` allocates and zeroes this object, initializes its semaphore, stores the output callback, and registers the default logger command handler. `ILibRemoteLogging_Destroy` destroys the semaphore and releases the object.

### `ILibRemoteLogging_Session`

A session associates a caller-owned `UserContext` with a 32-bit `Flags` value. The lower bits hold enabled module flags. Bits 16 through 21 hold the selected verbosity flags. Session entries are kept compact: removing a context clears it and shifts a later occupied entry into the free slot.

The implementation permits at most five active contexts. If all five entries are occupied, `ILibRemoteLogging_Dispatch` rejects a new context without invoking a command sink.

### `ILibRemoteLogging_FileTransport`

`ILibRemoteLogging_FileTransport` implements the `ILibTransport` callbacks needed to persist records:

- `SendPtr` appends data to the file-backed linked list when logging is enabled.
- `PendingBytesPtr` reports zero pending bytes because writes are handled immediately by the backing store API.
- `ClosePtr` unregisters the transport context, closes the backing store, frees the copied path, and releases the transport.

The transport uses identifier `ILibTransports_RemoteLogging_FileTransport` with value `0x70`, allowing the logger command sink to identify file-transport sessions.

### `sockaddr`

The public header references the platform socket address type for `ILibRemoteLogging_ConvertAddress`. The function writes a friendly address representation into the module's shared 520-byte scratch buffer. Because that buffer is shared and static, callers should consume or copy the returned string before another conversion operation.

## Module And Verbosity Flags

### Module Selection

`ILibRemoteLogging_Modules` identifies the source of a record or command. The defined groups are:

| Flag | Meaning |
| --- | --- |
| `ILibRemoteLogging_Modules_Logger` | Reserved logger control module. |
| `ILibRemoteLogging_Modules_WebRTC_STUN_ICE` | WebRTC STUN and ICE activity. |
| `ILibRemoteLogging_Modules_WebRTC_DTLS` | WebRTC DTLS activity. |
| `ILibRemoteLogging_Modules_WebRTC_SCTP` | WebRTC SCTP activity. |
| `ILibRemoteLogging_Modules_Agent_GuardPost` | MeshAgent Guard Post activity. |
| `ILibRemoteLogging_Modules_Agent_P2P` | MeshAgent peer-to-peer activity. |
| `ILibRemoteLogging_Modules_Microstack_AsyncSocket` | Async socket, server socket, and UDP socket activity. |
| `ILibRemoteLogging_Modules_Microstack_Web` | Web server, WebSocket, and web client activity. |
| `ILibRemoteLogging_Modules_Microstack_Generic` | General Microstack activity. |
| `ILibRemoteLogging_Modules_Agent_KVM` | MeshAgent KVM activity. |
| `ILibRemoteLogging_Modules_Microstack_Pipe` | Microstack pipe activity. |
| `ILibRemoteLogging_Modules_ConsolePrint` | Also print records to the local console. |

The values are bit flags, so one session can subscribe to multiple sources. Command-sink lookup expects a single power-of-two module value and maps it through `ILibWhichPowerOfTwo`.

### Verbosity Selection

`ILibRemoteLogging_Flags` defines `NONE`, a disable flag, and five verbosity levels. A session stores verbosity in the high portion of its flag word. When a record is emitted, the session receives it only if its configured verbosity is at least the record's requested level according to the module's bit comparison.

## Record Format And Routing

### Formatted Records

`ILibRemoteLogging_printf` accepts a printf-style format string and variable arguments. In normal mode it:

1. Reserves four bytes for the binary record header.
2. Adds local time text followed by `": "`.
3. Appends the formatted message into a 4,096-byte stack buffer.
4. Writes the module and flags into the first four bytes in network byte order.
5. Optionally prints the text portion when `ILibRemoteLogging_Modules_ConsolePrint` is selected.
6. Sends the record to every subscribed session whose module and verbosity filters match.

The function is intentionally a no-op when a logger exists without an output sink. A `NULL` logger can still print to the console when the console module flag is selected.

### Raw Forwarding

`ILibRemoteLogging_SetRawForward` installs an `ILibRemoteLogging_OnRawForward` callback and a buffer offset. When configured, `ILibRemoteLogging_printf` omits timestamp and header generation, starts writing at the configured offset, and passes the resulting buffer to the raw-forward callback. This allows another transport layer to add its own framing or timestamp.

### Direct Forwarding

`ILibRemoteLogging_Forward` sends an already formatted buffer to every active session without applying module or verbosity filtering. It requires a configured output sink. The caller remains responsible for supplying the appropriate record format and length.

```mermaid
sequenceDiagram
    participant Source as "Log Producer"
    participant Module as "Remote Logging Module"
    participant Session as "Session Table"
    participant Sink as "Output Sink"
    Source->>Module: printf(module, flags, format)
    Module->>Module: Add timestamp and four-byte header
    Module->>Session: Evaluate module and verbosity flags
    Session-->>Module: Matching user contexts
    Module->>Sink: Deliver formatted record per context
```

## Remote Command Protocol

The command input begins with a four-byte header:

| Bytes | Value |
| --- | --- |
| 0 to 1 | Module identifier, stored in network byte order. |
| 2 to 3 | Command or verbosity flags, stored in network byte order. |
| 4 onward | Module-specific command data. |

`ILibRemoteLogging_Dispatch` creates or retrieves a session for the supplied user context, then applies this decision tree:

- If any low six flag bits are set, the message changes module subscriptions and verbosity. `ILibRemoteLogging_Flags_DisableLogging` removes the selected modules. Otherwise, the selected modules are enabled and the verbosity bits are replaced.
- If no verbosity bits are set and the module is nonzero, the registered command sink for that module receives the command payload.
- If both module and verbosity command bits are zero, the message only establishes the session and performs no further action.

Subscription changes trigger `ILibRemoteLogging_Dispatch_Update`, which emits human-readable status messages for the supported WebRTC, Agent, and Microstack module groups.

```mermaid
flowchart TD
    Input["Four-Byte Command Header"] --> Parse["Read Module and Flags"]
    Parse --> Session["Find or Create Session"]
    Session --> Decision{{"Verbosity Bits Set?"}}
    Decision -->|"Yes"| Update["Enable or Disable Modules"]
    Update --> Report["Send Status Update"]
    Decision -->|"No"| ModuleCheck{{"Module Is Nonzero?"}}
    ModuleCheck -->|"Yes"| Sink["Invoke Registered Command Sink"]
    ModuleCheck -->|"No"| Done["No Further Action"]
```

## File Logging

`ILibRemoteLogging_CreateFileTransport` creates a file transport for a supplied path and a selected module and verbosity configuration. The backing store is created with a maximum size of 2,048,000 bytes and a record-related parameter of 4,096. If an existing backing store contains flags, those persisted flags override the supplied module and verbosity values, and the high enable bit determines whether writing starts enabled.

The file transport is initialized by dispatching the selected module and flags as a subscription command. It also registers `ILibRemoteLogging_FileTransport_CommandSink` as the logger command handler.

### File Transport Commands

The logger command sink supports four command groups:

| Command flag | Behavior |
| --- | --- |
| `ILibRemoteLogging_Command_Logger_Flags_ENABLE` | Data value `0` disables writing, value `1` enables writing, and value `3` reports the current state. Enabling also reports configured modules and verbosity. |
| `ILibRemoteLogging_Command_Logger_Flags_READ_FILE` | Reads each stored record and sends it to the requesting user context. If empty, sends a no-entry status message. |
| `ILibRemoteLogging_Command_Logger_Flags_RESET_FILE` | Clears the backing store and reports whether the reset occurred or no file exists. |
| `ILibRemoteLogging_Command_Logger_Flags_RESET_FLAGS` | Accepts two network-order 16-bit values for module and verbosity flags, updates the session and persisted file flags, and reports the new state. |

The file transport persists its enable state, selected modules, and verbosity in the backing store's flags. `ILibRemoteLogging_FileTransport_Report` reloads those flags and emits a readable summary for each supported module group.

```mermaid
flowchart LR
    Command["Logger Command"] --> Enable["Enable or Disable"]
    Command --> Read["Read Stored Records"]
    Command --> ResetFile["Reset File"]
    Command --> ResetFlags["Reset Module and Verbosity Flags"]
    Enable --> Store["File-Backed Store"]
    Read --> Store
    ResetFile --> Store
    ResetFlags --> Store
    Store --> Response["Transport Response"]
```

## Concurrency And Lifetime

The semaphore in `ILibRemoteLogging_Module` protects session allocation, deletion, subscription updates, command-sink registration, and filtering decisions. During output callbacks, the implementation temporarily releases the semaphore before invoking user code, then reacquires it afterward. This prevents the logger from holding its internal lock across an output callback, while allowing the session table to be rechecked between deliveries.

A user context must be removed with `ILibRemoteLogging_DeleteUserContext` when its transport or connection closes. The file transport does this automatically from its close callback. Failure to remove a context can consume one of the five available session slots.

## Helper Conversion Functions

- `ILibRemoteLogging_ConvertAddress` converts a socket address into a friendly string using shared scratch memory.
- `ILibRemoteLogging_ConvertToHex` converts up to 254 bytes of binary input into a hexadecimal string using the same shared scratch memory.

Both helpers return pointers to storage owned by the module implementation rather than newly allocated memory.

## Integration Considerations

Microstack Remotelogging is a coordination layer rather than a standalone network server. It relies on surrounding Microstack infrastructure for transport delivery, linked-list file persistence, address formatting, memory allocation, and cryptographic or parser utility declarations included by the source files. The module does not create a listening socket or define a wire transport by itself; callers provide the `OnWrite` sink and user contexts.

When integrating the module:

1. Compile with `_REMOTELOGGING` when operational logging is required.
2. Create one logger and supply an output callback that understands the four-byte record header.
3. Register command sinks for additional module-specific commands as needed.
4. Use stable user-context pointers and delete them when their transport lifetime ends.
5. Treat the five-session capacity and 4,096-byte formatted-record buffer as operational limits.
6. Copy strings returned by the address and hex helpers if they must survive another conversion call.

## Failure And Edge Behavior

- Logger allocation failure invokes the project's critical-exit path.
- A record larger than the available output buffer is not explicitly rejected before formatting; callers should keep formatted messages within the implementation's buffer constraints.
- A command with an unavailable session slot is ignored with a failure return from dispatch.
- A file transport with no backing file reports that no log file is set and does not persist records.
- Reading an empty file returns a status message rather than a record stream.
- Disabled builds preserve source compatibility but provide no runtime logging behavior.

## Source Components Covered

This documentation covers the core components identified for Microstack Remotelogging:

- `meshagent.microstack.ILibRemoteLogging::ILibRemoteLogging_Module`
- `meshagent.microstack.ILibRemoteLogging::ILibRemoteLogging_Session`
- `meshagent.microstack.ILibRemoteLogging::ILibRemoteLogging_FileTransport`
- `meshagent.microstack.ILibRemoteLogging::sockaddr`
