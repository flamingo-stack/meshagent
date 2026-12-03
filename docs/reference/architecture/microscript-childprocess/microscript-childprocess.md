# Microscript Childprocess

The Microscript Childprocess module exposes operating-system process execution to the Duktape-based Microscript runtime. It adapts the native `ILibProcessPipe` process manager to JavaScript objects, event emitters, and readable and writable streams. A spawned process is represented by a JavaScript child-process object with process identity, lifecycle events, standard streams, termination controls, and optional waiting behavior.

The implementation is in `microscript/ILibDuktape_ChildProcess.c`. Its two principal native data structures are `ILibDuktape_ChildProcess_SubProcess`, which binds a Duktape object to a native process and its streams, and the platform-specific `winsize` structure used for pseudo-terminal sizing on POSIX systems.

## Responsibilities

The Microscript Childprocess module is responsible for:

- Registering the `child_process` module with the Duktape module search system.
- Creating a native `ILibProcessPipe_Manager` for each JavaScript child-process module instance.
- Spawning executables with argument arrays, environment variables, spawn flags, user identity, and detached-process behavior.
- Bridging native standard input, standard output, and standard error pipes to Microscript streams.
- Translating process termination into the `exit` event and exit code.
- Providing `kill()`, `waitExit()`, and, for POSIX pseudo-terminals, `tcsetsize()`.
- Cleaning up native handlers, Duktape back references, signal listeners, and manager chain links.

## Architecture Overview

The module is an adapter layer rather than a process implementation. `ILibProcessPipe` owns operating-system process and pipe details, while the Microscript layer owns JavaScript object lifetime, event dispatch, and stream presentation.

```mermaid
flowchart LR
    Runtime["Duktape Runtime"] --> Module["child_process Module"]
    Module --> Manager["ILibProcessPipe Manager"]
    Manager --> Process["Native Child Process"]
    Process --> Stdout["Native stdout Pipe"]
    Process --> Stderr["Native stderr Pipe"]
    Process --> Stdin["Native stdin Pipe"]
    Stdout --> ReadableOut["Readable Stream"]
    Stderr --> ReadableErr["Readable Stream"]
    WritableIn["Writable Stream"] --> Stdin
    Process --> Events["EventEmitter exit and error"]
    Manager --> Chain["ILib Chain"]
```

## Module Registration

`ILibDuktape_ChildProcess_Init()` registers a module-search handler under the name `child_process`. When a script requires that name, the handler invokes `ILibDuktape_ChildProcess_PUSH()`.

The module factory creates a JavaScript object with:

- A native process manager stored as an internal pointer property.
- A manager finalizer that removes the manager from its parent chain.
- The `execFile()` process-spawn method.
- The internal `_execve()` replacement method.
- The `SpawnTypes` constants.
- Native terminal flag tables exposed through the module search mechanism.

The manager is attached to the Duktape chain, allowing process activity and asynchronous pipe events to share the runtime event loop.

## Process Object Model

`ILibDuktape_ChildProcess_SpawnedProcess_PUSH()` creates the JavaScript object returned by `execFile()`. The object is identified as `childProcess.subProcess` and contains a native `ILibDuktape_ChildProcess_SubProcess` buffer.

The native subprocess record contains:

| Field | Purpose |
| --- | --- |
| `ctx` | Duktape context used for callbacks and object access. |
| `subProcess` | Stable heap reference to the JavaScript child object. |
| `chain` | Parent ILib chain used for continuation and cleanup. |
| `childProcess` | Native `ILibProcessPipe_Process` handle. |
| `stdOut` | Native readable-stream bridge for standard output. |
| `stdErr` | Native readable-stream bridge for standard error. |
| `stdIn` | Native writable-stream bridge for standard input. |
| `exitCode` | Exit status captured during process termination. |
| `dispatchFlags` | Windows-only dispatch state. |

The JavaScript object exposes the following public members:

| Member | Description |
| --- | --- |
| `pid` | Read-only operating-system process identifier. |
| `stdin` | Read-only writable stream, when the process is attached. |
| `stdout` | Read-only readable stream, when the process is attached. |
| `stderr` | Read-only readable stream, when the process is attached. |
| `kill()` | Requests process termination. |
| `waitExit(timeout)` | Suspends the current chain continuation until process-related activity occurs or the timeout expires. |
| `tcsetsize(rows, columns)` | POSIX-only pseudo-terminal sizing method. |
| `descriptorMetadata` | Setter-backed metadata used by the native process-pipe layer. |
| `exit` | Event emitted with the exit code and a currently unused signal value. |
| `error` | Event type reserved for process errors. |

Detached processes do not receive the standard stream objects. They still receive process identity, lifecycle events, and the termination methods supported by the native process handle.

## Spawn API

### `execFile()`

The native entry point is `ILibDuktape_ChildProcess_execFile()`. It accepts a target path followed by optional arrays, option objects, and a callback. The implementation limits the total argument count to 32 and limits an argument array to 255 entries.

A typical invocation has this shape:

```javascript
const child = child_process.execFile(
    "/usr/bin/example",
    ["--mode", "ตรวจ"],
    {
        env: { MODE: "test" },
        detached: false,
        type: child_process.SpawnTypes.DEFAULT
    },
    function onExit(code, signal) {
        console.log("child exited", code, signal);
    }
);
```

The implementation recognizes these argument forms:

- **String:** The executable target is read from the first string argument.
- **Array:** The array becomes the native argument vector.
- **Function:** The function is retained as a one-time `exit` listener.
- **Object:** The object is interpreted as spawn options.

The supported implementation-level options are:

| Option | Behavior |
| --- | --- |
| `type` | Selects the native spawn type. Defaults to `SpawnTypes.DEFAULT`. |
| `uid` | Supplies a user identifier to the native spawn layer. On Windows, a user spawn type is promoted to the specified-user variant when this value is nonnegative. |
| `detached` | Adds the POSIX detached flag. The native layer also receives this flag on Windows, where platform behavior is determined by `ILibProcessPipe`. |
| `env` | Converts own enumerable properties into native key-value pairs. For POSIX terminal spawns, `TERM` is supplied as `xterm-256color` if terminal mode is selected. |

The source documentation also mentions current working directory and timeout options. The shown implementation does not read `cwd` or `timeout` in `execFile()`. Waiting is exposed separately through `waitExit(timeout)`.

### Spawn Types

The module publishes the following constants:

| Constant | Value | Meaning |
| --- | ---: | --- |
| `DEFAULT` | 0 | Default process creation mode. |
| `USER` | 1 | User-oriented creation mode. |
| `WINLOGON` | 2 | Windows logon-oriented creation mode. |
| `TERM` | 3 | Terminal or pseudo-terminal creation mode. |
| `DETACHED` | 4 | Detached-process flag. |

These values are passed to the native process-pipe manager and should be treated as implementation constants rather than portable operating-system semantics.

### `_execve()`

`ILibDuktape_ChildProcess_execve()` exposes a lower-level replacement for the process image. It accepts a path, an argument array, and an options object containing `env`. If the environment is omitted, it calls the JavaScript `_execve` path again with `process.env` attached.

On POSIX systems, the implementation can close open descriptors above standard input, output, and error before calling `execve()`. This behavior is enabled by default and can be disabled with `close: false`. The call does not return on success. On failure, the method raises a Duktape error containing the native error status.

On Windows, the implementation converts UTF-8 strings to wide strings and calls `_wexecve()`. A successful replacement exits the current process context after the new image has been installed.

## Stream Data Flow

The native process manager delivers output through callbacks installed by `ILibProcessPipe_Process_AddHandlers()`.

```mermaid
sequenceDiagram
    participant Script as Microscript Script
    participant Child as Child Process Object
    participant Pipe as ILibProcessPipe
    participant Native as Operating System Process
    participant Out as stdout Readable Stream
    participant In as stdin Writable Stream

    Script->>Child: execFile(target, args, options)
    Child->>Pipe: SpawnProcessEx4()
    Pipe->>Native: Create process and pipes
    Native-->>Pipe: stdout bytes
    Pipe-->>Out: WriteData(bytes)
    Out-->>Script: Readable stream data
    Script->>In: write(bytes)
    In->>Pipe: WriteStdIn(bytes)
    Pipe->>Native: Deliver stdin bytes
    Script->>In: end()
    In->>Pipe: CloseStdIn()
```

### Standard Output And Error

The native stdout and stderr callbacks forward all received bytes to their corresponding readable stream and report the entire buffer as consumed. The stream pause and resume callbacks map back to native pipe pause and resume operations:

- Pausing `stdout` pauses the native stdout pipe.
- Resuming `stdout` resumes the native stdout pipe.
- Pausing `stderr` pauses the native stderr pipe.
- Resuming `stderr` resumes the native stderr pipe.

This provides backpressure at the native pipe boundary instead of merely suppressing delivery to JavaScript.

### Standard Input

The writable stream write handler calls `ILibProcessPipe_Process_WriteStdIn()`. The native layer retains or consumes the buffer according to its memory-ownership contract. When the stream ends, the end handler calls `ILibProcessPipe_Process_CloseStdIn()`.

When the native process-pipe layer reports that more input can be accepted, the send-ready callback marks the JavaScript writable stream ready. A destroyed or invalid native process causes writes to return a transport error.

## Lifecycle And Exit Handling

The normal attached-process lifecycle is:

```mermaid
flowchart TD
    Create["Create Child Object"] --> Attach["Attach Native Pipe Handlers"]
    Attach --> Running["Process Running"]
    Running --> Output["Forward stdout and stderr"]
    Running --> Input["Accept stdin writes"]
    Running --> Terminate["Native Process Terminates"]
    Terminate --> Capture["Capture Exit Code"]
    Capture --> Emit["Emit exit Event"]
    Emit --> Unlink["Remove Stream Back References"]
    Unlink --> Reclaim["Allow Object and Native State Reclamation"]
    Running --> Kill["kill()"]
    Kill --> Terminate
```

`ILibDuktape_ChildProcess_SubProcess_ExitHandler()` performs the common termination work:

1. Stores the exit code.
2. Clears the native process pointer.
3. Removes the POSIX `SIGCHLD` listener when one was installed.
4. Ends a pending ILib chain continuation when `waitExit()` requested one.
5. Emits `exit` with the exit code and a null signal value.
6. Deletes `parent` back references from `stdin`, `stdout`, and `stderr`.

The callback checks native memory canaries before dereferencing the subprocess record. This protects asynchronous callbacks from acting on an already-released native object.

### POSIX Signal Handling

On POSIX systems, each spawned process installs a `SIGCHLD` listener on the runtime process object. The listener compares the reported PID with the child PID. For a match, it removes itself and follows one of two paths:

- A detached child emits `exit` directly because it has no stream objects to complete.
- An attached child invokes the normal subprocess exit handler, then removes stream back references.

The native process pointer is destroyed after the JavaScript references are removed. This ordering prevents the signal callback from retaining stale process state.

### Windows Completion

On Windows, `waitExit()` obtains native wait handles from `ILibProcessPipe_Process_GetWaitHandles()` and passes them to the ILib chain continuation. The finalizer also removes process handlers before invoking `kill()`.

## Termination And Waiting

### `kill()`

`ILibDuktape_ChildProcess_Kill()` retrieves the native process handle from the child object. During normal runtime it requests a soft kill. During Duktape shutdown it requests a hard kill so that process cleanup does not depend on normal event-loop progress.

Calling `kill()` on an already-cleared process handle is a no-op.

### `waitExit(timeout)`

`waitExit()` integrates process waiting with the ILib chain rather than blocking an operating-system thread. It validates that:

- The chain is not already being destroyed.
- The child-process manager is still linked into the chain.
- No incompatible chain continuation is already active.

The optional numeric timeout defaults to `-1`. The continuation waits on the base timer, child-process manager, and, on POSIX, the process signal listener. Windows additionally supplies process wait handles.

The method reports errors for an existing wait, a chain that is exiting, or an empty wait set. If the chain is already in a non-continuing state, the child is marked so that exit handling can terminate the continuation cleanly.

## Pseudo-Terminal Support

When a POSIX process was created with a pseudo-terminal, the child object exposes a read-only `pty` descriptor and the `tcsetsize(rows, columns)` method. The method fills a native `winsize` structure and applies it with `TIOCSWINSZ` through `ioctl()`.

The operation raises an error if the ioctl call fails. The method is not compiled on Windows.

## Metadata And Diagnostics

The child object has a setter-backed `descriptorMetadata` property. When set, the setter combines the native process metadata with the supplied descriptor value and resets the native metadata. This allows lower-level diagnostics to identify both the child process and a logical descriptor.

If finalizer diagnostics are enabled through `g_displayFinalizerMessages`, the module records debug messages on stream objects and prints process creation, input, and metadata updates. These diagnostics are intended for troubleshooting object lifetime and finalizer behavior, not application-level logging.

## Memory And Reference Management

The module uses a deliberate reference pattern because native callbacks can outlive the JavaScript call that created them:

- The native subprocess record stores a Duktape heap reference to the child object.
- Stream objects store a `parent` reference while the process is active.
- The process finalizer removes native handlers and invokes `kill()`.
- Exit handling removes stream-to-parent references after emitting `exit`.
- The manager finalizer removes the process manager from its parent chain.
- POSIX signal callbacks remove their own listener and clear their child association.

This arrangement keeps callback targets alive while native activity is possible and breaks cycles after process termination.

## Error And Edge Cases

The implementation can raise errors for:

- More than 32 `execFile()` parameters.
- Argument arrays longer than 255 entries.
- Failure to create the native process.
- Waiting while the chain is exiting.
- Calling `waitExit()` while another wait is active.
- Waiting on an empty continuation set.
- Calling `_execve()` without a usable environment.
- Native `execve()` or `_wexecve()` failure.
- Failed POSIX pseudo-terminal sizing.

Process output handlers silently stop when their native subprocess record fails the memory-canary check. This is intentional defensive behavior for asynchronous teardown.

## Security And Operational Considerations

`execFile()` executes the supplied target with the supplied arguments and environment. Callers should validate executable paths and user-controlled arguments before passing them into the module. Environment objects can alter subprocess behavior and should be constructed from an explicit allowlist when scripts process untrusted input.

The `uid`, detached, terminal, and descriptor-closing options affect process isolation and inherited resources. Platform behavior differs between POSIX and Windows, so scripts should avoid assuming that a numeric spawn type has identical effects on every host.

`waitExit()` is an event-loop continuation, but it still holds the current script flow until the process event or timeout is observed. Scripts should use a finite timeout when a child can become unresponsive.

## Related Native Components

The Microscript Childprocess module is assembled from these neighboring runtime layers:

- `microstack-processpipe` owns process creation, process identifiers, native pipes, pause and resume, wait handles, termination, and native callbacks.
- `microscript-readablestream` supplies the stdout and stderr readable-stream representation and its backpressure hooks.
- `microscript-writablestream` supplies the stdin writable-stream representation and its write and end callbacks.
- `microscript-eventemitter` supplies `exit` and `error` event registration and dispatch.
- `microscript-scriptcontainer` supplies the surrounding Duktape and ILib chain runtime in which the module is registered and executed.
- `microscript-duktape` supplies the Duktape context and object, buffer, pointer, and finalizer operations used by the adapter.

## Maintenance Guide

Changes to this module should preserve the following invariants:

1. Every native callback must validate the subprocess record before use.
2. Stream pause and resume must remain paired with native pipe flow control.
3. Exit handling must clear the native process pointer before callbacks can re-enter JavaScript.
4. POSIX `SIGCHLD` listeners must be removed for the matching child.
5. Stream parent references must be removed after termination to avoid retained Duktape objects.
6. Manager and process finalizers must remain safe during normal execution and runtime shutdown.
7. Platform-specific process and terminal behavior must remain guarded by the appropriate compile-time conditions.

The two core native structures documented here are `ILibDuktape_ChildProcess_SubProcess` and `winsize`; most behavioral changes occur in the callbacks and exported Duktape methods surrounding those structures.
