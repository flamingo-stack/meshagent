# Microscript Debugger

The Microscript Debugger module integrates Duktape's debugger protocol with the MeshAgent Microstack runtime. It exposes the JavaScript `attachDebugger` function, creates a localhost transport for a debugger client, runs the debugger web engine in a restricted Duktape context, and coordinates debugger activity with the host script container.

The implementation is centered in `microscript/ILibDuktape_Debugger.c`. Its four indexed structures are the debugger state object and the platform socket address types used by the transport layer:

- `ILibDuktape_Debugger` stores the Duktape context, host synchronization state, listener and client sockets, debugger web port, and Microstack chain link.
- `sockaddr`, `sockaddr_in`, and `sockaddr_in6` provide the operating-system socket representations used when binding and accepting debugger connections.

## Purpose and Scope

The Microscript Debugger provides the native bridge between a running Microscript and the JavaScript debugger client. It is responsible for:

- Exposing `attachDebugger` to the script runtime.
- Loading the debugger client dependencies, including `promise` and `duktape-debugger`.
- Starting a separate, restricted Duktape web-engine context for the debugger client.
- Binding a TCP listener on the loopback address and returning the selected debugger web port.
- Attaching Duktape's debugger callbacks to the accepted socket.
- Keeping socket I/O non-blocking with respect to the Microstack event loop.
- Supplying source text and source paths so the debugger can display the active script.
- Reporting allocation totals to the debugger and requesting host-side garbage collection.
- Cleaning up connections, timers, chains, and the auxiliary debugger thread.

The module is an infrastructure adapter rather than a script execution engine. Script execution remains owned by the Microscript script container and its Duktape context.

## Architecture Overview

The module spans three execution contexts: the application Duktape context, the Microstack chain that services sockets, and a separate debugger web-engine context. The debugger web engine is deliberately initialized with flags that disable debugger recursion, MeshAgent access, generic marshal access, and process spawning.

```mermaid
flowchart LR
    Script["Microscript Duktape Context"] --> API["attachDebugger API"]
    API --> State["ILibDuktape_Debugger State"]
    State --> Listener["Loopback TCP Listener"]
    Listener --> Client["Debugger Client Socket"]
    Client --> Callbacks["Duktape Debugger Callbacks"]
    Callbacks --> Script
    API --> Web["Restricted Debugger Web Engine"]
    Web --> Modules["promise and duktape-debugger Modules"]
    Web --> HostBridge["Host Cooperation and GC Bridges"]
    HostBridge --> Chain["Application Microstack Chain"]
    Chain --> Script
```

### Runtime Components

#### Application Duktape Context

The application context invokes `attachDebugger`, stores debugger metadata in its heap stash, supplies the script source, and remains the context attached to the Duktape debugger protocol. The debugger state keeps a pointer to this context as `ctx`.

#### Debugger Web Engine

`ILibDuktape_Debugger_StartEngine` creates `DebugWebEngine_Context` on a separate chain. The context is initialized with the following restrictions:

- No debugger support for the debugger engine itself.
- No direct MeshAgent access.
- No generic marshal access.
- No process spawning.

The implementation injects the `promise` and `duktape-debugger` module contents into this context, then starts a normal thread that runs the debugger client bootstrap. The bootstrap creates a `duktape_debugger` instance and calls its `run` method.

#### Microstack Chain

The application chain receives a temporary `ILibChain_Link` for connection monitoring. Its pre-select handler adds the listener to the read set, and its post-select handler accepts a client and attaches the Duktape debugger. This avoids blocking the script thread while waiting for a debugger connection.

#### Transport Socket

The transport is a TCP socket bound to `127.0.0.1` using the requested transport port. If the requested port is zero, the operating system selects an available port; the bound port is then used to resolve the JavaScript promise. The listener accepts one active client at a time and resumes waiting after detachment.

## Public JavaScript Entry Point

`ILibDuktape_Debugger_Init` installs the global `attachDebugger` function. The function accepts an optional options object and returns a promise-like object created by the injected `promise` module.

Recognized options read by the native implementation include:

| Option | Role |
| --- | --- |
| `transport` | Local TCP port used for the Duktape debugger transport. A zero value permits an automatically selected port. |
| `webport` | Initial port value passed to the debugger web engine. The web engine can update it through `updateWebPort`. |
| `source` | Optional JavaScript source supplied directly to the debugger. |
| `wait` | Defers socket listening and debugger attachment until the promise receives the relevant listener event. |

The promise resolves with the debugger web port after the debugger engine starts and communicates its final port through `updateWebPort`. Setup failures reject the promise with an error such as `No debugger support`, `attachDebugger() already called`, `Error Creating Debug Transport Socket`, or `Error Starting Debug Engine`.

Only one debugger attachment is permitted for a Duktape context. The options, resolver, and rejector are stored in the application heap stash under internal keys so later stages can coordinate setup.

## Attachment Lifecycle

The attachment path has two timing modes. In the default mode, the module begins listening as soon as the debugger engine has started. In wait mode, it registers a `newListener` callback and postpones listening until the promise emits the `settled` event.

```mermaid
flowchart TD
    Start["Script Calls attachDebugger"] --> Validate["Check Debugger Support and Existing Attachment"]
    Validate -->|"unsupported or duplicate"| Reject["Reject Promise"]
    Validate -->|"valid"| Source["Populate Script Source"]
    Source --> Socket["Create and Bind Loopback TCP Socket"]
    Socket --> Engine["Start Restricted Debugger Web Engine"]
    Engine -->|"failure"| RejectEngine["Reject Promise"]
    Engine -->|"success"| Suspend["Suspend Host Context While Port Is Published"]
    Suspend --> Resolve["Resolve With Web Port"]
    Resolve --> WaitCheck{{"Wait for Promise Event?"}}
    WaitCheck -->|"no"| Monitor["Listen and Register Microstack Monitor"]
    WaitCheck -->|"yes"| Event["Wait for settled Event"]
    Event --> Monitor
    Monitor --> Accept["Accept Debugger Client"]
    Accept --> Attach["Attach Duktape Debugger Callbacks"]
    Attach --> Active["Debugger Session Active"]
    Active --> Detach["Detach or Socket Failure"]
    Detach --> Cleanup["Close Client, Stop Reporting, Resume Waiting"]
    Cleanup --> Monitor
```

### Setup Stages

1. **Capability validation.** The implementation checks `ILibDuktape_ScriptContainer_DebuggingOK` and verifies that debugger support is compiled in.
2. **Dependency validation.** The application context loads the `promise` and `duktape-debugger` module contents. Missing modules produce an uncaught exception and abort setup.
3. **Source capture.** The source population routine records source text and, where available, a source path in the application heap stash.
4. **Transport creation.** A TCP listener is created, bound to loopback, and queried for its actual assigned port.
5. **Engine startup.** The restricted debugger web engine is initialized, supplied with its modules and options, and started on a separate thread.
6. **Host synchronization.** The application context is suspended while the debugger state is initialized and `updateWebPort` signals that the web port is available.
7. **Promise completion.** The returned promise resolves with the web port, then the listener either begins monitoring immediately or waits for the configured event.

## Socket and Event-Loop Integration

The socket callbacks are designed to cooperate with the Microstack select loop:

- `ILibDuktape_Debugger_AsyncWaitConn` creates or reactivates the chain link and marks the debugger as waiting for a connection.
- `ILibDuktape_Debugger_AsyncWaitConn_PreSelect` adds the listener to the read set only while a connection is expected.
- `ILibDuktape_Debugger_AsyncWaitConn_PostSelect` accepts the client when the listener is readable, starts memory reporting, and calls `duk_debugger_attach`.
- `ILibDuktape_Debugger_PeekCB` checks whether data is available without consuming it. Windows uses `ioctlsocket` with `FIONREAD`; other platforms use `recv` with `MSG_PEEK` and `MSG_DONTWAIT`.
- `ILibDuktape_Debugger_ReadCB` and `ILibDuktape_Debugger_WriteCB` map Duktape debugger reads and writes to `recv` and `send`.
- `ILibDuktape_Debugger_DetachCB` closes the client, stops reporting, and schedules a new accept cycle.

```mermaid
sequenceDiagram
    participant Chain as Microstack Chain
    participant Debugger as Debugger State
    participant Client as Debugger Client
    participant Duktape as Application Duktape
    Chain->>Debugger: PreSelect adds listener
    Client->>Chain: TCP connection arrives
    Chain->>Debugger: PostSelect accepts client
    Debugger->>Duktape: duk_debugger_attach
    Client->>Debugger: Debugger protocol bytes
    Debugger->>Duktape: Peek, read, and write callbacks
    Duktape-->>Client: Debugger responses
    Client-->>Debugger: Disconnects
    Debugger->>Debugger: Close client and stop memory reporting
    Debugger->>Chain: Register next accept cycle
```

The chain link stores the debugger pointer in its extra memory and validates it with `ILibMemory_CanaryOK`. If the state is invalid, the pre-select handler safely removes the link instead of accessing released state.

## Script Source Discovery

The debugger needs source text and a path for breakpoints, stack views, and source display. `ILibDuktape_Debugger_JSAttach_PopulateSource` uses the following precedence:

1. Use the `source` option when it is provided.
2. Otherwise inspect the current script path and load an embedded script through `ILibDuktape_ScriptContainer_CheckEmbeddedEx`.
3. If no command-line script path exists, load the running `CoreModule` from the MeshAgent simple data store and label it `CoreModule.js`.
4. Otherwise read the script path through the JavaScript `fs` module and convert the resulting buffer to a string.

When the web engine starts, the captured source is split into lines and exposed as `_scriptTokens`. The source path is exposed as `_scriptPath`. `ILibDuktape_Debugger_SetScript` can update this data after startup by scheduling the update on the debugger web-engine chain. This keeps web-engine Duktape operations on the correct thread.

```mermaid
flowchart TD
    Input["attachDebugger Options"] --> Explicit{{"Explicit source provided?"}}
    Explicit -->|"yes"| Store["Store Source and Path"]
    Explicit -->|"no"| Embedded["Check Embedded Script"]
    Embedded -->|"found"| EmbeddedStore["Store Embedded Source"]
    Embedded -->|"not found"| Argv{{"Script path available?"}}
    Argv -->|"no"| Core["Load CoreModule From Data Store"]
    Argv -->|"yes"| File["Read Script Through fs"]
    Core --> Store
    File --> Store
    EmbeddedStore --> Store
    Store --> Tokens["Split Source Into Debugger Tokens"]
```

## Host Cooperation and Diagnostics

The debugger web engine cannot directly manipulate the application context from its own thread. Native bridge functions are therefore installed on the web-engine global object:

- `hostCooperate` schedules `duk_debugger_cooperate` on the application Microstack chain.
- `hostGC` schedules `_debugGC()` on the application context, then sends a `MemoryAllocations` debugger notification.
- `detachCleanup` schedules client cleanup and re-registration of the accept monitor.
- `updateWebPort` records the web port and releases the host semaphore used during setup.

Memory reporting starts when a debugger client is attached. A JavaScript `setInterval` callback runs every 5,000 milliseconds and sends the current `ILibDuktape_ScriptContainer_TotalAllocations` value as a `MemoryAllocations` debugger notification. The interval is stored in the Duktape heap stash and removed when the socket session finishes.

## Cleanup and Failure Handling

Cleanup is split between a client-session path and an engine-lifetime path:

- `ILibDuktape_Debugger_Socket_finish` shuts down or closes the client socket and stops memory reporting.
- The detach callback starts another asynchronous listener cycle, allowing a later debugger client to connect.
- `ILibDuktape_Debugger_Destroy` stops the debugger web-engine chain and, on Windows, waits for its thread.
- `DebugWebEngine_DestroyEx` safely destroys the auxiliary Duktape heap when its chain is destroyed.
- Invalid state detected through the memory canary causes the chain monitor to remove itself safely.

The implementation reports setup errors through rejected promises or Duktape error handling. A failed socket bind, missing debugger dependency, unsupported Duktape debugger build, or failed debugger engine startup prevents attachment rather than leaving a partially initialized session.

## Security and Isolation Considerations

The transport is bound to `127.0.0.1`, limiting direct network exposure to the local machine unless another component forwards the port. The auxiliary web engine is created with access restrictions that prevent it from spawning processes or using MeshAgent and generic-marshal capabilities. The debugger still receives powerful introspection access to the attached application Duktape context, so debugger attachment should be treated as a privileged local operation.

The code also uses platform-specific socket handling for Windows and POSIX systems, while preserving the same debugger callback contract across platforms. The address structures are implementation details of this transport boundary and are not part of the JavaScript API.

## Operational Flow Summary

```mermaid
flowchart LR
    Configure["Configure Transport and Web Ports"] --> Capture["Capture Script Source"]
    Capture --> Launch["Launch Restricted Debugger Engine"]
    Launch --> Bind["Bind Localhost Transport"]
    Bind --> Publish["Publish Web Port"]
    Publish --> Connect["Accept Debugger Client"]
    Connect --> Serve["Serve Duktape Protocol"]
    Serve --> Observe["Report Memory and Host Events"]
    Observe --> Disconnect["Detach and Close Client"]
    Disconnect --> Reuse["Wait for Another Client"]
```

## Source Reference

The implementation is in [`microscript/ILibDuktape_Debugger.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_Debugger.c). Related runtime behavior is supplied by the Microscript script-container, Duktape, Microstack chain, parser, and data-store components in this repository; those dependencies are described here by their roles rather than duplicated as separate module documentation.
