# Project Documentation

Welcome to the documentation for **MeshAgent**.

MeshAgent is a cross-platform native endpoint agent written primarily in C, with embedded Duktape-based "Microscript" (JavaScript) support. It is part of the Flamingo OpenFrame platform, running as a service on Windows, Linux, and macOS endpoints.

## 📚 Table of Contents

### Getting Started
- [Introduction](./getting-started/introduction.md) - MeshAgent is a cross-platform native endpoint agent written primarily in C, with embedded Duktape-based "Microscript" (JavaScript) support. It runs as a service
- [Prerequisites](./getting-started/prerequisites.md) - This page lists what you need installed and configured before you can build, run, or contribute to MeshAgent

### Development
- [Development Hub (README)](./development/README.md) - This section is the hub for everything related to developing, building, and extending MeshAgent — the cross-platform native endpoint agent at the heart of the Flamingo platform
- [Architecture Overview](./development/architecture/README.md) - MeshAgent is a cross-platform native endpoint agent written primarily in C, with an embedded Duktape-based "Microscript" JavaScript runtime. It runs as a Windows
- [Contributing Guidelines](./development/contributing/guidelines.md) - MeshAgent is a cross-platform native endpoint agent, written primarily in C, with an embedded Duktape-based Microscript (JavaScript) runtime
- [Security](./development/security/README.md) - MeshAgent is a native, cross-platform endpoint agent (C, with embedded Duktape/JavaScript "Microscript" modules) that runs with elevated system privileges
- [Development Environment Setup](./development/setup/environment.md) - Development Environment Setup: MeshAgent is a cross-platform native endpoint agent, written primarily in C with an embedded Duktape-based "Microscript" JavaScript runtime, plus supporting C++

### Reference

Reference docs are generated from the actual source tree and grouped by module. They live under `./reference/architecture/`.

**Overview**
- [Repository Overview](./reference/architecture/README.md) - MeshAgent is a cross-platform native endpoint agent written primarily in C, with embedded Duktape-based Microscript support. It runs as a Windows, Linux, macOS
- [Ecosystem](./reference/architecture/ecosystem.md) - MeshAgent is a **unknown** (cpp, javascript, python)

**Imaging**
- [Lib Jpeg Turbo Core](./reference/architecture/lib-jpeg-turbo-core/lib-jpeg-turbo-core.md) - The C interface and internal orchestration layer for JPEG compression, decompression, lossless transformation, and TurboJPEG

**Console / Entry Point**
- [Meshconsole Main](./reference/architecture/meshconsole-main/meshconsole-main.md) - The native executable entry point for MeshAgent, converting platform-specific process arguments into MeshAgent runtime behavior

**Core Agent**
- [Meshcore Agentcore](./reference/architecture/meshcore-agentcore/meshcore-agentcore.md) - The native C runtime that turns MeshAgent into a remotely managed, scriptable endpoint
- [Meshcore Meshinfo](./reference/architecture/meshcore-meshinfo/meshcore-meshinfo.md) - Platform-specific system and network inspection for MeshAgent, producing a compact JSON document describing local state
- [Meshcore Signcheck](./reference/architecture/meshcore-signcheck/meshcore-signcheck.md) - Validates that a Mesh Agent executable is authentic, compatible, and suitable for the requested update operation

**Remote Desktop / KVM**
- [Meshcore KVM Linux](./reference/architecture/meshcore-kvm-linux/meshcore-kvm-linux.md) - The Linux implementation of MeshAgent's remote keyboard, video, and mouse session over X11
- [Meshcore KVM macOS](./reference/architecture/meshcore-kvm-macos/meshcore-kvm-macos.md) - The macOS side of MeshAgent's remote keyboard, video, and mouse session using Core capture APIs
- [Meshcore KVM Windows](./reference/architecture/meshcore-kvm-windows/meshcore-kvm-windows.md) - The Windows endpoint for MeshAgent remote keyboard, video, and mouse functionality, capturing the Windows desktop

**macOS Platform Support**
- [Meshcore macOS](./reference/architecture/meshcore-macos/meshcore-macos.md) - macOS-specific installation, service-inspection, and privacy-permission building blocks used by MeshAgent
- [Installation Assistant](./reference/architecture/meshcore-macos/meshcore-macos/installation_assistant/installation_assistant.md) - Exposes the macOS installation choice as a C-compatible modal UI contract
- [Plist Utilities](./reference/architecture/meshcore-macos/meshcore-macos/plist_utilities/plist_utilities.md) - Reads macOS LaunchDaemon property-list files and extracts fields MeshAgent needs to inspect a service installation
- [TCC Detection](./reference/architecture/meshcore-macos/meshcore-macos/tcc_detection/tcc_detection.md) - Reports whether the calling MeshAgent process has the macOS privacy permissions required for administration and remote support

**OpenFrame Integration**
- [File Logging (module)](./reference/architecture/meshcore-openframe/file_logging.md) - Process-wide logging for MeshAgent: captures formatted output, writes it to a log file, preserves console output
- [File Logging (sub-module)](./reference/architecture/meshcore-openframe/file_logging/file_logging.md) - Implements process-local output capture in `openframe_file_logger.h`
- [Meshcore Openframe](./reference/architecture/meshcore-openframe/meshcore-openframe.md) - Two operational capabilities for the MeshAgent control plane: durable process logging and platform-native verification of the OpenFrame channel
- [TLS Certificate Checking (module)](./reference/architecture/meshcore-openframe/tls_certificate_checking.md) - Provides an operating-system trust verdict for the OpenFrame control channel's server certificate
- [TLS Certificate Checking (sub-module)](./reference/architecture/meshcore-openframe/tls_certificate_checking/tls_certificate_checking.md) - Evaluates the OpenFrame control channel's server certificate with operating system trust APIs

**Windows Cryptography**
- [Meshcore Wincrypto](./reference/architecture/meshcore-wincrypto/meshcore-wincrypto.md) - The Windows cryptographic backend used by MeshAgent for persistent key management, certificate lifecycle operations, hashing, and randomness
- [Wincrypto Context Implementation](./reference/architecture/meshcore-wincrypto/meshcore-wincrypto/wincrypto_context/wincrypto_context.md) - The CNG-backed implementation in `meshcore/wincrypto.cpp`
- [Wincrypto Dual-Mode Implementation](./reference/architecture/meshcore-wincrypto/meshcore-wincrypto/wincrypto_dualmode/wincrypto_dualmode.md) - The compatibility-oriented implementation in `meshcore/wincrypto-dualmode.cpp`

**Compression (Zlib)**
- [Meshcore Zlib](./reference/architecture/meshcore-zlib/meshcore-zlib.md) - The embedded zlib 1.2.11 compression subsystem used by MeshAgent
- [Compression Pipeline](./reference/architecture/meshcore-zlib/compression_pipeline.md) - The DEFLATE encoder within the MeshCore zlib implementation
- [Decompression Pipeline](./reference/architecture/meshcore-zlib/decompression_pipeline.md) - The internal DEFLATE decoder in the MeshAgent zlib implementation
- [Gzip And Public API](./reference/architecture/meshcore-zlib/gzip_and_public_api.md) - The public C interface and internal state model for the MeshAgent zlib integration
- [Runtime Utilities](./reference/architecture/meshcore-zlib/runtime_utilities.md) - Target-dependent support code for the zlib implementation embedded in MeshAgent

**Microscript (Duktape JavaScript Runtime) Bindings**
- [Microscript Childprocess](./reference/architecture/microscript-childprocess/microscript-childprocess.md) - Exposes operating-system process execution to the Duktape-based Microscript runtime
- [Microscript Compressedstream](./reference/architecture/microscript-compressedstream/microscript-compressedstream.md) - Exposes zlib-backed compression and decompression to the Duktape-based Microscript runtime
- [Microscript Debugger](./reference/architecture/microscript-debugger/microscript-debugger.md) - Integrates Duktape's debugger protocol with the MeshAgent Microstack runtime
- [Microscript Dgram](./reference/architecture/microscript-dgram/microscript-dgram.md) - Exposes UDP datagram networking to MeshAgent's embedded Duktape runtime
- [Microscript Duktape](./reference/architecture/microscript-duktape/microscript-duktape.md) - Embeds and exposes the Duktape 2.6.0 JavaScript engine used by MeshAgent's microscript subsystem
- [Microscript Duplexstream](./reference/architecture/microscript-duplexstream/microscript-duplexstream.md) - The native C bridge for bidirectional streams exposed through the Duktape JavaScript runtime
- [Duplex Stream Core](./reference/architecture/microscript-duplexstream/microscript-duplexstream/duplex_stream_core/duplex_stream_core.md) - Implements a native object that presents readable and writable behavior as one Duktape stream
- [Transform Stream](./reference/architecture/microscript-duplexstream/microscript-duplexstream/transform_stream/transform_stream.md) - Composes a writable source with a readable target
- [Microscript Encryptionstream](./reference/architecture/microscript-encryptionstream/microscript-encryptionstream.md) - Exposes AES-256-CTR encryption and decryption as paired Duktape duplex streams
- [Microscript Eventemitter Impl](./reference/architecture/microscript-eventemitter-impl/microscript-eventemitter-impl.md) - Implements the native C side of the `events` module exposed to Microscript
- [Microscript Eventemitter](./reference/architecture/microscript-eventemitter/microscript-eventemitter.md) - The native C integration layer for event-driven behavior inside the Duktape JavaScript runtime
- [Microscript Fs](./reference/architecture/microscript-fs/microscript-fs.md) - Provides the Duktape JavaScript runtime with a Node.js-style file-system interface
- [Microscript Genericmarshal](./reference/architecture/microscript-genericmarshal/microscript-genericmarshal.md) - The native bridge between the Duktape JavaScript runtime and dynamically loaded C libraries
- [Microscript Helpers](./reference/architecture/microscript-helpers/microscript-helpers.md) - The native support layer connecting the Duktape JavaScript runtime with MeshAgent's native event chain, memory manager, and networking
- [Microscript Httpstream](./reference/architecture/microscript-httpstream/microscript-httpstream.md) - The HTTP, HTTPS, HTTP-stream, connection-agent, server-response, incoming-message, and WebSocket-stream bindings
- [Microscript Memorystream](./reference/architecture/microscript-memorystream/microscript-memorystream.md) - An in-memory byte accumulator for the Duktape-based Microscript runtime
- [Microscript Net](./reference/architecture/microscript-net/microscript-net.md) - The native networking layer exposed to scripts running in the Duktape engine
- [Microscript Networkmonitor](./reference/architecture/microscript-networkmonitor/microscript-networkmonitor.md) - Exposes host network-interface changes to the Duktape-based Microscript runtime
- [Microscript Readablestream](./reference/architecture/microscript-readablestream/microscript-readablestream.md) - The native C implementation of a Duktape-compatible readable stream for MeshAgent's Microscript runtime
- [Microscript Scriptcontainer](./reference/architecture/microscript-scriptcontainer/microscript-scriptcontainer.md) - Embeds a Duktape JavaScript runtime inside MeshAgent and exposes a controlled, Node.js-like execution environment
- [Microscript Sha256](./reference/architecture/microscript-sha256/microscript-sha256.md) - Exposes hashing and, when TLS support is enabled, RSA signing and verification facilities
- [Microscript Simpledatastore](./reference/architecture/microscript-simpledatastore/microscript-simpledatastore.md) - Exposes the native `ILibSimpleDataStore` key/value database to Duktape scripts
- [Microscript Webrtc](./reference/architecture/microscript-webrtc/microscript-webrtc.md) - Exposes native WebRTC peer connections and data channels to MeshAgent's Duktape-based scripting runtime
- [Microscript Writablestream](./reference/architecture/microscript-writablestream/microscript-writablestream.md) - The native C side of a writable stream exposed to the Duktape-based Microscript runtime

**Microstack (Native Networking Runtime)**
- [Microstack Asyncserversocket](./reference/architecture/microstack-asyncserversocket/microstack-asyncserversocket.md) - Event-driven TCP server functionality for the MicroStack chain
- [Microstack Asyncsocket](./reference/architecture/microstack-asyncsocket/microstack-asyncsocket.md) - The event-driven socket transport used by MeshAgent's Microstack runtime
- [Microstack Asyncudpsocket](./reference/architecture/microstack-asyncudpsocket/microstack-asyncudpsocket.md) - Event-driven UDP transport for the MicroStack networking runtime
- [Microstack Crypto](./reference/architecture/microstack-crypto/microstack-crypto.md) - The cryptographic utility layer used by MeshAgent's Microstack components
- [Microstack Ipaddressmonitor](./reference/architecture/microstack-ipaddressmonitor/microstack-ipaddressmonitor.md) - A platform-specific bridge from operating-system network-address notifications into the Microstack chain
- [Microstack Multicastsocket](./reference/architecture/microstack-multicastsocket/microstack-multicastsocket.md) - A chain-managed UDP transport for IPv4 and IPv6 multicast traffic
- [Microstack Nossl](./reference/architecture/microstack-nossl/microstack-nossl.md) - A small, self-contained collection of message-digest and keyed-digest primitives for builds without OpenSSL
- [Microstack Parsers](./reference/architecture/microstack-parsers/microstack-parsers.md) - Foundational C runtime module providing shared infrastructure for event-chain scheduling, asynchronous I/O, and timers
- [Microstack Parsers Ilibparsers](./reference/architecture/microstack-parsers/microstack-parsers-ilibparsers/microstack-parsers-ilibparsers.md) - The platform abstraction and utility layer behind the Microstack runtime
- [Microstack Parsers Ilibparsers 2](./reference/architecture/microstack-parsers/microstack-parsers-ilibparsers-2/microstack-parsers-ilibparsers-2.md) - The shared systems layer declared in `microstack/ILibParsers.h`
- [Microstack Processpipe](./reference/architecture/microstack-processpipe/microstack-processpipe.md) - An event-driven abstraction for launching operating-system processes and connecting their standard streams
- [Microstack Remotelogging](./reference/architecture/microstack-remotelogging/microstack-remotelogging.md) - A compile-time-optional, session-aware logging service for MeshAgent's Microstack layer
- [Microstack Simpledatastore](./reference/architecture/microstack-simpledatastore/microstack-simpledatastore.md) - A compact, file-backed key/value store for native Microstack components
- [Microstack Webclient](./reference/architecture/microstack-webclient/microstack-webclient.md) - The asynchronous HTTP and WebSocket client layer in MeshAgent's MicroStack networking stack
- [Microstack Webrtc](./reference/architecture/microstack-webrtc/microstack-webrtc.md) - The protocol, session, and transport layer for establishing WebRTC peer connections
- [Microstack Webrtc Ilibwebrtc](./reference/architecture/microstack-webrtc/microstack-webrtc-ilibwebrtc/microstack-webrtc-ilibwebrtc.md) - The protocol and session engine behind the Microstack WebRTC implementation
- [Microstack Webrtc Ilibwebrtc 2](./reference/architecture/microstack-webrtc/microstack-webrtc-ilibwebrtc-2/microstack-webrtc-ilibwebrtc-2.md) - The platform-addressing slice of the Microstack WebRTC interface
- [Microstack Webserver](./reference/architecture/microstack-webserver/microstack-webserver.md) - The event-driven HTTP/1.1 server used by MeshAgent
- [Microstack Wrapperwebrtc](./reference/architecture/microstack-wrapperwebrtc/microstack-wrapperwebrtc.md) - A C abstraction over Microstack's WebRTC transport

**OpenSSL 1.1.1f Headers**
- [OpenSSL 1.1.1f](./reference/architecture/openssl-1.1.1f/openssl-1.1.1f.md) - The OpenSSL 1.1.1f header and API surface used by MeshAgent for cryptographic operations and secure transport
- [OpenSSL 1.1.1f AES](./reference/architecture/openssl-1.1.1f/openssl-1.1.1f-aes/openssl-1.1.1f-aes.md) - The AES-focused slice of the OpenSSL 1.1.1f compatibility surface
- [OpenSSL 1.1.1f RSA](./reference/architecture/openssl-1.1.1f/openssl-1.1.1f-rsa/openssl-1.1.1f-rsa.md) - The RSA-centered portion of the OpenSSL 1.1.1f cryptographic and protocol headers

**OpenSSL Main Headers**
- [OpenSSL Main](./reference/architecture/openssl-main/openssl-main.md) - The primary OpenSSL header module embedded in MeshAgent, providing public C interfaces, opaque types, and compatibility structures
- [OpenSSL Main AES](./reference/architecture/openssl-main/openssl-main-aes/openssl-main-aes.md) - The AES-oriented slice of the `openssl-main` public interface
- [OpenSSL Main Engine](./reference/architecture/openssl-main/openssl-main-engine/openssl-main-engine.md) - The engine-facing portion of the OpenSSL compatibility surface embedded in MeshAgent
- [OpenSSL Main SSL](./reference/architecture/openssl-main/openssl-main-ssl/openssl-main-ssl.md) - The public SSL, TLS, DTLS, and QUIC interface exposed by the OpenSSL headers
- [OpenSSL Main X509v3](./reference/architecture/openssl-main/openssl-main-x509v3/openssl-main-x509v3.md) - The public C interface for creating, encoding, decoding, inspecting, printing, and validating X.509 v3 certificate extensions

**Samples**
- [Samples Webrtc C](./reference/architecture/samples-webrtc-c/samples-webrtc-c.md) - A small native WebRTC demonstration combining a MicroStack event chain, HTTP rendezvous server, and the WebRTC wrapper API
- [Samples Webrtc C#](./reference/architecture/samples-webrtc-csharp/samples-webrtc-csharp.md) - A Windows Forms demonstration application for establishing WebRTC peer connections from managed C# code

### Diagrams
Visual documentation - View Mermaid diagrams in: `./diagrams/architecture/`

### Other Documentation
Documentation coming soon.

## 📖 Quick Links
- [Project README](../README.md) - Main project README
- [Contributing](../CONTRIBUTING.md) - How to contribute
- [License](../LICENSE.md) - License information

---
*Documentation generated by [🦩 flamingo Code Documentation](https://flamingo.run)*
