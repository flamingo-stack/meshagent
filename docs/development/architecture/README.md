
# Architecture Overview

MeshAgent is a cross-platform native endpoint agent written primarily in C, with an embedded Duktape-based "Microscript" JavaScript runtime. It runs as a Windows service, a Linux or POSIX daemon, or a macOS process, and it maintains an authenticated WebSocket connection to a Mesh server (or an OpenFrame control plane) through which it receives and executes MeshCore JavaScript, exposes remote keyboard/video/mouse (KVM) sessions, performs self-update, and reports system and network information.

This document describes the repository's high-level shape: its major components, how a command or script travels from the server down into native code and back, and the key design decisions that explain why the codebase is organized this way. According to the organization's repository graph, MeshAgent currently publishes no artifact consumed by another indexed repository, and no consumer relationships are recorded; graph coverage is partial, so this should be read as "nothing is currently recorded," not as proof that no other system embeds or builds against this code.

> **Note:** MeshAgent has no `package.json` or `pom.xml` — it is a native C/C++ codebase with embedded JavaScript modules, built directly from the sources under `meshconsole/`, `meshcore/`, `microscript/`, and `microstack/`. There is no detected CLI bootstrap, shell script, or docker-compose file in this repository's root tooling; build and packaging are handled outside the indexed material.

## High-Level Architecture

The diagram below shows how the executable entry point, the native agent core, the embedded Microscript runtime, and the platform adapters relate to each other and to the Mesh server.

```mermaid
flowchart TD
    Process["Meshconsole Executable"] --> Host["MeshAgent Host"]
    Host --> Config["Configuration and SimpleDataStore"]
    Host --> Runtime["Duktape Microscript Runtime"]
    Host --> Control["Authenticated WebSocket Control Channel"]
    Host --> Platform["Platform Adapters"]
    Host --> Kvm["Optional KVM Subsystem"]

    Control --> Server["Mesh Server or OpenFrame Control Plane"]
    Control --> Commands["JSON and Binary Commands"]
    Commands --> Runtime
    Runtime --> Modules["Native Microscript Modules"]

    Modules --> Network["TCP, TLS, UDP, HTTP, and WebRTC"]
    Modules --> Files["Filesystem and Process APIs"]
    Modules --> Crypto["Hashing, Certificates, and Signing"]
    Modules --> Streams["Readable, Writable, and Duplex Streams"]

    Platform --> SystemInfo["System and Network Information"]
    Platform --> Install["Installation and Permissions"]
    Platform --> Security["Signature and Certificate Checks"]

    Kvm --> Capture["Display Capture and Tile Detection"]
    Capture --> Jpeg["JPEG Compression"]
    Kvm --> Input["Keyboard and Mouse Input"]
    Kvm --> Control
```

At the center is the **MeshAgent Host** (`MeshAgentHostContainer`), the aggregate runtime object created and driven by [`meshcore/agentcore.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/agentcore.c). It owns the MicroStack event chain, the persistent datastore, the Duktape JavaScript context, the WebSocket control channel, and — when built with KVM support — the platform remote-desktop subsystem.

Per the repository ecosystem graph, MeshAgent does not currently publish a package that other indexed repositories pin, and no downstream consumers are recorded; its "ecosystem" is therefore internal — the native modules it is itself composed of — rather than a published library surface.

## Core Components

| Component | Primary Role | Key Files |
| --- | --- | --- |
| Meshconsole Main | Process entry point: parses platform arguments, selects or generates embedded JavaScript, configures signal/exception handling, starts and stops the host | [`meshconsole/main.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshconsole/main.c) |
| Meshcore Agentcore | Native runtime: lifecycle, persistent configuration, authenticated WebSocket control channel, MeshCore delivery/execution, self-update, KVM coordination | [`meshcore/agentcore.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/agentcore.c), [`meshcore/agentcore.h`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/agentcore.h) |
| Microscript Runtime | Embeds Duktape and exposes native functionality (filesystem, networking, streams, crypto, WebRTC) to JavaScript | [`microscript/ILibDuktape_ScriptContainer.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_ScriptContainer.c), [`microscript/ILibDuktape_Helpers.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_Helpers.c), [`microscript/ILibduktape_EventEmitter.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibduktape_EventEmitter.c) |
| Microstack Runtime | Event-driven native foundation: chain scheduling, async TCP/UDP/server sockets, HTTP/WebSocket client and server, process pipes, parsers, datastore, remote logging | [`microstack/ILibParsers.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibParsers.c), [`microstack/ILibAsyncSocket.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibAsyncSocket.c), [`microstack/ILibWebClient.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibWebClient.c), [`microstack/ILibWebServer.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibWebServer.c) |
| Security and Cryptography | Executable signature verification, Windows certificate/PKCS#7 operations, shared crypto primitives, OpenFrame TLS certificate checking | [`meshcore/signcheck.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/signcheck.c), [`meshcore/wincrypto.cpp`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/wincrypto.cpp), [`meshcore/wincrypto-dualmode.cpp`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/wincrypto-dualmode.cpp), [`meshcore/openframe_tls_check.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/openframe_tls_check.c) |
| OpenFrame Support | Durable process logging with rotation, and operating-system trust verification for the OpenFrame control-channel certificate | [`meshcore/openframe_file_logger.h`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/openframe_file_logger.h), [`meshcore/openframe_tls_check.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/openframe_tls_check.c) |
| Platform KVM Modules | Remote keyboard/video/mouse capture and input injection, one implementation per OS | [`meshcore/KVM/Linux`](https://github.com/flamingo-stack/meshagent/tree/main/meshcore/KVM/Linux), [`meshcore/KVM/MacOS`](https://github.com/flamingo-stack/meshagent/tree/main/meshcore/KVM/MacOS), [`meshcore/KVM/Windows`](https://github.com/flamingo-stack/meshagent/tree/main/meshcore/KVM/Windows) |
| macOS Platform Support | Installation assistant, LaunchDaemon plist parsing, TCC (privacy permission) detection | [`meshcore/MacOS`](https://github.com/flamingo-stack/meshagent/tree/main/meshcore/MacOS) |
| Meshinfo | Collects network-interface and power-state information across operating systems | [`meshcore/meshinfo.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/meshinfo.c) |
| Supporting Libraries | Embedded JPEG codec (KVM frame compression), zlib (DEFLATE/gzip), and WebRTC data-channel support | [`lib-jpeg-turbo/includes`](https://github.com/flamingo-stack/meshagent/tree/main/lib-jpeg-turbo/includes), [`meshcore/zlib`](https://github.com/flamingo-stack/meshagent/tree/main/meshcore/zlib), [`microstack/ILibWrapperWebRTC.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibWrapperWebRTC.c) |

Each row above corresponds to a module documented in more depth under the reference architecture tree, including [MeshAgent Ecosystem](../../reference/architecture/ecosystem.md), [Meshconsole Main](../../reference/architecture/meshconsole-main/meshconsole-main.md), [Meshcore Agentcore](../../reference/architecture/meshcore-agentcore/meshcore-agentcore.md), [Meshcore Signcheck](../../reference/architecture/meshcore-signcheck/meshcore-signcheck.md), [Meshcore Wincrypto](../../reference/architecture/meshcore-wincrypto/meshcore-wincrypto.md), [Meshcore Zlib](../../reference/architecture/meshcore-zlib/meshcore-zlib.md), [Meshcore Meshinfo](../../reference/architecture/meshcore-meshinfo/meshcore-meshinfo.md), [Meshcore Macos](../../reference/architecture/meshcore-macos/meshcore-macos.md), [Meshcore Openframe](../../reference/architecture/meshcore-openframe/meshcore-openframe.md), [Meshcore Kvm Linux](../../reference/architecture/meshcore-kvm-linux/meshcore-kvm-linux.md), [Meshcore Kvm Macos](../../reference/architecture/meshcore-kvm-macos/meshcore-kvm-macos.md), [Meshcore Kvm Windows](../../reference/architecture/meshcore-kvm-windows/meshcore-kvm-windows.md), and [Lib Jpeg Turbo Core](../../reference/architecture/lib-jpeg-turbo-core/lib-jpeg-turbo-core.md).

## Data Flow

The sequence below traces one round trip: the agent connects, authenticates, receives a command or a MeshCore update from the server, and the native layers route it through the Microscript runtime and back.

```mermaid
sequenceDiagram
    participant Server as Mesh Server
    participant Agent as MeshAgent Host
    participant Script as Microscript Runtime
    participant Native as Native Modules
    participant Platform as Platform APIs

    Server->>Agent: Authenticated command or MeshCore update
    Agent->>Agent: Validate, persist, and schedule command
    Agent->>Script: Dispatch JSON or binary operation
    Script->>Native: Use networking, storage, process, or crypto API
    Native->>Platform: Perform platform-specific operation
    Platform-->>Native: Result or event
    Native-->>Script: Callback, stream data, or event
    Script-->>Agent: Script result or control request
    Agent-->>Server: Response, telemetry, or updated state
```

### Connection and Authentication

Before any command flows, `MeshServer_Connect()` in `meshcore/agentcore.c` resolves a server entry, applies retry/backoff policy, and establishes the WebSocket through `ILibWebClient_PipelineRequest()`. Authentication is a two-sided protocol layered over that WebSocket:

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

Only after the `serverAuthState` bitmask reaches a fully authenticated value does `MeshServer_ProcessCommand()` accept ordinary data commands. In OpenFrame mode, the agent additionally validates operating-system trust for the control channel through the [TLS Certificate Checking](../../reference/architecture/meshcore-openframe/tls_certificate_checking/tls_certificate_checking.md) module, which delegates to Windows Schannel or macOS Security Framework, caches verdicts for a bounded time, and can return `Pending` rather than blocking the connection path indefinitely.

### Command and Script Execution

Once authenticated, binary and JSON commands are routed by `MeshServer_ProcessCommand()`. Core-module commands (`MeshCommand_CoreModule`, `MeshCommand_CompressedCoreModule`, `MeshCommand_CoreModuleHash`, `MeshCommand_CoreOk`) manage the lifecycle of the persisted MeshCore JavaScript payload: a received module's SHA-384 hash is verified before the current Duktape context is stopped, the new module persisted to the datastore, and the context restarted. Everything else is exposed to JavaScript through the `MeshAgent` Duktape object (`Command`, `Connected`, `Ready` events, and methods such as `SendCommand`, `eval`, `restartCore`).

### KVM (Remote Desktop) Flow

When KVM support is compiled in, a session follows a platform-specific capture-and-relay loop: the desktop is divided into tiles, changed tiles are JPEG-compressed, and packets flow to/from the controller over a platform-appropriate transport (POSIX pipes on Linux, a Unix domain socket on macOS, or pipes/process relay on Windows). Remote keyboard and mouse packets flow the opposite direction and are injected through the platform's native input APIs (XTest on Linux, Carbon/CoreGraphics on macOS, Win32 `SendInput` on Windows).

## Key Design Decisions

### Thin Executable, Fat Native Core

[`meshconsole/main.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshconsole/main.c) is intentionally minimal: it normalizes platform arguments, decides whether an embedded script should run, configures signal/exception handling, and then creates, starts, and destroys a `MeshAgentHostContainer`. All protocol, persistence, and execution logic lives in `meshcore/agentcore.c` and its dependents. This keeps the OS-specific entry-point concerns (Windows `wmain` argument conversion, POSIX signal handling, macOS Finder/TCC launch detection) separate from the reusable agent runtime, so the same host logic runs unmodified across platforms.

### Embedded Scripting Instead of a Fixed Protocol Surface

Rather than hard-coding every remote-management behavior in C, MeshAgent embeds a Duktape JavaScript engine (the "Microscript" layer) and lets the server push and update "MeshCore" JavaScript at runtime. New or changed behavior (installer logic, diagnostics, service management) is typically delivered as a script update rather than a binary update, verified by its persisted SHA-384 hash before execution. Native modules under `microscript/` (filesystem, child process, UDP, streams, crypto, WebRTC, SimpleDataStore, and more) expose the primitives that script-level logic composes.

### A Single Event Chain Drives Everything Asynchronously

Both MeshAgent and Microscript sit on top of the MicroStack event chain (`microstack/ILibParsers.c` and related files). Network callbacks, timers, process pipes, database notifications, multicast discovery, and platform KVM callbacks are all scheduled against this one chain rather than using separate threading models per subsystem. This gives the codebase one cooperative scheduling model to reason about, at the cost of requiring careful non-blocking design in every native callback.

### Durable, File-Backed Configuration

Agent identity, server configuration, the persisted MeshCore module, proxy settings, update flags, and diagnostic preferences are all stored in `ILibSimpleDataStore`, a file-backed key/value store, rather than scattered across ad hoc files. Settings can additionally be imported from `.mshx`/`.msh` files, embedded policy data, or command-line options, with `CoreModule` intentionally excluded from plain-text settings import because it carries hashed, trust-sensitive JavaScript.

### Defense in Depth for Executable and Script Trust

Trust is checked at multiple layers rather than once: [`meshcore/signcheck.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/signcheck.c) validates the running or updated executable (Windows Authenticode trust plus a compiled-in certificate allowlist on Windows, or an appended Mesh-specific signature block with SHA-384 content verification on portable builds); the agentcore control channel separately authenticates the server and itself using certificate hashes, nonces, and signatures; and the OpenFrame TLS checker adds an operating-system trust verdict for the control-channel certificate chain. Each layer fails closed: an unverifiable or mismatched input is rejected rather than tentatively accepted.

### Platform Differences Are Isolated at the Edges

Code that must differ by operating system — KVM capture/input, installation and TCC permission checks, Windows CNG/CAPI cryptography, and network/power-state inspection in `meshcore/meshinfo.c` — is kept in clearly separated platform directories and compile-time branches (`meshcore/KVM/Linux`, `meshcore/KVM/MacOS`, `meshcore/KVM/Windows`, `meshcore/MacOS`) rather than mixed into the shared agent core. The shared control-channel protocol, authentication, and scripting layers are written once and reused by every platform.

### Dynamic Loading Over Hard Link-Time Dependencies

The Linux KVM implementation loads X11, XTest, Xext, XFixes, and XKB symbols with `dlopen`/`dlsym` instead of linking directly, so a missing extension degrades the related feature rather than preventing the binary from running at all. A similar pattern appears on Windows, where touch-injection APIs are resolved dynamically from `User32.dll` so the agent still runs on systems without touch support.

### Resumable, Buffer-Bounded Compression

The embedded zlib fork (`meshcore/zlib`) and the JPEG codec (`lib-jpeg-turbo/includes`) are both designed to suspend and resume cleanly when a caller supplies less input or output space than a full operation needs. This matters because KVM tile encoding and MeshCore module transfer both operate over bounded, asynchronous buffers driven by the MicroStack event chain rather than by blocking I/O.

### Logging and TLS Verification Tuned for a Long-Running Background Process

The OpenFrame file logger ([`meshcore/openframe_file_logger.h`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/openframe_file_logger.h)) rotates its log at 10 MiB, keeps a single compressed archive, and falls back to stdout-only operation after repeated disk-write failures rather than crashing or blocking the agent. The TLS certificate checker caches trust verdicts, runs evaluation on a single background worker, and returns `Pending` instead of blocking the control channel — both reflect a general preference in this codebase for keeping the always-on agent process responsive even when local storage or a slow trust evaluation would otherwise stall it.

## Where to Go Next

For environment setup and local development instructions, see the [Development Overview](../README.md), the [Environment Setup Guide](../setup/environment.md), and the [Local Development Guide](../setup/local-development.md). For contribution conventions, see the [Contributing Guidelines](../contributing/guidelines.md). For security- and testing-specific practices, see the [Security Guide](../security/README.md) and [Testing Guide](../testing/README.md). The full module-by-module reference documentation used to build this overview lives under the [Reference Architecture Index](../../reference/architecture/README.md) and the generated [Ecosystem Summary](../../reference/architecture/ecosystem.md).
