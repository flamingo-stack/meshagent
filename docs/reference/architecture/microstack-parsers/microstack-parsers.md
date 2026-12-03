# Microstack Parsers

## Purpose

Microstack Parsers is a foundational C runtime module under `microstack`. It provides shared infrastructure for event-chain scheduling, asynchronous I/O, timers, memory ownership, collections, URI and address handling, HTTP and XML parsing, encoding helpers, file operations, threading, synchronization, and diagnostics.

The module contains 53 documented components organized into two cooperating core areas:

- **Microstack Parsers Ilibparsers:** Implementation-oriented runtime and utility functionality in `microstack/ILibParsers.c`.
- **Microstack Parsers Ilibparsers 2:** Public data structures and APIs declared in `microstack/ILibParsers.h`, including transport, parser, HTTP, XML, timing, and platform abstractions.

## Architecture Overview

Microstack Parsers uses a callback-oriented chain model. Runtime links register callbacks, participate in event processing, and release resources through a common lifecycle.

```mermaid
flowchart TD
    app["Microstack Components"] --> api["ILib Parser APIs"]
    api --> chain["Chain and Event Runtime"]
    api --> parsing["HTTP, XML, URI, and Text Parsing"]
    api --> memory["Memory and Collection Utilities"]
    api --> transport["Transport and Socket Abstractions"]
    api --> platform["Platform and Thread Helpers"]
    chain --> platform
    parsing --> memory
    transport --> platform
```

## Data Flow

Network or file input is represented through shared buffers and parser structures. The runtime dispatches work through chain links, while utility layers manage ownership, conversion, timing, and diagnostics.

```mermaid
sequenceDiagram
    participant Source as Input Source
    participant Transport as Transport Layer
    participant Chain as ILib Chain
    participant Parser as Parser APIs
    participant Consumer as Microstack Consumer

    Source->>Transport: Provide bytes or readiness event
    Transport->>Chain: Notify registered link
    Chain->>Parser: Parse packet or document data
    Parser-->>Chain: Return structured result
    Chain->>Consumer: Invoke component callback
    Consumer-->>Chain: Release or retain resources
```

## Core Components Documentation

### Microstack Parsers Ilibparsers

The `microstack-parsers-ilibparsers` component documents the implementation and utility layer in `microstack/ILibParsers.c`. Its scope includes:

- Event-chain links, callbacks, and timers
- Memory ownership and allocation helpers
- Linked lists, hash tables, and other collections
- HTTP packet and field parsing
- XML nodes and attributes
- URI, address, and encoding utilities
- File, thread, synchronization, and diagnostic helpers

### Microstack Parsers Ilibparsers 2

The `microstack-parsers-ilibparsers-2` component documents the shared interfaces in `microstack/ILibParsers.h`. Core structures include:

- `ILibChain_Link`
- `ILibChain_ReadEx_data`
- `ILibChain_WriteEx_data`
- `ILibHTTPPacket`
- `ILibMemory_Header`
- `ILibTransport`
- `ILibXMLAttribute`
- `ILibXMLNode`
- `packetheader`
- `packetheader_field_node`
- `parser_result`
- `parser_result_field`
- Platform socket and time structures

Together, these components define the contracts used by Microstack runtime modules for portable asynchronous execution and protocol processing.

## Repository Structure

```text
microstack/
├── ILibParsers.c
├── ILibParsers.h
├── microstack-parsers-ilibparsers
└── microstack-parsers-ilibparsers-2
```

The module is implemented in the repository's `microstack` directory and serves as shared infrastructure for related Microstack networking and service components.