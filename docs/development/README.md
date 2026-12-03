## Overview

This section is the hub for everything related to developing, building, and extending MeshAgent — the cross-platform native endpoint agent at the heart of the Flamingo/OpenFrame stack. MeshAgent is written primarily in C, with an embedded Duktape-based Microscript runtime for JavaScript modules, and it runs as a service or standalone executable on Windows, Linux, and macOS.

The development documentation set explains:

- How the codebase is organized across its native (`meshcore`, `microstack`, `microscript`) and scripted (`modules/*.js`) layers.
- How to set up a local development environment for the platform(s) you target.
- The architecture patterns the agent follows, so changes stay consistent with the existing design.
- The contribution workflow and expectations for changes submitted to this repository.
- The security model and practices that apply to agent code, since MeshAgent handles authenticated control channels, certificate validation, and code signing.

This document itself gives you the lay of the land and links out to the deeper topics. If you are new to the project, start with the Quick Navigation Guide below and work outward from there.

> **Note:** MeshAgent has no `package.json` or `pom.xml` manifest — it is not published as a versioned artifact consumed by other repositories, and the organization's dependency graph currently records no upstream dependencies or downstream consumers for it. Treat it as a standalone native codebase when reasoning about builds and integration points.

## What Lives Here

| Area | What You Will Find |
| --- | --- |
| Environment Setup | Toolchains, platform prerequisites, and how to get a local build running |
| Architecture | How the executable entry point, native runtime, Microscript layer, and platform modules fit together |
| Contributing | Expectations and workflow for proposing changes |
| Security | How authentication, signing, and certificate validation are implemented, and what to keep in mind when touching that code |

These correspond to the documents linked in the next section.

## Development Docs

Use these documents for day-to-day development work on MeshAgent:

- [Environment Setup](./setup/environment.md) — preparing a local toolchain and workspace for the platform(s) you intend to build.
- [Architecture Overview](./architecture/README.md) — how the agent's layers (executable, native runtime, Microscript, platform modules) are structured and how they interact.
- [Contributing Guidelines](./contributing/guidelines.md) — how changes are proposed and what is expected of a submission.
- [Security](./security/README.md) — the security-relevant parts of the agent (signing, certificate checks, authenticated channels) and what to be careful about when modifying them.

Before diving into any of these, it is worth reading the [Introduction](../getting-started/introduction.md) and [Prerequisites](../getting-started/prerequisites.md) in Getting Started if you have not already — they cover what MeshAgent is and what you need installed before you touch the code.

For a deep, code-level tour of every module (down to individual `.c`/`.h` files and JavaScript modules), see the [Reference Architecture](../reference/architecture/README.md) and the generated [Ecosystem](../reference/architecture/ecosystem.md) document, which lists this repository's position in the wider dependency graph.

## Quick Navigation Guide

Use this table to jump directly to what you need:

| I Want To... | Go To |
| --- | --- |
| Install required tools and prepare my machine | [Environment Setup](./setup/environment.md) |
| Understand how the agent is laid out before changing code | [Architecture Overview](./architecture/README.md) |
| Learn the process for submitting a change | [Contributing Guidelines](./contributing/guidelines.md) |
| Understand signing, certificates, and authenticated channels | [Security](./security/README.md) |
| Read background on the project before setup | [Introduction](../getting-started/introduction.md) |
| Check what I need installed first | [Prerequisites](../getting-started/prerequisites.md) |
| Browse per-module reference documentation (e.g. zlib, WebRTC, KVM, OpenSSL) | [Reference Architecture](../reference/architecture/README.md) |
| See this repository's place in the broader dependency graph | [Ecosystem](../reference/architecture/ecosystem.md) |

### A Note on Repository Layout

MeshAgent's source tree is organized by concern rather than by language alone:

- `meshcore/` — the primary native agent runtime (lifecycle, configuration, authenticated WebSocket control channel, self-update, KVM coordination). The entry point lives in `meshconsole/main.c`, and the runtime core is `meshcore/agentcore.c`.
- `microscript/` — the embedded Duktape JavaScript engine and the native bindings exposed to Microscript (`ILibDuktape_*` files), including filesystem, networking, streams, compression, encryption, and WebRTC modules.
- `microstack/` — the event-driven native foundation shared by the agent and Microscript: async sockets (`ILibAsyncSocket.c`), parsers and the event chain (`ILibParsers.c`), HTTP/WebSocket client and server (`ILibWebClient.c`, `ILibWebServer.c`), process pipes, and WebRTC primitives.
- `modules/` — JavaScript modules (for example `amt.js`, `win-registry.js`, `service-manager.js`, `kvm-helper.js`) that run inside the Microscript runtime and implement higher-level agent behaviors.
- `meshcore/KVM/Linux`, `meshcore/KVM/MacOS`, `meshcore/KVM/Windows` — platform-specific remote keyboard/video/mouse capture and input injection.
- `meshcore/MacOS` — macOS installation, LaunchDaemon inspection, and TCC/privacy-permission handling.
- `openframe/` — machine ID and token extraction used in OpenFrame-specific integration points.
- Embedded third-party and compatibility components: `lib-jpeg-turbo/includes` (JPEG codec interfaces), `meshcore/zlib` (compression), and the `openssl-1.1.1f`/`openssl` headers (TLS and cryptography).
- `samples/webrtc/C Sample` and `samples/webrtc/C# Sample` — standalone WebRTC rendezvous and data-channel demonstrations, separate from the production agent build.

The [Architecture Overview](./architecture/README.md) walks through how these pieces connect at runtime; the [Reference Architecture](../reference/architecture/README.md) index goes module-by-module in more detail.

> Questions about development that are not answered in these docs are best directed to the OpenMSP Slack community rather than GitHub Issues, since this project does not use GitHub Issues or Discussions for day-to-day support.
