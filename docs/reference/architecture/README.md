# MeshAgent Repository Overview

## Purpose

MeshAgent is a cross-platform native endpoint agent written primarily in C, with embedded Duktape-based Microscript support. It runs as a Windows, Linux, macOS, or POSIX service or executable and provides:

- Authenticated WebSocket communication with a Mesh server.
- Remote delivery and execution of MeshCore JavaScript.
- Persistent configuration and script state.
- Secure self-update and executable-signature verification.
- Platform-specific system and network inspection.
- Optional remote keyboard, video, and mouse sessions.
- Native networking, cryptography, compression, storage, and process-management services.
- WebRTC data-channel support for applications and remote-control workflows.

The repository also contains embedded third-party and compatibility components, including JPEG, zlib, OpenSSL headers, no-TLS cryptography, WebRTC support, and browser-oriented WebRTC samples.

## End-to-End Architecture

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

## Runtime Data Flow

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

## Core Repository Layers

### Meshconsole Main

The executable entry point is implemented in [`meshconsole/main.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshconsole/main.c). It translates platform-specific arguments into MeshAgent startup behavior, configures signals and exception handling, optionally prepares embedded JavaScript, starts the native host, and returns its exit code.

### Meshcore Agentcore

[Meshcore Agentcore](https://github.com/flamingo-stack/meshagent/tree/main/meshcore) is the primary native runtime. It coordinates:

- Agent lifecycle and event-chain ownership.
- Configuration loading and persistent state.
- Duktape heap and Microscript integration.
- Authenticated WebSocket communication.
- MeshCore delivery and execution.
- Connection retry, proxy, DNS, and discovery behavior.
- Self-update coordination.
- Optional KVM and certificate-provider integration.

The main implementation is [`meshcore/agentcore.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/agentcore.c).

### Microscript Runtime

The Microscript layer embeds Duktape and exposes native functionality to JavaScript. Its central components include:

- [Duktape engine bindings](https://github.com/flamingo-stack/meshagent/tree/main/microscript).
- [Script container](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_ScriptContainer.c).
- [Common runtime helpers](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_Helpers.c).
- [Event emitter implementation](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibduktape_EventEmitter.c).
- [Readable, writable, and duplex streams](https://github.com/flamingo-stack/meshagent/tree/main/microscript).
- Filesystem, networking, HTTP, UDP, process, debugger, compression, encryption, hashing, datastore, and WebRTC modules.

The script container can run code directly, in a worker thread, or in a separate process when stronger isolation is required.

### Microstack Runtime

Microstack supplies the event-driven native foundation used by MeshAgent and Microscript. Core services include:

- Chain scheduling and callback dispatch.
- Asynchronous TCP, UDP, and server sockets.
- HTTP and WebSocket clients and servers.
- Process pipes and child-process management.
- Timers, threads, synchronization, parsers, and collections.
- Network-address monitoring.
- File-backed key/value storage.
- Remote logging.
- Cryptographic and WebRTC abstractions.

Important implementation areas include [`microstack/ILibParsers.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibParsers.c), [`microstack/ILibAsyncSocket.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibAsyncSocket.c), [`microstack/ILibWebClient.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibWebClient.c), and [`microstack/ILibWebServer.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibWebServer.c).

### Security And Cryptography

Security-related functionality is distributed across several layers:

- `meshcore/signcheck.c` validates executable authenticity, integrity, architecture, and version compatibility.
- `meshcore/wincrypto.cpp` and `meshcore/wincrypto-dualmode.cpp` provide Windows certificate, key, hashing, signing, and PKCS#7 operations.
- `microstack/ILibCrypto.h` provides shared digest, certificate, signature, encryption, and random-data APIs.
- `microstack/nossl/` supplies digest and HMAC primitives for builds without OpenSSL.
- The embedded OpenSSL headers under `openssl/include/openssl` and `openssl-1.1.1f/include/openssl` define the TLS and cryptographic integration surface.
- The OpenFrame TLS-checking module evaluates platform-native certificate trust and caches certificate verdicts.

### Platform And KVM Modules

Platform-specific modules provide operating-system integration without changing the common agent runtime:

- [Linux KVM](https://github.com/flamingo-stack/meshagent/tree/main/meshcore/KVM/Linux) captures X11 displays, detects changed tiles, compresses JPEG frames, injects input through XTest, and communicates through POSIX pipes.
- [macOS KVM](https://github.com/flamingo-stack/meshagent/tree/main/meshcore/KVM/MacOS) uses CoreGraphics, IOKit, Carbon, Unix-domain sockets, LaunchAgents, and code-signature validation.
- [Windows KVM](https://github.com/flamingo-stack/meshagent/tree/main/meshcore/KVM/Windows) captures desktop changes, compresses tiles, tracks cursor and keyboard state, and injects Win32 input.
- [macOS platform support](https://github.com/flamingo-stack/meshagent/tree/main/meshcore/MacOS) handles installation, LaunchDaemon inspection, and privacy-permission checks.
- `meshcore/meshinfo.c` collects network-interface and power-state information across supported operating systems.

## Supporting Libraries And Samples

The repository also includes reusable or embedded support components:

- `lib-jpeg-turbo/includes` — JPEG compression, decompression, transformation, and TurboJPEG interfaces.
- `meshcore/zlib` — streaming DEFLATE, INFLATE, gzip framing, checksums, and gzip-file operations.
- `microstack/webrtc` and `microstack/ILibWrapperWebRTC.c` — WebRTC signaling, ICE, TURN, DTLS, SCTP, and data-channel integration.
- `samples/webrtc/C Sample` — native C WebRTC rendezvous and data-channel demonstration.
- `samples/webrtc/C# Sample` — Windows Forms WebRTC demonstration with managed/native interop.

## Core Module Documentation

| Module | Primary Role | Reference |
| --- | --- | --- |
| Meshconsole Main | Executable startup and platform dispatch | [`meshconsole/main.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshconsole/main.c) |
| Meshcore Agentcore | Agent lifecycle, control channel, scripts, updates, and KVM coordination | [`meshcore/agentcore.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/agentcore.c) |
| Microscript Scriptcontainer | Duktape hosting, isolation, module loading, and script execution | [`ILibDuktape_ScriptContainer.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_ScriptContainer.c) |
| Microstack Parsers | Event chain, parsers, memory, collections, and platform utilities | [`ILibParsers.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibParsers.c) |
| Microstack Webclient | Asynchronous HTTP, HTTPS, and WebSocket client behavior | [`ILibWebClient.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibWebClient.c) |
| Microstack Webserver | HTTP server sessions, responses, upgrades, and authentication | [`ILibWebServer.c`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibWebServer.c) |
| Microstack WebRTC | ICE, STUN, TURN, DTLS, SCTP, and data channels | [`ILibWebRTC.h`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibWebRTC.h) |
| Microscript Filesystem | JavaScript filesystem, streams, and file watching | [`ILibDuktape_fs.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_fs.c) |
| Microscript UDP | Event-driven JavaScript UDP sockets and multicast support | [`ILibDuktape_Dgram.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_Dgram.c) |
| Microscript Genericmarshal | Native library loading, pointers, callbacks, and foreign-function calls | [`ILibDuktape_GenericMarshal.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_GenericMarshal.c) |
| JPEG Core | JPEG codec interfaces used by KVM capture pipelines | [`lib-jpeg-turbo/includes`](https://github.com/flamingo-stack/meshagent/tree/main/lib-jpeg-turbo/includes) |
| OpenFrame Support | File logging and control-channel TLS certificate checks | [`meshcore`](https://github.com/flamingo-stack/meshagent/tree/main/meshcore) |