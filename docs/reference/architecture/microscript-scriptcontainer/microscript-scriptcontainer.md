# Microscript Scriptcontainer

The Microscript Scriptcontainer module embeds a Duktape JavaScript runtime inside MeshAgent and exposes a controlled, Node.js-like execution environment to JavaScript code. It manages engine creation, module registration, process and operating-system polyfills, execution timeouts, stream-backed standard I/O, security restrictions, and communication between a host container and an isolated or non-isolated child container.

The implementation is centered in `microscript/ILibDuktape_ScriptContainer.c` and its public declarations in `microscript/ILibDuktape_ScriptContainer.h`.

## Purpose and Responsibilities

Microscript Scriptcontainer provides the native boundary between MeshAgent and embedded JavaScript. Its responsibilities are to:

- Create and configure Duktape heaps with MeshAgent memory callbacks.
- Initialize the event loop, module loader, datastore integration, polyfills, and optional native modules.
- Expose `process`, `os`, and `PAC` functionality to scripts.
- Run JavaScript from strings, files, or embedded executable payloads.
- Enforce security flags that selectively disable networking, filesystem access, process spawning, native marshaling, debugger access, or MeshAgent access.
- Host scripts in a separate process when stronger isolation is requested.
- Host scripts in a worker thread and a second event-loop chain when process isolation is disabled.
- Exchange framed JSON commands and results between master and slave runtimes.
- Forward standard input, standard output, standard error, logging, exit, and error events.
- Terminate script execution after a configured timeout and clean up native resources safely.

## Architecture Overview

The module has two runtime roles. A master container is created by application code and controls a child runtime. The child can be a separate executable process or a non-isolated worker thread. In both modes, commands are represented as JSON and are dispatched through the MicroStack event loop.

```mermaid
flowchart LR
    Host["MeshAgent Host"] --> Master["ScriptContainer Master"]
    Master --> Engine["Duktape Context"]
    Master --> Modules["Module and Polyfill Setup"]
    Master --> Transport["Framed JSON Transport"]
    Transport --> Child["ScriptContainer Slave"]
    Child --> ChildEngine["Duktape Context"]
    Child --> Streams["stdin, stdout, stderr"]
    Child --> Transport
    Master --> Events["ready, data, error, exit Events"]
```

### Runtime Modes

| Mode | Master-to-child boundary | Main use | Communication path |
| --- | --- | --- | --- |
| Process-isolated | Operating-system process | Restrict failures and native access to a child process | `ILibProcessPipe` pipes with a four-byte length prefix |
| Non-isolated | Worker thread and separate MicroStack chain | Lower overhead execution where process isolation is not required | In-memory command objects dispatched with `Duktape_RunOnEventLoopEx` |
| Slave entry point | Existing standard input | Child executable startup | `ILibDuktape_ScriptContainer_StartSlave` reads framed commands |

The master chooses process isolation through the `processIsolation` option passed to `ScriptContainer.Create`. Process isolation is enabled by default. When it is disabled, the master starts `ILibDuktape_ScriptContainer_NonIsolatedWorker`, which creates a peer chain and slave context instead of spawning another executable.

## Engine Initialization

### Settings Model

`SCRIPT_ENGINE_SETTINGS` groups the inputs required to construct an engine:

- `chain`: the MicroStack event-loop chain used by the context.
- `securityFlags`: the effective `SCRIPT_ENGINE_SECURITY_FLAGS` bit mask.
- `executionTimeout`: the timeout in milliseconds used by the lifetime timer.
- `db`: the optional `ILibSimpleDataStore` used by the module loader and datastore integration.
- `exitHandler` and `exitUserObject`: application cleanup callbacks.
- `nExeptionHandler` and `nExceptionUserObject`: native uncaught-exception handling.
- `exePath` and `pipeManager`: executable and pipe information needed by a master container.
- `coreDumpLocation`: the configured native crash-dump location.
- `argList`: copied command-line arguments exposed through `process.argv`.

`ILibDuktape_ScriptContainer_GetSettings` snapshots these values from the Duktape heap and `ILibDuktape_ScriptContainer_FreeSettings` releases the copied strings and argument list. `ILibDuktape_ScriptContainer_InitializeJavaScriptEngineEx2` reconstructs a context from this snapshot.

### Heap and Memory Management

`ILibDuktape_ScriptContainer_InitializeJavaScriptEngine_minimal` creates a Duktape heap with custom allocation callbacks. The callbacks allocate through MeshAgent smart allocation helpers, track total allocation volume, preserve allocator ownership metadata, securely clear memory before release, and terminate through the MeshAgent critical-exit path when Duktape reports a fatal error.

The full initialization path, `ILibDuktape_ScriptContainer_InitializeJavaScriptEngineEx3`, then:

1. Creates a chain when the caller does not provide one.
2. Stores security, timeout, datastore, executable, and pipe settings in the heap stash.
3. Initializes module search and datastore support.
4. Adds permitted native modules.
5. Installs common polyfills and stream implementations.
6. Registers `PAC`, `os`, and `process`.
7. Installs an optional execution-timeout timer.
8. Adds the POSIX `SIGTERM` handler that stops the associated chain.

```mermaid
flowchart TD
    Start["Create Minimal Duktape Heap"] --> Settings["Store Engine Settings"]
    Settings --> Loader["Initialize Module Loader and Datastore"]
    Loader --> Permissions{{"Security Flags Permit Module?"}}
    Permissions -->|"yes"| Native["Register Native Module"]
    Permissions -->|"no"| Skip["Skip Restricted Module"]
    Native --> Polyfills["Register Polyfills, Streams, PAC, os, and process"]
    Skip --> Polyfills
    Polyfills --> Timeout{{"Timeout Configured?"}}
    Timeout -->|"yes"| Timer["Schedule Execution Timeout"]
    Timeout -->|"no"| Ready["Return Ready Context"]
    Timer --> Ready
```

## Security Model

The public security flags are declared in `SCRIPT_ENGINE_SECURITY_FLAGS`:

| Flag | Effect |
| --- | --- |
| `SCRIPT_ENGINE_NO_DEBUGGER` | Prevents debugger use according to `ILibDuktape_ScriptContainer_DebuggingOK`. |
| `SCRIPT_ENGINE_NO_MESH_AGENT_ACCESS` | Prevents access to the MeshAgent host object. |
| `SCRIPT_ENGINE_NO_GENERIC_MARSHAL_ACCESS` | Omits `_GenericMarshal`. |
| `SCRIPT_ENGINE_NO_PROCESS_SPAWNING` | Omits `child_process` support. |
| `SCRIPT_ENGINE_NO_FILE_SYSTEM_ACCESS` | Omits `fs` support. |
| `SCRIPT_ENGINE_NO_NETWORK_ACCESS` | Omits WebRTC, network, datagram, and HTTP support. |

The initialization routine always installs lower-risk runtime facilities such as hashing, encryption streams, event emitters, memory streams, network monitoring, compressed streams, and JavaScript polyfills. Restricted facilities are registered only when their corresponding denial flag is absent.

A process-isolated child automatically receives `SCRIPT_ENGINE_NO_MESH_AGENT_ACCESS` in addition to the requested child security flags. The public `ContainerPermissions` enumeration maps the JavaScript-facing permission names to these native flags.

## Master and Slave Containers

### Master Container

`ILibDuktape_ScriptContainer_Master` stores the master Duktape context, event emitter, child process handle, event-loop references, peer context references, and child security flags. The master-facing `ScriptContainer` object exposes:

- `Create`: create a child container.
- `ExecuteString`: send JavaScript source to the child.
- `ExecuteScript`: reserved entry point for script execution.
- `send`: send an out-of-band JSON-compatible value.
- `addModule`: transfer a module name and source to the child.
- `exit` and `exit2`: request child termination, with `exit2` also performing a soft process kill.
- `ready`, `data`, `error`, and `exit` events.

When a process-isolated child is used, the master spawns the current executable with the `--slave` argument, attaches pipe handlers, and sends an initialization command. When a non-isolated child is used, the master creates a peer chain and starts the worker thread.

### Slave Container

`ILibDuktape_ScriptContainer_Slave` stores the slave context, event emitter, chain, exit code, and a flag controlling whether an exit response is returned. `ILibDuktape_ScriptContainer_StartSlave` attaches standard input to an `ILibProcessPipe` reader and starts the slave chain.

The slave accepts initialization, module-addition, execution, data-send, and exit commands. It creates the actual JavaScript engine only after receiving `SCRIPT_ENGINE_COMMAND_INIT`; executing source before initialization produces an error response.

## Command and Transport Protocol

The command enum defines the control messages used between master and slave:

| Command | Value | Meaning |
| --- | ---: | --- |
| `SCRIPT_ENGINE_COMMAND_INIT` | `0x01` | Create or configure the slave engine. |
| `SCRIPT_ENGINE_COMMAND_EXEC` | `0x02` | Execute source or a supplied payload. |
| `SCRIPT_ENGINE_COMMAND_ADD_MODULE` | `0x04` | Add a module to the slave module loader. |
| `SCRIPT_ENGINE_COMMAND_SEND_JSON` | `0x10` | Deliver an out-of-band JSON value. |
| `SCRIPT_ENGINE_COMMAND_QUERY` | `0x20` | Reserved query operation. |
| `SCRIPT_ENGINE_COMMAND_SET` | `0x21` | Reserved set operation. |
| `SCRIPT_ENGINE_COMMAND_ERROR` | `0x40` | Report an execution or initialization error. |
| `SCRIPT_ENGINE_COMMAND_EXIT` | `0x80` | Shut down the slave. |
| `SCRIPT_ENGINE_COMMAND_LOG` | `0xFF` | Forward a log record. |

Process-isolated messages use a four-byte native length prefix followed by a JSON document. `ILibDuktape_ScriptContainer_Slave_ProcessCommands` decodes the document, dispatches the command, and sends a framed response. Execution callbacks are correlated with a sequence number. The master stores callback heap pointers in a native pointer table until the response arrives, then removes the pointer and invokes the callback with either a success value or an error.

```mermaid
sequenceDiagram
    participant App as "Host Script"
    participant Master as "Master Container"
    participant Pipe as "Process Pipe"
    participant Slave as "Slave Container"
    participant Duktape as "Slave Duktape"

    App->>Master: ExecuteString(source, callback)
    Master->>Master: Encode command and sequence
    Master->>Pipe: Length prefix plus JSON
    Pipe->>Slave: Read framed command
    Slave->>Duktape: Compile and execute source
    Duktape->>Slave: Result or exception
    Slave->>Pipe: Length prefix plus response
    Pipe->>Master: Read response
    Master->>App: Invoke callback or emit error
```

Non-isolated mode preserves the same logical commands but passes them as `ILibDuktape_ScriptContainer_NonIsolated_Command` objects between the two event loops. This avoids pipe framing while retaining master/slave lifecycle and event semantics.

## Process Polyfill

`ILibDuktape_ScriptContainer_Process_Init` creates the global `process` object and exposes platform-independent and platform-specific behavior:

- `env`: reads the current environment.
- `cwd()` and `chdir(path)`: query and change the working directory.
- `setenv(name, value)`: set or remove an environment variable.
- `pid`, `platform`, `argv0`, `argv`, and `_argv`.
- `exit(code)` and `_exit(code)`, with deferred heap destruction for the normal exit path.
- `kill(pid, signal)`: terminate a process on Windows or send a POSIX signal.
- `stdin`, `stdout`, and `stderr`: lazily created stream objects.
- `coreDumpLocation`: configure native crash-dump behavior.
- POSIX `rlimit` access and the `RLIMITS` enumeration.
- Signal events such as `SIGTERM` and `SIGCHLD`.
- `uncaughtException`, `exit`, and `exitting` lifecycle events.
- `_SemaphoreTracking` for native semaphore diagnostics.

On POSIX systems, signal handlers write compact signal records to a nonblocking pipe. The event loop consumes those records and schedules JavaScript callbacks with `setImmediate`, preventing JavaScript execution from occurring directly inside a signal handler. `SIGCHLD` additionally waits for the child and supplies status, process ID, and user ID information.

Standard input is implemented as a readable stream. Windows uses a worker thread and APC dispatch to transfer input to the Duktape thread. POSIX uses descriptor events and reads from file descriptor zero. Standard output and standard error are writable streams that write to the native process handles.

## Operating-System Polyfill

`ILibDuktape_ScriptContainer_OS_Init` registers the `os` module. The native portion provides:

- `EOL`: platform-specific line ending.
- `arch()`: normalized architecture such as `ia32`, `x64`, `arm`, `arm64`, `mips`, or `mipsel`.
- `platform()`: `win32`, `darwin`, `freebsd`, or `linux`.
- `endianness()`: `LE` or `BE`.
- `networkInterfaces()`: addresses, families, netmasks, gateways, MAC addresses, status, and interface type where supported.
- `hostname()`.
- `tmpdir()`.

The embedded JavaScript supplement adds platform-specific helpers including DNS suffix discovery, ARP-cache access, default gateway discovery, operating-system naming, uptime, and DNS support. Windows uses native registry and IP helper APIs where appropriate. Linux reads procfs files, and macOS and FreeBSD use shell utilities through the child-process integration.

## Proxy Auto-Configuration Support

The `PAC` module supports proxy auto-configuration workflows:

- `PAC.Create(wpadScript)`: creates a minimal Duktape context, evaluates the supplied WPAD script, and returns a proxy-resolution function.
- `PAC.Find()`: resolves the `wpad` name through the runtime resolver.

The PAC implementation supplies helper functions for hostname matching, DNS resolution, subnet checks, plain-host checks, and local-domain matching. A direct result returns `null`; proxy results return the selected proxy value.

## Script Loading and Embedded JavaScript

The module supports three source-loading paths:

1. `ILibDuktape_ScriptContainer_CompileJavaScriptEx` compiles an in-memory payload, optionally associating a filename for diagnostics and debugger support.
2. `ILibDuktape_ScriptContainer_CompileJavaScript_FromFile` compiles source from a path.
3. `ILibDuktape_ScriptContainer_CheckEmbedded` and `ILibDuktape_ScriptContainer_CheckEmbeddedEx` inspect the running executable for an embedded JavaScript payload identified by `exeJavaScriptGuid`.

Embedded payload detection is platform-aware. Windows examines PE metadata, while POSIX targets inspect the trailing executable data. The executable hash is also incorporated into the crash identity, allowing failures from distinct packaged binaries to be distinguished.

`ILibDuktape_ScriptContainer_ExecuteByteCode` invokes compiled bytecode with a protected call and reports success or failure through its integer return value.

## Lifecycle and Failure Handling

```mermaid
flowchart TD
    Create["Create Container"] --> Init["Send Initialization"]
    Init --> Ready["Receive Ready"]
    Ready --> Execute["Execute Source or File"]
    Execute --> Result{{"Execution Succeeded?"}}
    Result -->|"yes"| Callback["Invoke Callback or Emit Data"]
    Result -->|"no"| Error["Emit Error or Return Error Response"]
    Callback --> More{{"More Work?"}}
    Error --> More
    More -->|"yes"| Execute
    More -->|"no"| Exit["Request Exit"]
    Exit --> Cleanup["Destroy Heap, Pipes, Chain, and Child"]
    Timeout["Execution Timeout"] --> Cleanup
    Broken["Broken Pipe"] --> Cleanup
```

Execution timeouts are scheduled through the chain lifetime manager. When a timeout fires, the module logs the event, sets the process exit code to `5`, and safely destroys the Duktape heap unless shutdown is already in progress. Heap finalizers remove the timeout and invoke configured exit handlers.

A broken slave pipe stops the slave chain. Master-side finalization removes process handlers, soft-kills a child process, or sends a no-response exit command to a peer chain. Exit callbacks are emitted on the master with the child exit code. The slave heap-destroyed callback records the exit code and stops the slave chain unless a restart marker is present.

## Component Responsibilities

The core components supplied by `ILibDuktape_ScriptContainer.c` and `ILibDuktape_ScriptContainer.h` have the following responsibilities:

- `ILibDuktape_Process_StdIn_Data`: buffers standard input and carries platform-specific reader state.
- `ILibDuktape_ScriptContainer_Master`: owns master context, child process or peer-chain references, and security state.
- `ILibDuktape_ScriptContainer_NonIsolated_Command`: transports JSON commands between non-isolated event loops.
- `ILibDuktape_ScriptContainer_Slave`: owns slave context, lifecycle state, and exit behavior.
- `ILibDuktape_WritableStream` and `ILibDuktape_readableStream`: represent stream state used by process standard I/O.
- `SCRIPT_ENGINE_SETTINGS`: captures portable engine initialization and cleanup configuration.
- `ifaddrs`, `sockaddr`, `sockaddr_in`, `sockaddr_ll`, `rlimit`, `sigaction`, and `utsname`: platform data structures used for interface enumeration, sockets, resource limits, signals, and architecture discovery.

## Integration Boundaries

Microscript Scriptcontainer assembles several native subsystems at runtime:

- Duktape supplies the JavaScript heap, compiler, protected calls, and execution context.
- MicroStack parsers, chains, lifetime timers, process pipes, and remote logging supply event-loop scheduling and native transport.
- Microscript event emitters provide JavaScript event semantics.
- Microscript stream modules provide readable, writable, memory, compressed, encryption, and HTTP-compatible stream behavior.
- Microscript networking, datagram, WebRTC, filesystem, child-process, generic-marshaling, datastore, debugger, and cryptographic modules are conditionally exposed according to security flags.

The module therefore acts as an assembly point rather than an independent application service. Its observable behavior depends on the capabilities selected during initialization and on the event-loop and pipe objects supplied by the host.

## Operational Considerations

- Treat `SCRIPT_ENGINE_NO_*` flags as deny capabilities: a module is omitted when its corresponding restriction is set.
- Use process isolation when untrusted or failure-prone scripts must not share process state with the host.
- Set an execution timeout for scripts that must be bounded; `0` means no timer is installed.
- Consume `ready` before sending execution work to a newly created child container.
- Use `send` and the `data` event for out-of-band JSON values rather than relying on script return values.
- Ensure callbacks and event handlers tolerate child exit, broken pipes, timeout termination, and malformed command responses.
- Remember that operating-system support differs: network interface details, resource limits, signal handling, temporary directories, and OS discovery vary by Windows, Linux, macOS, and FreeBSD.

## Source Files

- [`ILibDuktape_ScriptContainer.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_ScriptContainer.c)
- [`ILibDuktape_ScriptContainer.h`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_ScriptContainer.h)
