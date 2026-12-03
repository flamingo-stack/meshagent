# Microstack Processpipe

The Microstack Processpipe module provides an event-driven abstraction for launching operating-system processes, connecting their standard streams, and delivering process output to application callbacks. It integrates process and pipe lifetime management with the Microstack chain so that callers can use the same asynchronous execution model on Windows, Linux, macOS, and other POSIX platforms.

The implementation is centered on `microstack/ILibProcessPipe.c` and the public declarations associated with `ILibProcessPipe`. It supports ordinary anonymous pipes, existing pipe handles, POSIX pseudo-terminals, Windows overlapped I/O, buffered writes, back-pressure through pause and resume operations, exit notification, and configurable process environments.

## Responsibilities

Microstack Processpipe is responsible for:

- Creating a process manager and attaching it to an `ILibChain`.
- Spawning attached or detached child processes.
- Connecting standard input, standard output, and standard error to pipe objects.
- Reading output incrementally through callbacks that report how many bytes were consumed.
- Queueing writes when the operating system cannot accept them immediately.
- Reporting broken pipes and process exits.
- Terminating processes softly or forcefully.
- Maintaining platform-specific handles, descriptors, buffers, and metadata.
- Coordinating cleanup of pipes, queued write buffers, process handles, and chain registrations.

## Architectural Overview

A process manager owns the active pipe set and participates in the parent chain. Each process object owns up to three pipe objects and provides the process-level callback surface. Pipe objects own the operating-system endpoints, read buffers, write queues, and callback state.

```mermaid
flowchart TD
    Chain["ILibChain"] --> Manager["ILibProcessPipe Manager"]
    Manager --> Active["Active Pipe List"]
    Manager --> Process["Process Object"]
    Process --> StdIn["Standard Input Pipe"]
    Process --> StdOut["Standard Output Pipe"]
    Process --> StdErr["Standard Error Pipe"]
    StdIn --> WriteQueue["Write Queue"]
    StdOut --> ReadBuffer["Read Buffer"]
    StdErr --> ReadBuffer
    Process --> Child["Operating-System Process"]
    Child --> StdOut
    Child --> StdErr
    StdIn --> Child
```

### Manager Object

`ILibProcessPipe_Manager_Object` is the chain integration point. It contains:

- An `ILibChain_Link`, which supplies parent-chain association and lifecycle callbacks.
- An `ILibLinkedList` of active pipe objects.
- Windows-only worker-thread and update-event state for pipe processing.

`ILibProcessPipe_Manager_Create()` allocates the manager, initializes the active-pipe list, assigns platform-specific chain handlers, and adds the manager to the chain immediately or through the chain's safe-add mechanism when the chain is already running.

On POSIX systems, the manager supplies `PreSelect`, `PostSelect`, and `Query` handlers. On Windows, the manager uses chain wait handles and a worker-thread path where overlapped I/O is not available for a particular pipe.

### Process Object

`ILibProcessPipe_Process_Object` represents a spawned child. It stores:

- The process identifier and platform-specific process handle.
- The parent manager and chain references.
- The attached standard input, output, and error pipes.
- The exit callback and caller-owned user object.
- Process and stream metadata.
- Flags for exiting, detached operation, handler removal, or deferred exit registration.

`ILibProcessPipe_Process_GetStdOut()` and `ILibProcessPipe_Process_GetStdErr()` expose the output pipe objects. `ILibProcessPipe_Process_GetPID()` returns the platform process identifier, and POSIX builds also expose the pseudo-terminal identifier through `ILibProcessPipe_Process_GetPTY()`.

### Pipe Object

`ILibProcessPipe_PipeObject` represents one stream endpoint. Its state includes:

- A dynamically sized receive buffer with read offset and total-read counters.
- Memory-ownership information for buffers supplied by callers.
- The owning manager and process.
- A write queue containing `ILibProcessPipe_WriteData` records.
- Read, send-completion, and broken-pipe callbacks.
- User callback arguments and stream metadata.
- Platform-specific descriptors, handles, overlapped structures, and resume events.
- Pause and processing-loop state.

The pipe object is deliberately stream-oriented: a read callback may consume zero bytes, some bytes, or the complete available buffer. Unconsumed bytes remain buffered for a later callback.

## Dependencies and Integration Boundaries

The implementation includes and relies on the following Microstack facilities:

- `ILibParsers` supplies the chain, linked list, queue, lifetime, memory, and transport primitives used for scheduling and ownership.
- `ILibRemoteLogging` records pipe reads, writes, empty-buffer conditions, and broken-pipe events.
- The platform process and descriptor APIs provide `fork`, `vfork`, `forkpty`, `execv`, `execve`, `waitpid`, `pipe`, `read`, `write`, and signal operations on POSIX systems.
- Windows builds use process creation, handle duplication, named pipes, events, `ReadFile`, `WriteFile`, overlapped structures, and process wait handles.
- The parent `ILibChain` supplies the event loop and is the execution context for asynchronous callbacks.

The module is a low-level service used by higher-level process or scripting components. In the supplied module tree, `microscript-childprocess` is the most direct conceptual consumer because it also models subprocess execution, while `meshcore-agentcore` and `microscript-scriptcontainer` can use process-like execution abstractions without being implemented by this file. The source shown here does not establish a direct compile-time dependency from those modules, so they should be treated as integration boundaries rather than guaranteed callers.

## Process Lifecycle

A typical attached-process lifecycle is:

```mermaid
flowchart LR
    Create["Create Manager"] --> Spawn["Spawn Process"]
    Spawn --> Pipes["Create Standard Stream Pipes"]
    Pipes --> Register["Register Readers And Exit Handler"]
    Register --> Run["Run Chain"]
    Run --> Read["Read Output"]
    Run --> Write["Write Standard Input"]
    Read --> Exit["Detect Process Exit Or Broken Pipe"]
    Write --> Exit
    Exit --> Callback["Invoke Exit Callback"]
    Callback --> Destroy["Destroy Process And Pipes"]
```

### Manager Creation

Call `ILibProcessPipe_Manager_Create()` with an existing chain. The manager must remain associated with that chain for the lifetime of its pipes and processes. Destroying the manager destroys its active-pipe list; callers should therefore arrange for process and pipe cleanup before the parent chain is torn down.

### Process Creation

`ILibProcessPipe_Manager_SpawnProcessEx4()` accepts:

- A target executable path.
- An argument vector.
- A spawn type.
- An optional session or user identifier.
- Optional environment key/value pairs.
- Extra memory reserved after the process object.

For attached processes, the implementation creates standard stream pipes and connects them to the child. Detached processes do not expose standard stream pipes and are identified by `ILibProcessPipe_Process_IsDetached()`.

On Windows, the implementation uses `CreateProcessW()` for default and detached launches, and `CreateProcessAsUserW()` for launches requiring a user or session context. It converts UTF-8 paths, arguments, and environment values to wide-character form and can create a new process group when POSIX-detached behavior is requested through the spawn flags.

On POSIX systems, ordinary launches use pipes plus `vfork()` or `fork()` followed by descriptor duplication and `execv()` or `execve()`. The `ILibProcessPipe_SpawnTypes_TERM` mode uses `forkpty()` and exposes a shared pseudo-terminal for interactive terminal behavior. Terminal dimensions default to 80 columns by 25 rows and can be supplied through `LINES` and `COLUMNS` options.

### Handler Registration

`ILibProcessPipe_Process_AddHandlers()` attaches:

- An exit handler.
- A standard-output handler.
- A standard-error handler.
- A standard-input send-completion handler.
- A caller-owned user object.
- A read-buffer size.

The function starts readers for standard output and standard error and installs the standard-input write handler. Stream handlers receive the process, available bytes, a mutable consumed-byte count, and the caller's user object through the process-level adapter.

### Exit and Cleanup

A process can finish because its executable exits, its output stream closes, or a pipe becomes broken. Windows observes the process handle through an `ILibChain` wait handle. POSIX output handling detects end-of-file or a non-retryable read error and uses `waitpid()` before invoking the exit callback.

`ILibProcessPipe_Process_Destroy()` releases attached pipes, process metadata, Windows process handles, and the process object. On POSIX, process destruction is deferred through the chain lifetime service when a broken-pipe callback is running on the chain thread, preventing destruction while the read stack is still active.

## Data Flow

The read path is incremental and callback-driven. The callback controls framing by updating `bytesConsumed`:

```mermaid
flowchart TD
    Source["Child Process Output"] --> ReadOp["OS Read Operation"]
    ReadOp --> Buffer["Pipe Receive Buffer"]
    Buffer --> Handler["Read Handler"]
    Handler --> Decision{{"Bytes Consumed?"}}
    Decision -->|"Zero"| Retain["Retain And Compact Unconsumed Data"]
    Decision -->|"Some"| Advance["Advance Read Offset"]
    Decision -->|"All"| Drain["Reset Buffer Counters"]
    Retain --> ReadOp
    Advance --> Handler
    Drain --> ReadOp
    ReadOp --> Broken["EOF Or Non-Retryable Error"]
    Broken --> BrokenHandler["Broken Pipe Handler"]
```

When no read handler is installed, received data is discarded after the read completes. When a handler consumes only part of the buffer, the pipe advances its read offset and calls the handler again while data remains. When no data is consumed, the remaining bytes are moved to the beginning of the buffer so future reads cannot run past the available capacity.

The buffer grows by doubling when available capacity is exhausted. This permits messages larger than the initial buffer size, but applications should still consume data promptly to limit memory growth.

## Writing and Back-Pressure

`ILibProcessPipe_Pipe_Write()` and `ILibProcessPipe_Process_WriteStdIn()` send bytes to a pipe. The implementation attempts an immediate operating-system write first:

- A complete write returns `ILibTransport_DoneState_COMPLETE`.
- A partial or temporarily blocked write is queued and returns `ILibTransport_DoneState_INCOMPLETE`.
- A non-retryable error invokes the broken-pipe handler and returns `ILibTransport_DoneState_ERROR`.

On POSIX systems, nonblocking descriptors return `EAGAIN` or `EWOULDBLOCK` when the write must be deferred. On Windows, overlapped writes are tracked by an event and completed by `ILibProcessPipe_Process_WindowsWriteHandler()`.

Queued data is represented by `ILibProcessPipe_WriteData`. If the caller marks the input memory as user-owned, the module copies it into chain-owned storage. Otherwise, the queue retains the supplied pointer and its declared ownership mode. Queued records are destroyed when written or when the pipe is freed.

`ILibProcessPipe_Process_SetWriteHandler()` and the send-completion callback allow an application to resume production after queued input has drained. `ILibProcessPipe_Process_CloseStdIn()` closes the child-facing input stream, which is useful for signaling end-of-input to programs that wait for EOF.

## Pause and Resume Behavior

`ILibProcessPipe_Pipe_Pause()` stops active read processing. On POSIX, it removes the pipe from the manager's active list. On Windows, it either resets a reader-thread resume event or pauses the overlapped callback path.

`ILibProcessPipe_Pipe_Resume()` and `ILibProcessPipe_Pipe_ResumeEx()` re-enable reading. Buffered bytes are processed before new data is requested. This makes pause and resume suitable for application-level back-pressure, protocol framing, and temporary suspension while a consumer catches up.

```mermaid
stateDiagram-v2
    [*] --> Active
    Active --> Paused: Pause pipe
    Paused --> Active: Resume pipe
    Active --> Draining: Read callback consumes data
    Draining --> Active: Buffer remains usable
    Draining --> Paused: Callback pauses pipe
    Active --> Broken: EOF or broken pipe
    Paused --> Broken: Underlying endpoint closes
    Broken --> [*]
```

## Platform-Specific I/O

### POSIX Systems

POSIX pipes are created with `pipe()` and configured as nonblocking descriptors. The manager's `PreSelect` handler adds readable pipe descriptors to the chain's read set. Its `PostSelect` handler dispatches `ILibProcessPipe_Process_ReadHandler()` for descriptors reported as readable.

The manager keeps active pipes in a linked list. A broken pipe is marked for removal during read processing, and the list node is removed safely during the manager's select-cycle traversal. The `Query` handler returns pipe metadata for diagnostics.

POSIX process creation also supports:

- UID changes before execution when a non-default UID is supplied.
- Optional session creation through `setsid()`.
- Environment replacement through `execve()`.
- Terminal mode configuration through `termios` for pseudo-terminal launches.
- Graceful termination with `SIGTERM`, followed by `SIGKILL` after a 500-millisecond wait.

### Windows

Windows pipes use named-pipe endpoints and event-based or overlapped I/O. The implementation duplicates selected handles to prevent unintended inheritance, assigns child standard handles through `STARTUPINFO`, and closes the parent-side endpoints after process creation.

Overlapped reads use `_OVERLAPPED` records and chain wait handles. If a pipe does not support overlapped I/O, a background reader thread uses a resume event and invokes the same consumption model. Overlapped writes use a second structure, `mwOverlapped`, and a queued completion handler.

Windows process exit is observed through the process handle. If output is paused while unread bytes remain, exit handling defers final process notification until the buffered output can be handled.

## Public Operation Groups

### Manager Operations

- `ILibProcessPipe_Manager_Create()` creates and registers a manager.
- `ILibProcessPipe_Manager_OnDestroy()` releases manager-owned active-pipe state.
- `ILibProcessPipe_Manager_SpawnProcessEx4()` creates an attached or detached process.

### Process Operations

- `ILibProcessPipe_Process_GetStdIn()`, where declared by the public interface, exposes standard input.
- `ILibProcessPipe_Process_GetStdOut()` and `ILibProcessPipe_Process_GetStdErr()` expose output streams.
- `ILibProcessPipe_Process_AddHandlers()` installs stream and exit callbacks.
- `ILibProcessPipe_Process_UpdateUserObject()` changes callback context after creation.
- `ILibProcessPipe_Process_ResetMetadata()` updates diagnostic labels.
- `ILibProcessPipe_Process_GetMetadata()` returns process metadata.
- `ILibProcessPipe_Process_WriteStdIn()` writes child input.
- `ILibProcessPipe_Process_CloseStdIn()` closes child input.
- `ILibProcessPipe_Process_SoftKill()` requests graceful termination before forcing termination.
- `ILibProcessPipe_Process_HardKill()` terminates and immediately destroys the process object.
- `ILibProcessPipe_Process_IsDetached()` identifies a process without attached streams.
- `ILibProcessPipe_Process_GetPID()` returns the process identifier.

### Pipe Operations

- `ILibProcessPipe_CreatePipe()` creates a new nonblocking or overlapped pipe.
- `ILibProcessPipe_Pipe_CreateFromExistingWithExtraMemory()` wraps an existing descriptor or handle.
- `ILibProcessPipe_Pipe_AddPipeReadHandler()` installs a generic read callback.
- `ILibProcessPipe_Process_StartPipeReaderEx()` starts buffered reading with a callback.
- `ILibProcessPipe_Pipe_Write()` queues or writes data.
- `ILibProcessPipe_Pipe_Close()` closes the write endpoint.
- `ILibProcessPipe_Pipe_SetBrokenPipeHandler()` installs failure handling.
- `ILibProcessPipe_Pipe_ResetMetadata()` changes diagnostic metadata.
- `ILibProcessPipe_Pipe_Pause()` and `ILibProcessPipe_Pipe_Resume()` control delivery.
- `ILibProcessPipe_Pipe_ReadEx()` and `ILibProcessPipe_Pipe_WriteEx()` provide Windows asynchronous operations with completion callbacks.

## Error Handling and Diagnostics

The module reports failures through return values, callbacks, and remote logging rather than through a separate exception mechanism. Important conditions include:

- Allocation failure, which follows the project's critical-exit policy.
- Process creation failure, which returns a null process object after releasing partially created pipes.
- Broken read or write endpoints, which invoke the configured broken-pipe callback.
- Temporary nonblocking I/O conditions, which preserve state for a later chain iteration.
- Invalid or already-freed objects, which are rejected by memory-canary checks in key lifecycle paths.

Metadata identifies chain wait handles and pipe sources in diagnostics. Process metadata is formatted with an exit suffix, while standard output and standard error receive distinct labels. The implementation writes verbose read and write diagnostics through `ILibRemoteLogging` at multiple verbosity levels.

## Ownership and Cleanup Rules

The module combines caller-owned and chain-owned memory. Callers should follow these rules:

1. Keep the manager's parent chain alive while process callbacks or pipe operations can run.
2. Treat a process object as invalid after hard kill, destruction, or a terminal broken-pipe path.
3. Use the declared `ILibTransport_MemoryOwnership` value consistently when writing.
4. Do not reuse a buffer whose ownership has been transferred until the write operation has completed or the ownership contract permits reuse.
5. Continue consuming output or explicitly pause it when application back-pressure is required.
6. Close standard input when the child must observe EOF.
7. Install broken-pipe and exit handlers before relying on asynchronous completion notifications.
8. Ensure callback code does not destroy the active process directly while its read or exit callback is still on the stack; the POSIX implementation already defers one such destruction path through the lifetime service.

## Typical Integration Sequence

The following pseudocode illustrates the intended control flow. Function names and callback signatures are representative of the implementation's public API.

```c
manager = ILibProcessPipe_Manager_Create(chain);
process = ILibProcessPipe_Manager_SpawnProcessEx4(
    manager,
    executable,
    arguments,
    spawnType,
    sessionId,
    environment,
    0);

ILibProcessPipe_Process_AddHandlers(
    process,
    bufferSize,
    onExit,
    onStdOut,
    onStdErr,
    onInputDrained,
    userObject);

ILibProcessPipe_Process_WriteStdIn(
    process,
    inputBuffer,
    inputLength,
    ILibTransport_MemoryOwnership_USER);

ILibProcessPipe_Process_CloseStdIn(process);
```

The chain then dispatches output, write completion, broken-pipe, and exit callbacks. The application owns protocol framing and decides when each read callback has consumed bytes.

## Design Considerations

- **Stream framing:** Pipes provide byte streams, not messages. The read callback must identify line, record, or protocol boundaries.
- **Output ordering:** Standard output and standard error have separate pipes and callbacks. Their relative ordering is not reconstructed by the module.
- **Back-pressure:** Returning zero consumed bytes retains data, while pausing removes the pipe from active processing or suspends its platform reader.
- **Interactive terminals:** Use terminal spawn mode when the child requires terminal semantics rather than ordinary redirected streams.
- **Termination safety:** POSIX soft kill intentionally allows a short graceful period before forceful termination, which is especially important for applications with platform permission state.
- **Detached processes:** Detached launches cannot be monitored through the attached standard-stream callbacks and should be managed according to the platform's process semantics.
- **Cross-platform behavior:** The public concepts are shared, but scheduling, handle inheritance, environment encoding, process identity, and completion timing differ between Windows and POSIX implementations.

## Summary

Microstack Processpipe is the process-execution and stream-transport layer for Microstack applications. Its manager integrates with `ILibChain`, its process object models child lifetime and callbacks, and its pipe objects provide buffered asynchronous I/O with platform-specific implementations. Together these pieces let higher-level components launch commands, exchange data, apply back-pressure, observe output, and clean up reliably without embedding operating-system process logic in every caller.
