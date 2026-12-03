## What Is MeshAgent

MeshAgent is a cross-platform native endpoint agent written primarily in C, with embedded Duktape-based "Microscript" (JavaScript) support. It runs as a service or standalone executable on Windows, Linux, macOS, and other POSIX systems, and it is the component that turns a managed device into a remotely scriptable, remotely controllable endpoint.

At its core, MeshAgent:

- Opens an authenticated WebSocket control channel to a Mesh server (or an OpenFrame control plane) and keeps it alive through retries, proxy handling, and DNS/network-change detection.
- Receives, verifies, persists, and executes server-delivered MeshCore JavaScript through an embedded Duktape runtime.
- Exposes native functionality to that JavaScript through Microscript modules: filesystem, networking (TCP/UDP/HTTP/WebRTC), process management, cryptography, compression, and structured storage.
- Performs platform-specific system and network inspection, self-update, and executable-signature verification.
- Optionally provides remote keyboard, video, and mouse (KVM) sessions on Windows, Linux, and macOS.
- Embeds and builds on third-party components such as zlib, lib-jpeg-turbo, OpenSSL, and WebRTC for compression, imaging, TLS, and real-time data channels.

This repository is the native agent itself — it is not a SaaS dashboard or an orchestration backend. It is designed to be deployed on managed endpoints and controlled from a Mesh/OpenFrame server.

## Key Features And Benefits

| Area | What It Provides |
| --- | --- |
| Authenticated control channel | Certificate- and nonce-based mutual authentication over WebSocket, with binary and JSON command protocols (see `meshcore/agentcore.c`). |
| Scriptable runtime | An embedded Duktape JavaScript engine (`microscript/duktape.c`) lets the server push and update behavior (MeshCore) without rebuilding the native agent. |
| Native module surface | Dozens of Microscript modules under `modules/` and `microscript/` expose filesystem, child-process, networking, event-emitter, stream, SHA-256, generic marshaling, and more to JavaScript. |
| Cross-platform remote desktop (KVM) | Platform-specific capture, tiling, and JPEG compression pipelines for Linux (`meshcore/KVM/Linux`), macOS (`meshcore/KVM/MacOS`), and Windows (`meshcore/KVM/Windows`). |
| Security and signing | Executable signature and integrity verification (`meshcore/signcheck.c`), Windows certificate/key operations (`meshcore/wincrypto.cpp`, `meshcore/wincrypto-dualmode.cpp`), and OpenFrame TLS trust checking (`meshcore/openframe_tls_check.c`). |
| Self-update | Signed agent executable transfer and update coordination handled natively in Meshcore Agentcore. |
| Networking foundation | The Microstack layer supplies asynchronous sockets, an HTTP/WebSocket client and server, process pipes, WebRTC data channels, and remote logging (`microstack/ILibParsers.c`, `microstack/ILibAsyncSocket.c`, `microstack/ILibWebClient.c`, `microstack/ILibWebServer.c`). |
| Embedded codecs and crypto | Bundled lib-jpeg-turbo, zlib, and OpenSSL headers provide image compression, stream compression, and TLS/cryptographic primitives without relying on system package availability. |
| Lightweight executable entry point | `meshconsole/main.c` is a thin platform-dispatch layer that converts CLI arguments and platform context into agent host startup, keeping business logic in the reusable Meshcore Agentcore runtime. |

The benefit of this design is a single, compact native binary that can be remotely reprogrammed through JavaScript, verified cryptographically before running new code, and operated identically across the operating systems an MSP technician is likely to encounter.

## Target Audience

MeshAgent is intended for:

- **Engineers building or maintaining the Flamingo / OpenFrame endpoint stack**, who need to understand or extend the native agent that runs on managed devices.
- **Contributors working on platform-specific integrations** (Windows, Linux, macOS KVM, installation, permissions) who need to modify or review native C/C++ code paths.
- **Developers extending the scriptable runtime**, adding or modifying Microscript modules that expose native capability to MeshCore JavaScript.
- **Security-focused reviewers** auditing the signing, certificate, and TLS trust logic that protects the control channel and self-update path.

It is not a user-facing dashboard; end users and MSP technicians interact with the broader OpenFrame platform, while this repository is the agent that executes on the managed endpoint itself.

## Quick Overview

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

The entry point (`meshconsole/main.c`) starts the MeshAgent host, which owns configuration, the Duktape runtime, the authenticated control channel, platform adapters, and the optional KVM subsystem. The control channel exchanges commands with a Mesh server or OpenFrame control plane, which can deliver new MeshCore JavaScript that runs against the native module surface.

At the time this document was generated, the repository graph recorded no other Flamingo-organization repository as a consumer of MeshAgent and no upstream dependency pinned from another repository in the graph; coverage is partial, so this does not rule out integration points that the current snapshot does not see.

## Repository Layout At A Glance

- `meshconsole/` — executable entry point (`main.c`).
- `meshcore/` — the native agent runtime (`agentcore.c`), platform KVM implementations (`KVM/Linux`, `KVM/MacOS`, `KVM/Windows`), macOS installation and permission helpers (`MacOS/`), signing (`signcheck.c`), Windows crypto (`wincrypto.cpp`), OpenFrame TLS checking (`openframe_tls_check.c`), and the embedded `zlib/` sources.
- `microscript/` — the Duktape engine integration and JavaScript-facing native modules (filesystem, child process, streams, networking, crypto, WebRTC, debugger, and more).
- `microstack/` — the underlying asynchronous networking, parsing, process-pipe, and cryptographic foundation used by both the agent core and Microscript.
- `modules/` — a large collection of JavaScript modules (`modules/*.js`) covering platform utilities, AMT/Intel ME integration, service management, and agent tooling.
- `lib-jpeg-turbo/`, `openssl/`, `openssl-1.1.1f/` — embedded third-party codec and cryptography headers used by the KVM and TLS paths.
- `samples/webrtc/` — standalone C and C# WebRTC sample clients, including the `samples/webrtc/C# Sample/WebRTC Sample.csproj` Windows Forms demonstration.
- `meshreset/`, `meshservice/` — Windows-specific reset and service-host utilities.

A deeper architectural walkthrough, including sequence diagrams for the runtime data flow and a module-by-module reference, is available in the architecture documentation.

## Where To Go Next

- [Prerequisites](./prerequisites.md) — what you need before building or running MeshAgent.
- [Development Environment Setup](../development/setup/environment.md) — setting up a local toolchain.
- [Architecture Overview](../development/architecture/README.md) — a deeper look at how the pieces fit together.
- [Contributing Guidelines](../development/contributing/guidelines.md) — how changes are proposed and reviewed.
- [Security](../development/security/README.md) — signing, certificate, and trust-related considerations.
- [Development Overview](../development/README.md) — the development documentation hub.
- [Reference Architecture: Ecosystem](../reference/architecture/ecosystem.md) — the generated dependency/consumer graph for this repository.
- [Reference Architecture Index](../reference/architecture/README.md) — the full module-by-module reference, including Meshcore Agentcore, the KVM subsystems, Microscript and Microstack modules, and the embedded OpenSSL, zlib, and lib-jpeg-turbo components.

> Community discussion for Flamingo and OpenFrame projects, including MeshAgent, happens on the OpenMSP Slack community rather than GitHub Issues or Discussions.

## License

This repository is licensed under **The Flamingo AI Unified License v1.0** (Copyright © 2025 Flamingo AI, Inc.), as stated in `LICENSE.md`. That license governs Flamingo AI's own contributions to this repository; the repository also embeds upstream third-party components (for example the MeshCentral-derived agent code under the Apache License, Version 2.0, as noted in the header of `meshconsole/main.c`, plus embedded OpenSSL, zlib, and lib-jpeg-turbo sources) which remain under their own original licenses as described in the Appendix of `LICENSE.md`.
