# Meshcore Agentcore

Meshcore Agentcore is the native C runtime that turns MeshAgent into a remotely managed, scriptable endpoint. It owns the agent lifecycle, persistent configuration, JavaScript integration, authenticated WebSocket control channel, MeshCore delivery, self-update coordination, local server discovery, and optional remote-desktop transport.

The module is implemented primarily by `meshcore/agentcore.c` and `meshcore/agentcore.h`. The source is cross-platform and conditionally integrates Windows, Linux, BSD, and macOS facilities. It uses the MicroStack event chain for asynchronous work, Duktape for JavaScript execution, the SimpleDataStore for durable state, WebClient for WebSocket transport, and platform-specific KVM and certificate providers when enabled.

## Responsibilities

Meshcore Agentcore provides the native boundary between the executable and the JavaScript MeshCore. Its principal responsibilities are:

- Create and destroy the `MeshAgentHostContainer`, its event chain, process-pipe manager, database, and JavaScript heaps.
- Load settings from the database, `.mshx`, `.msh`, embedded policy data, command-line options, and platform-specific locations.
- Establish a WebSocket control channel to the configured Mesh server, optionally through a proxy or local multicast discovery.
- Authenticate the server and agent using certificate hashes, nonces, signatures, and the binary command protocol.
- Expose the native `MeshAgent` object and its events and methods to Duktape scripts.
- Receive, hash, persist, validate, restart, and execute server-provided MeshCore JavaScript.
- Route authenticated JSON and binary commands to JavaScript and return JavaScript commands over the control channel.
- Maintain the connection with ping/pong idle checks, retry backoff, DNS and proxy handling, and network-change callbacks.
- Coordinate signed agent self-updates and platform-specific service restarts.
- Provide remote desktop streams backed by the platform KVM implementation when `_LINKVM` is enabled.

## Architecture Overview

```mermaid
flowchart LR
    Startup["MeshAgent_Start"] --> Container["MeshAgentHostContainer"]
    Container --> Store["ILibSimpleDataStore"]
    Container --> Chain["MicroStack Event Chain"]
    Container --> Engine["Duktape Script Engine"]
    Container --> Client["WebClient WebSocket"]
    Client --> Auth["Certificate and Nonce Authentication"]
    Auth --> Commands["MeshServer_ProcessCommand"]
    Commands --> Engine
    Commands --> Core["Persisted MeshCore Module"]
    Engine --> API["MeshAgent JavaScript API"]
    API --> Desktop["Optional Remote Desktop Stream"]
    Chain --> Retry["Timers, Pipes, and Network Monitoring"]
```

The event chain is the coordination point. Network callbacks, timers, process pipes, database notifications, multicast discovery, and platform KVM callbacks are scheduled against it. Duktape contexts run within this environment and use native callbacks to access the agent container.

## Source Files and Core Data Model

### `meshcore/agentcore.h`

The header defines the public native contract and the data structures shared by the executable and implementation:

- `MeshAgentHostContainer` is the aggregate runtime state. It contains the event chain, JavaScript contexts, process-pipe manager, HTTP client manager, control-channel state, server identity, retry state, certificates, database settings, service metadata, and OpenFrame state.
- `MeshCommands_Binary` defines the wire command identifiers. Authentication occupies command IDs 1 through 9; authenticated operational commands begin at 10.
- `MeshAgent_Commands_SCRIPT_CreateContext`, `MeshAgent_Commands_SCRIPT_DeleteContext`, and `MeshAgent_Commands_SCRIPT_ExecuteString` define packed script-container control messages keyed by a 16-byte `JS_ENGINE_CONTEXT`.
- `MeshCommand_AuthInfo_CapabilitiesMask` describes desktop, terminal, file, console, JavaScript, temporary, recovery, and compression capabilities advertised to the server.
- `AgentIdentifiers` identifies the operating system and agent build variant used for server-side update decisions.
- `MeshAgent_Posix_PlatformTypes` records the service manager used for restart and self-update behavior.
- `util_cert` stores the native certificate representation used for node identity and optional TLS credentials.

### `meshcore/agentcore.c`

The implementation defines protocol payloads, JavaScript bindings, lifecycle functions, transport callbacks, certificate handling, update processing, and platform-specific integrations. Packed payload structures include `MeshCommand_BinaryPacket_ServerId`, `MeshCommand_BinaryPacket_AuthRequest`, `MeshCommand_BinaryPacket_AuthVerify_Header`, `MeshCommand_BinaryPacket_AuthInfo`, and `MeshCommand_BinaryPacket_CoreModule`.

`AGENT_RECORD_HEADER` and the `SCRIPT_ENGINE_COMMAND_*` structures describe the pipe protocol used between script execution contexts. Each record carries a length, record type, context GUID, and variable payload. Execution results, errors, logs, and datastore operations are represented by separate command payloads.

## Startup and Lifecycle

The normal startup path is:

```mermaid
flowchart TD
    Start["MeshAgent_Start"] --> Detect["Detect executable and platform"]
    Detect --> Mode{{"Script or agent mode?"}}
    Mode -->|"Script"| Script["MeshAgent_ScriptMode"]
    Mode -->|"Agent"| Create["Create database and JavaScript context"]
    Create --> Settings["Import settings and command-line values"]
    Settings --> Certs["Load or generate certificates"]
    Certs --> Core["Initialize MeshCore context"]
    Core --> Connect["MeshAgent_Connect"]
    Connect --> Chain["Start MicroStack chain"]
    Script --> Chain
    Chain --> Stop["Destroy contexts and release resources"]
```

`MeshAgent_Create()` allocates the container, creates the event chain and process-pipe manager, initializes capabilities, and obtains the host name. `MeshAgent_Start()` resolves the executable path, initializes cryptography, installs chain cleanup, and dispatches either script mode or agent mode on the chain thread.

`MeshAgent_AgentMode()` creates or reopens the master datastore, imports configuration, handles install, uninstall, state, recovery, read-only, OpenFrame, and service arguments, initializes the WebClient manager, loads certificates, and creates the MeshCore Duktape context. It then calls `MeshServer_Connect()` unless local debug mode is active.

`MeshAgent_Destroy()` releases certificates, closes the datastore, destroys the chain, frees multicast and service allocations, and releases the container. `MeshAgent_Stop()` requests chain shutdown. `MeshAgent_ChainEnd()` safely destroys JavaScript heaps during chain teardown.

## Persistent Configuration

The master datastore is the module's durable control plane. It stores identity, server configuration, MeshCore bytes, proxy settings, update flags, service metadata, cached DNS addresses, and diagnostic preferences.

Important keys include:

| Key | Effect |
| --- | --- |
| `MeshServer` | Comma-separated server URLs or `local` for discovery mode. |
| `ServerID` | Expected server certificate or public-key identity. |
| `MeshID` | Mesh identity advertised during authentication. |
| `CoreModule` | Persisted MeshCore JavaScript payload and its datastore hash. |
| `WebProxy` | Explicit proxy URI used for server connections. |
| `autoproxy` | Enables JavaScript proxy discovery before dialing. |
| `disableUpdate` | Prevents agent self-update. |
| `noUpdateCoreModule` | Prevents replacement of the MeshCore module. |
| `forceUpdate` and `fakeUpdate` | Control update behavior for testing or recovery. |
| `controlChannelIdleTimeout` | Idle timeout in seconds for control-channel ping/pong. |
| `readonly` and `readmsh` | Control read-only datastore behavior and local policy import. |
| `openframe-mode`, `openframe-secret`, `openframe-token-path` | Configure OpenFrame authentication and token extraction. |
| `jsDebugPort`, `coreDumpEnabled`, `showModuleNames` | Enable JavaScript diagnostics. |
| `DiscoveryKey` | Enables encrypted local discovery packets. |

Settings files are parsed as trimmed `key=value` records. Empty values delete keys, values prefixed with the module's hexadecimal marker are decoded, and `CoreModule` is intentionally excluded from ordinary settings import.

## Control-Channel Connection

`MeshServer_Connect()` applies retry policy and delegates connection construction to `MeshServer_ConnectEx()`. The connection path selects a server entry, resolves its host, reads proxy settings, validates OpenFrame requirements, creates an HTTP request, adds WebSocket headers, and submits the request through `ILibWebClient_PipelineRequest()`.

The connection state is guarded by `serverConnectionState`, `controlChannel`, and `controlChannelRequest` so duplicate dials are not created. Failed connections use randomized exponential retry with a bounded delay. A stable authenticated session resets the backoff; a short authenticated session halves it but never below the configured floor.

When the connection is established, `MeshServer_OnResponse()`:

1. Stores the WebSocket as `controlChannel`.
2. Reads and applies the idle timeout.
3. Installs ping, pong, and timeout callbacks.
4. Sends the agent commit date and host information.
5. Sends the expected server identity and begins authentication.
6. Routes subsequent WebSocket payloads to `MeshServer_ProcessCommand()`.

Proxy failures can trigger a direct retry. DNS results are cached in the datastore. Network-interface changes reset multicast sockets and schedule a fresh connection attempt through `MeshAgent_AgentMode_IPAddressChanged_Handler()`.

## Authentication and Trust Model

Authentication is a two-sided protocol layered over the WebSocket:

```mermaid
sequenceDiagram
    participant Agent
    participant Server
    Agent->>Server: ServerId with expected server identity
    Agent->>Server: AuthRequest with certificate hash and nonce
    Server-->>Agent: AuthRequest with server hash and nonce
    Agent-->>Server: AuthVerify with agent certificate and signature
    Server-->>Agent: AuthVerify with server certificate and signature
    Agent->>Server: AuthInfo after server signature verification
    Server-->>Agent: AuthConfirm after agent authentication
    Agent-->>Server: AgentTag and authenticated application traffic
```

The `serverAuthState` bitmask records the two halves of authentication: server authentication and server confirmation of the agent. Data commands are accepted only after the state reaches 3. The agent validates the server certificate identity against the configured `ServerID`, verifies the server signature over the certificate hash and nonces, and signs the server request with its own node certificate.

Node certificates are loaded from the datastore when possible. If missing or invalid, `agent_GenerateCertificates()` creates a new certificate using OpenSSL or Windows Crypto, depending on platform and configuration. `agent_VerifyMeshCertificates()` confirms that an available TLS certificate is signed by the node root certificate. The generated node identity is derived from the certificate key hash.

In OpenFrame mode, the module additionally performs OS trust validation for the control channel and MeshCore TLS connections, sends `x-machine-id`, and adds a bearer token extracted from the configured secret path. Failed server identity checks cause the connection to be refused and closed asynchronously.

## Command Processing

`MeshServer_ProcessCommand()` first separates authentication commands from authenticated commands. JSON payloads and command IDs at or above 1000 are emitted to the MeshAgent `Command` event. Binary payloads are exposed to JavaScript as Node-compatible buffers.

The core module commands are handled natively:

- `MeshCommand_CoreModule` installs or removes a MeshCore module.
- `MeshCommand_CompressedCoreModule` inflates a compressed module before validation.
- `MeshCommand_CoreModuleHash` reports the current SHA-384 datastore hash.
- `MeshCommand_CoreOk` confirms that the server accepts the running MeshCore and starts it when appropriate.
- `MeshCommand_AgentHash` reports the executable hash and update policy.
- `MeshCommand_AgentUpdate` starts or completes an executable transfer.
- `MeshCommand_AgentUpdateBlock` appends a transfer block and acknowledges it.
- `MeshCommand_AgentTag` is sent after authentication when a tag is configured.
- `MeshCommand_HostInfo` and `MeshCommand_AgentCommitDate` identify the host and build.

The module verifies the hash of received MeshCore bytes before acknowledging them. A valid change stops the current Duktape context, persists the new module, restarts the context, and sends the resulting hash. If execution fails, the error is logged and the server can retry or recover the module.

## MeshAgent JavaScript API

`ILibDuktape_MeshAgent_Init()` registers the `MeshAgent` module loader. `ILibDuktape_MeshAgent_PUSH()` creates one singleton object per Duktape heap and attaches the native agent pointer, event emitter, properties, methods, and finalizer.

### Events

The native object exposes `Ready`, `Connected`, `Command`, `DesktopSessionChanged`, `DBError`, `idleTimeoutModeChanged`, and, when KVM is enabled, `kvmConnected`. `Connected` receives `1` after full authentication and `0` after disconnection. `Command` receives parsed JSON objects or binary buffers.

### Connection and Server Methods

- `SendCommand(value)` sends a buffer, string, or JSON-serialized object over the authenticated WebSocket. Console messages are rate-limited.
- `AddCommandHandler(handler)` and `AddConnectHandler(handler)` register convenience listeners.
- `disconnect()` closes the control channel.
- `DataPing(timeout)` sends a JSON ping and returns a promise resolved by the matching pong.
- `ServerInfo`, `ServerUrl`, `ServerIP`, `ConnectedServer`, and `isControlChannelConnected` expose connection state.
- `authToken()` returns an OpenFrame token when OpenFrame mode and token extraction are configured.

### Host and Runtime Methods

- `hostname()` returns the host name.
- `NetInfo` exposes platform network information.
- `ExecPowerState(action, force)` requests sleep, hibernate, shutdown, or restart through platform helpers.
- `getStartupOptions()` returns cached startup settings.
- `coreHash` returns the persisted MeshCore hash.
- `restartCore()` stops and reloads the stored MeshCore.
- `eval(script)` evaluates JavaScript under the native executor timeout.
- `forceExit(code)` terminates the process.
- `GenerateCertificate(passphrase)` creates a PKCS#12 certificate buffer when TLS support is enabled.
- `log(message)` writes a native MeshCore log message.

The API also exposes capability and runtime properties such as `ARCHID`, `hasKVM`, `activeMicroLMS`, `openFrameMode`, `isService`, `displayName`, `serviceName`, `idleTimeout`, `idleTimeoutDataMode`, and `updatesEnabled`.

## Script Isolation and Command Records

The script-container structures support multiple JavaScript contexts with independent GUIDs, security flags, and execution timeouts. `ScriptContainerSettings` binds permissions and uncaught-exception behavior to a Duktape heap. `SCRIPT_ENGINE_ISOLATION` tracks the associated process, context, event emitter, sequence number, and callbacks.

The command header uses a length, command type, and variable payload. Initialization supplies the context GUID, security flags, and timeout. Execution messages carry a sequence number and script text; completion messages carry JSON results or error text. Database get and put messages allow a child context to use the shared datastore under the native broker's control.

## Remote Desktop Integration

When `_LINKVM` is enabled, `getRemoteDesktopStream()` creates a Duktape duplex stream backed by `RemoteDesktop_Ptrs`. The platform KVM modules provide the native display and input transport:

- Windows uses the Windows KVM relay and optional console-session routing.
- Linux uses the KVM process pipe and X11 display metadata.
- macOS uses a domain socket, asynchronous TCC permission monitoring, and session-aware display setup.

The stream callbacks implement write, end, pause, resume, and cleanup behavior. Frames are passed to the KVM relay, while debug and error frames are converted to Duktape console output. macOS domain-socket callbacks reassemble ordinary and jumbo frames before forwarding them to the stream. If the connection ends, the module closes the stream, disconnects IPC resources, removes the MeshAgent stream reference, and calls `kvm_cleanup()`.

Without `_LINKVM`, the API reports `hasKVM` as false and remote desktop acquisition returns no stream.

## Local Server Discovery

When `MeshServer` is configured as `local`, the module uses multicast discovery on the Mesh multicast groups and port 16989. The agent listens on the fixed Mesh Agent port and uses a second socket for discovery responses. `UDPSocket_OnData()` accepts bounded packets, optionally decrypts them with AES-256-CBC using a key derived from `DiscoveryKey`, verifies the Mesh server identity, constructs a server URL from the responding address, and starts the control-channel connection.

The default control channel port is 16990. IPv4 uses `239.255.255.235`; IPv6 uses `FF02:0:0:0:0:0:FE`. Multicast sockets are reset when the IP address monitor reports a network change.

## Self-Update and Integrity

The agent reports a SHA-384 executable hash through `GenerateSHA384FileHash()`. The hash calculation understands ordinary files, embedded policy data, and Windows PE checksum fields so mutable signature metadata does not alter the comparison.

An update is received in blocks, appended to a temporary `.update` or `.update.exe` file, and checked against the server-provided hash. Zip updates are unpacked through the JavaScript update helper. After validation, the agent prepares service-specific restart parameters and stops the chain. The post-chain code replaces the executable and restarts it according to the detected service manager or Windows service/console mode.

Updates are suppressed when `disableUpdate` or OpenFrame mode requires it. `noUpdateCoreModule` independently controls MeshCore replacement. `forceUpdate`, `fakeUpdate`, and `logUpdate` are diagnostic and operational controls stored in the master datastore.

## Platform Behavior

### Windows

Windows builds can use WinCrypto certificate storage, service APIs, DPI awareness, Windows process and pipe primitives, DNS and server identity locks, and Windows KVM integration. Service mode records operational identity and configuration in the registry. Console mode can detect service state and perform delayed executable replacement.

### Linux and BSD

POSIX builds use native process pipes, `fork` or `vfork`, `/bin/sh`, `waitpid`, filesystem metadata, service-manager detection, and platform-specific restart commands. Linux KVM integration uses X11 metadata and process-pipe flow control. The module can run as a daemon and maintains a PID file for supported command-line modes.

### macOS

macOS builds support application-bundle paths, LaunchDaemon and LaunchAgent service behavior, SystemConfiguration console-user lookup, TCC permission prompts, domain-socket KVM transport, and native power helpers. `TCCPipeMonitor` integrates the permission helper's result into the event chain and persists the user's decision in the datastore.

## Failure Handling and Diagnostics

The module is deliberately defensive around asynchronous boundaries:

- Connection attempts are coalesced to avoid duplicate requests and retry timers.
- Ping timeouts disconnect the control channel so normal reconnect logic can recover it.
- Partial HTTP/WebSocket data is left for the WebClient receive machinery, while complete command payloads are routed to the protocol handler.
- Certificate mismatch, malformed authentication payloads, invalid signatures, and bad MeshCore hashes are rejected before application commands are accepted.
- Database write failures emit `DBError` to JavaScript.
- Child script exits propagate an exit code and stop the chain when appropriate.
- Core execution errors are logged without silently accepting an unverified module.
- Console forwarding is rate-limited to prevent diagnostic traffic from overwhelming the control channel.

Useful diagnostic settings include `controlChannelDebug`, `timerLogging`, `logUpdate`, `coreDumpEnabled`, `showModuleNames`, `maxLogSize`, and `consoleTextMaxRate`.

## Component Reference

The principal components supplied for this module are:

- Runtime state: `meshagent.meshcore.agentcore::MeshAgentHostContainer`, `meshagent.meshcore.agentcore::AGENT_RECORD_HEADER`, `meshagent.meshcore.agentcore::SCRIPT_ENGINE_ISOLATION`, `meshagent.meshcore.agentcore::ScriptContainerSettings`.
- Authentication payloads: `meshagent.meshcore.agentcore::MeshCommand_BinaryPacket_ServerId`, `meshagent.meshcore.agentcore::MeshCommand_BinaryPacket_AuthRequest`, `meshagent.meshcore.agentcore::MeshCommand_BinaryPacket_AuthVerify`, `meshagent.meshcore.agentcore::MeshCommand_BinaryPacket_AuthVerify_Header`, and `meshagent.meshcore.agentcore::MeshCommand_BinaryPacket_AuthInfo`.
- MeshCore payloads: `meshagent.meshcore.agentcore::MeshCommand_BinaryPacket_CoreModule` and the `SCRIPT_ENGINE_COMMAND_*` structures.
- JavaScript and desktop integration: `meshagent.meshcore.agentcore::RemoteDesktop_Ptrs`, `meshagent.meshcore.agentcore::TCCPipeMonitor`, and the three `MeshAgent_Commands_SCRIPT_*` structures.
- Platform and utility types: `meshagent.meshcore.agentcore::sockaddr`, `meshagent.meshcore.agentcore::sockaddr_in`, `meshagent.meshcore.agentcore::sockaddr_in6`, `meshagent.meshcore.agentcore::stat`, and `meshagent.meshcore.agentcore::util_cert`.

Together, these components define the native execution environment in which the MeshAgent maintains trust with its server, hosts MeshCore JavaScript, and exposes operating-system capabilities to the managed automation layer.