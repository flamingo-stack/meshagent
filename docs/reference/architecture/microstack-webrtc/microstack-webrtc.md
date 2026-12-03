# Microstack Webrtc

## Purpose

Microstack Webrtc provides the protocol, session, and transport layer for establishing WebRTC peer connections. It coordinates ICE and STUN connectivity checks, optional TURN relay transport, DTLS security, SCTP transport, and data-channel lifecycle management.

The module is implemented as a Microstack chain component. It manages UDP listeners, TURN connectivity, timer-driven protocol work, ICE offer state, and DTLS/SCTP peer sessions. Its public API supports ICE offer generation, remote offer and answer processing, security and TURN configuration, callbacks, data transmission, inbound delivery control, and session or data-channel shutdown.

## Architecture Overview

```mermaid
flowchart TD
    app["Application"] --> api["Microstack Webrtc API"]
    api --> ice["ICE and STUN"]
    api --> turn["TURN Relay Transport"]
    api --> session["Peer Session"]
    ice --> udp["Async UDP Transport"]
    turn --> udp
    session --> dtls["DTLS Security"]
    dtls --> sctp["SCTP Transport"]
    sctp --> channel["Data Channels"]
    runtime["Microstack Chain and Timers"] --> ice
    runtime --> turn
    runtime --> session
```

The implementation is primarily contained in `microstack/ILibWebRTC.c`, with public declarations in [`microstack/ILibWebRTC.h`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibWebRTC.h). It depends on Microstack parser, asynchronous socket, cryptographic, logging, and optional web-server services. OpenSSL supplies DTLS, BIO, certificate, and HMAC functionality.

## Data Flow

```mermaid
sequenceDiagram
    participant App as Application
    participant WebRTC as Microstack Webrtc
    participant ICE as ICE and STUN
    participant DTLS as DTLS
    participant SCTP as SCTP
    participant Peer as Remote Peer

    App->>WebRTC: Create ICE offer
    WebRTC->>ICE: Gather candidates and run checks
    ICE->>Peer: Exchange connectivity information
    Peer-->>ICE: Return offer or answer details
    ICE->>DTLS: Select a reachable candidate pair
    DTLS->>Peer: Establish protected session
    DTLS->>SCTP: Create transport
    SCTP->>Peer: Negotiate data channels
    App->>WebRTC: Send data
    WebRTC->>SCTP: Deliver outbound message
    SCTP-->>App: Deliver inbound data
```

## Core Components Documentation

- **Microstack Webrtc Ilibwebrtc** — The main protocol and session engine in `microstack/ILibWebRTC.c`. It implements ICE, STUN, TURN, DTLS, SCTP, data channels, timers, callbacks, and peer-session state.
- **Microstack Webrtc Ilibwebrtc 2** — The platform-addressing component represented in [`microstack/ILibWebRTC.h`](https://github.com/flamingo-stack/meshagent/blob/main/microstack/ILibWebRTC.h). It groups the generic, IPv4, and IPv6 socket address types used by ICE, STUN, TURN, and ORTC operations.

## Repository Structure

The Microstack Webrtc module contains 29 indexed components:

- `microstack/ILibWebRTC.c` — Protocol and session implementation.
- `microstack/ILibWebRTC.h` — Public WebRTC types, callbacks, transport declarations, and socket address definitions.
- `microstack/` — Supporting Microstack components, including asynchronous sockets, cryptography, parsers, remote logging, and web-client services.
- `openssl/` and `openssl-1.1.1f/` — OpenSSL headers used by security-related functionality.
- `samples/webrtc/C Sample` — C sample integration.
- `samples/webrtc/C# Sample` — C# sample integration.

## Build Conditions

The implementation is available when WebRTC and TLS support are enabled. The source is guarded by `NO_WEBRTC` and `MICROSTACK_NOTLS` conditions. When the embedded zlib-compatible implementation is available, the module also includes CRC32C functionality used by SCTP.