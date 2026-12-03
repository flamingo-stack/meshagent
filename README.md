
<div align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://shdrojejslhgnojzkzak.supabase.co/storage/v1/object/public/public/doc-orchestrator/logos/1771371901777-lc3cse-logo-openframe-full-dark-bg.png">
    <source media="(prefers-color-scheme: light)" srcset="https://shdrojejslhgnojzkzak.supabase.co/storage/v1/object/public/public/doc-orchestrator/logos/1771372526604-k3y1w-logo-openframe-full-light-bg.png">
    <img alt="OpenFrame" src="https://shdrojejslhgnojzkzak.supabase.co/storage/v1/object/public/public/doc-orchestrator/logos/1771372526604-k3y1w-logo-openframe-full-light-bg.png" width="400">
  </picture>
</div>

<p align="center">
  <a href="LICENSE.md"><img alt="License" src="https://img.shields.io/badge/LICENSE-FLAMINGO%20AI%20Unified%20v1.0-%23FFC109?style=for-the-badge&labelColor=white"></a>
</p>

# MeshAgent

MeshAgent is a cross-platform native endpoint agent written primarily in C, with embedded Duktape-based "Microscript" (JavaScript) support. It runs as a service or standalone executable on Windows, Linux, macOS, and other POSIX systems and turns a managed device into a remotely scriptable, remotely controllable endpoint for the Flamingo / OpenFrame platform.

At its core, MeshAgent opens an authenticated WebSocket control channel to a Mesh server or an OpenFrame control plane, keeps that channel alive through retries, proxy handling, and DNS/network-change detection, and receives, verifies, persists, and executes server-delivered MeshCore JavaScript through its embedded Duktape runtime. That JavaScript is given access to native functionality through Microscript modules covering the filesystem, networking (TCP, UDP, HTTP, WebRTC), process management, cryptography, compression, and structured storage. The agent also performs platform-specific system and network inspection, self-update, and executable-signature verification, and it can optionally provide remote keyboard, video, and mouse (KVM) sessions on Windows, Linux, and macOS.

This repository is the native agent itself — not a SaaS dashboard or orchestration backend. It is designed to be deployed on managed endpoints and controlled from a Mesh/OpenFrame server. According to the repository graph, MeshAgent does not currently publish an artifact pinned by another repository and no repository is recorded as a consumer; graph coverage is partial, so this does not rule out integration points the current snapshot does not see.

## Features

- **Authenticated control channel** — certificate- and nonce-based mutual authentication over WebSocket, with binary and JSON command protocols, implemented in [`meshcore/agentcore.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/agentcore.c).
- **Scriptable runtime** — an embedded Duktape JavaScript engine lets the server push and update agent behavior (MeshCore) without rebuilding the native binary.
- **Native module surface** — dozens of Microscript modules expose filesystem, child-process, networking, event-emitter, stream, SHA-256, generic marshaling, and more to JavaScript.
- **Cross-platform remote desktop (KVM)** — platform-specific capture, tiling, and JPEG compression pipelines for Linux, macOS, and Windows.
- **Security and signing** — executable signature and integrity verification (`meshcore/signcheck.c`), Windows certificate/key operations (`meshcore/wincrypto.cpp`), and OpenFrame TLS trust checking (`meshcore/openframe_tls_check.c`).
- **Self-update** — signed agent executable transfer and update coordination handled natively in the Meshcore Agentcore runtime.
- **Networking foundation** — the Microstack layer supplies asynchronous sockets, an HTTP/WebSocket client and server, process pipes, WebRTC data channels, and remote logging.
- **Embedded codecs and crypto** — bundled lib-jpeg-turbo, zlib, and OpenSSL headers provide image compression, stream compression, and TLS/cryptographic primitives without relying on system package availability.
- **Lightweight executable entry point** — [`meshconsole/main.c`](https://github.com/flamingo-stack/meshagent/blob/main/meshconsole/main.c) is a thin platform-dispatch layer that converts CLI arguments and platform context into agent host startup, keeping business logic in the reusable Meshcore Agentcore runtime.

## Architecture Overview

```mermaid
flowchart TD
    Process["Meshconsole Executable"] --> Host["MeshAgent Host"]
    Host --> Config["Configuration and SimpleDataStore"]
    Host --> Runtime["Duktape Microscript Runtime"]
    Host --> Control["Authenticated WebSocket Control Channel"]
    Host --> Platform["Platform Adapters"]
    Host --> Kvm["Optional KVM Subsystem"]

    Control --> Server["Mesh Server or OpenFrame Control Plane"]
    Commands["JSON and Binary Commands"] --> Runtime
    Control --> Commands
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

The entry point (`meshconsole/main.c`) starts the MeshAgent host, which owns configuration, the Duktape runtime, the authenticated control channel, platform adapters, and the optional KVM subsystem. The control channel exchanges commands with a Mesh server or OpenFrame control plane, which can deliver new MeshCore JavaScript that runs against the native module surface. See the [Ecosystem Reference](./docs/reference/architecture/ecosystem.md) for the generated dependency graph behind this diagram.

## Technology Stack

- **C** — the primary implementation language for the agent core, Microstack networking layer, and platform integrations.
- **Duktape (JavaScript / "Microscript")** — embedded engine (vendored as `microscript/duktape.c`) that executes server-delivered MeshCore scripts and native-backed JavaScript modules under `modules/`.
- **C++** — used for Windows-specific certificate and cryptographic operations (`meshcore/wincrypto.cpp`, `meshcore/wincrypto-dualmode.cpp`).
- **Embedded third-party libraries** — lib-jpeg-turbo (JPEG compression for KVM), zlib (streaming compression), and OpenSSL headers (TLS and cryptographic primitives), all vendored under the repository rather than taken as system dependencies.
- **WebRTC** — native data-channel and ICE/STUN/TURN/DTLS/SCTP support via the Microstack WebRTC layer, with C and C# sample clients under `samples/webrtc/`.
- **Platform SDKs** — Windows Win32/COM APIs, X11/XTest/XKB on Linux, and CoreGraphics/IOKit/Carbon/Security on macOS for KVM, installation, and permission handling.

## Quick Start

MeshAgent is built with platform makefiles and Visual Studio projects rather than a package-manager manifest; there is no `package.json` or `pom.xml` at the repository root. The build is driven by the root [`makefile`](https://github.com/flamingo-stack/meshagent/blob/main/makefile), selected by an `ARCHID` value for your target operating system and CPU architecture.

Clone the repository:

```bash
git clone https://github.com/flamingo-stack/meshagent.git
cd meshagent
```

Verify the core toolchain is available:

```bash
gcc --version
make --version
```

A minimal Linux x86-64 smoke-test build (no KVM):

```bash
make linux ARCHID=20
```

A standard Linux x86-64 build with KVM enabled:

```bash
make linux ARCHID=6
```

A macOS build (choose the architecture matching your machine):

```bash
make macos ARCHID=16   # Intel
make macos ARCHID=29   # Apple Silicon
```

Windows builds use Visual Studio project files rather than a command-line `make` target. FreeBSD and OpenBSD use `gmake` instead of `make`. See [Prerequisites](./docs/getting-started/prerequisites.md) for the full list of required tools (libjpeg-turbo, X11 development headers, OpenSSL headers, Node.js for module-embedding scripts) and platform-specific notes, including KVM's requirement for an X11-based display manager on Linux.

For a conceptual tour of the codebase before you start building, read the [Introduction](./docs/getting-started/introduction.md).

## Documentation

📚 See the [Documentation](./docs/README.md) for comprehensive guides, including the full architecture reference, getting-started tutorials, and development documentation.

Key entry points:
- [Introduction](./docs/getting-started/introduction.md) — what MeshAgent is, its repository layout, and its target audience.
- [Prerequisites](./docs/getting-started/prerequisites.md) — toolchains, system requirements, and build verification commands.
- [Architecture Reference](./docs/reference/architecture/README.md) — the full module-by-module reference covering Meshconsole, Agentcore, Microscript, Microstack, the KVM subsystems, and embedded OpenSSL, zlib, and lib-jpeg-turbo components.
- [Ecosystem Reference](./docs/reference/architecture/ecosystem.md) — the generated dependency and consumer graph for this repository.
- [Development Overview](./docs/development/README.md), [Architecture Overview (Development)](./docs/development/architecture/README.md), [Contributing Guidelines](./docs/development/contributing/guidelines.md), [Security](./docs/development/security/README.md), and [Environment Setup](./docs/development/setup/environment.md).

## Community

This project does not use GitHub Issues or GitHub Discussions. Community support, questions, and coordination for Flamingo and OpenFrame projects, including MeshAgent, happen on the [OpenMSP Slack community](https://www.openmsp.ai/) ([invite link](https://join.slack.com/t/openmsp/shared_invite/zt-36bl7mx0h-3~U2nFH6nqHqoTPXMaHEHA)).

## License

This repository is licensed under **The Flamingo AI Unified License v1.0** (Copyright © 2025 Flamingo AI, Inc.), as stated in [`LICENSE.md`](LICENSE.md). That license governs Flamingo AI's own contributions to this repository; the repository also embeds upstream third-party components (for example the MeshCentral-derived agent code under the Apache License, Version 2.0, plus embedded OpenSSL, zlib, and lib-jpeg-turbo sources) which remain under their own original licenses as described in the Appendix of `LICENSE.md`.

---
<div align="center">
  Built with 💛 by the <a href="https://www.flamingo.run/about"><b>flamingo</b></a> team
</div>
