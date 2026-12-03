# Microstack Ipaddressmonitor

The Microstack Ipaddressmonitor module provides a platform-specific bridge from operating-system network-address notifications into the Microstack chain. It creates a chain link, watches for local address changes, and invokes a caller-supplied callback when the monitored address set changes.

The implementation is intentionally small and event-driven. Windows uses an overlapped `WSAIoctl` request, while supported POSIX targets use a nonblocking Linux netlink socket and the chain's `PreSelectHandler` and `PostSelectHandler` hooks.

## Purpose and Scope

Microstack Ipaddressmonitor is responsible for:

- Allocating and registering an address-monitor object with an existing Microstack chain.
- Subscribing to operating-system notifications for local interface-address changes.
- Translating platform notifications into one callback, `ILibIPAddressMonitor_Handler`.
- Re-arming the Windows notification after each callback.
- Closing the platform socket when the chain destroys the monitor.

It does not enumerate interfaces, expose address values, or maintain a persistent address database. The callback receives the monitor handle and caller-owned user data; callers that need the current address list must query the relevant platform or networking module after receiving the notification.

## Architecture Overview

The module has three layers: the public creation and callback contract, the platform-specific notification mechanism, and the Microstack chain integration layer.

```mermaid
flowchart TD
    Caller["Caller"] -->|"ILibIPAddressMonitor_Create"| Monitor["Address Monitor"]
    Monitor --> Chain["Microstack Chain"]
    Monitor --> Platform["Platform Notification Source"]
    Platform -->|"Address update"| Dispatch["Platform Dispatch"]
    Dispatch --> Callback["ILibIPAddressMonitor_Handler"]
    Callback --> Caller
    Chain -->|"Destroy"| Cleanup["ILibIPAddressMonitor_Destroy"]
    Cleanup --> Platform
```

### Main Components

| Component | Role |
| --- | --- |
| `_ILibIPAddressMonitor` | Internal state object allocated as a Microstack chain link. |
| `ILibIPAddressMonitor` | Opaque handle exposed to callers. It is implemented as a pointer to the internal object. |
| `ILibIPAddressMonitor_Handler` | Callback type called after an address update is detected. |
| `ILibIPAddressMonitor_Create` | Allocates, configures, and adds the monitor to a chain. |
| `ILibIPAddressMonitor_Destroy` | Closes the platform notification socket during chain teardown. |
| `ILibIPAddressMonitor_PreSelect` | POSIX select preparation hook that adds the netlink socket to the read set. |
| `ILibIPAddressMonitor_PostSelect` | POSIX select completion hook that consumes netlink messages and detects address changes. |
| `ILibIPAddressMonitor_dispatch` | Windows overlapped-I/O completion callback. |
| `ILibIPAddressMonitor_MicrostackThreadDispatch` | Windows chain-thread dispatch routine that invokes the handler and re-arms monitoring. |

## Internal State

The `_ILibIPAddressMonitor` structure embeds `ILibChain_Link`, allowing the monitor to participate in chain scheduling and destruction. Its common fields are:

- `chainLink`: Stores chain metadata and lifecycle hooks.
- `onUpdate`: The caller-provided address-change handler.
- `user`: Opaque caller state passed back to `onUpdate`.

Platform-specific fields are compiled only when address monitoring is enabled:

- On Windows, `mSocket` is the UDP socket used with `SIO_ADDRESS_LIST_CHANGE`, `bytesReturned` receives the asynchronous operation's byte count, and `reserved` points to the `OVERLAPPED` state.
- On supported POSIX targets, `mSocket` is a Linux netlink socket and `addr` is a `sockaddr_nl` configured for route notifications.

The allocation size is exposed through `ILibMemory_IPAddressMonitor_CONTAINER_SIZE`, which is initialized from `sizeof(_ILibIPAddressMonitor)` and passed to `ILibChain_Link_Allocate`.

## Platform Behavior

### Windows

When compiled for Windows without `NO_IPADDR_MONITOR`, creation performs the following operations:

1. Allocates an `OVERLAPPED` object using the Microstack memory allocator.
2. Stores the monitor object in `OVERLAPPED.hEvent` so the completion callback can recover it.
3. Creates an `AF_INET` datagram socket.
4. Starts an asynchronous `WSAIoctl` request using `SIO_ADDRESS_LIST_CHANGE`.
5. Registers `ILibIPAddressMonitor_dispatch` as the completion routine.

When the operating system completes the request successfully, the completion routine schedules `ILibIPAddressMonitor_MicrostackThreadDispatch` on the monitor's parent Microstack chain. The chain-thread routine invokes `onUpdate`, then issues another `SIO_ADDRESS_LIST_CHANGE` request so monitoring continues.

The completion routine checks the Microstack memory canary before using the overlapped object. During destruction, the implementation marks `reserved->hEvent` as null and closes the socket. The source explicitly retains the overlapped allocation because Windows may later reference it after shutdown; freeing it eagerly can cause a crash.

### Linux POSIX Targets

For POSIX builds that are not Apple, FreeBSD, or explicitly disabled, creation:

1. Opens an `AF_NETLINK` datagram socket for `NETLINK_ROUTE`.
2. Sets the socket to nonblocking mode while preserving existing file-status flags.
3. Initializes `sockaddr_nl` with `AF_NETLINK` and subscribes to `RTMGRP_IPV4_IFADDR`.
4. Binds the socket to receive address notifications.
5. Installs the chain's `PreSelectHandler`, `PostSelectHandler`, and `DestroyHandler`.
6. Adds the monitor to the chain.

`ILibIPAddressMonitor_PreSelect` adds the socket to the chain's read descriptor set. When readable, `ILibIPAddressMonitor_PostSelect` receives up to 4096 bytes at a time and walks the netlink messages with `NLMSG_OK` and `NLMSG_NEXT`. It treats `RTM_NEWADDR` and `RTM_DELADDR` as update events. If one or more such messages were found, it invokes `onUpdate` once for that select cycle.

The subscription shown in this source is specifically `RTMGRP_IPV4_IFADDR`; the implementation does not subscribe to an IPv6 address group in this file.

### Disabled and Unsupported Builds

The address-monitor implementation is excluded when `NO_IPADDR_MONITOR` is defined. It is also not enabled by the platform condition for Apple and FreeBSD builds. In those configurations, `ILibIPAddressMonitor_Create` still allocates a chain-link-sized object and returns its opaque handle, but no platform socket, callback state, or destroy hook is configured by the guarded implementation.

This behavior means consumers should treat support as platform- and build-configuration-dependent rather than assuming that every returned handle represents an active operating-system subscription.

## Event Flow

```mermaid
sequenceDiagram
    participant App as Caller
    participant Mon as Address Monitor
    participant OS as Operating System
    participant Chain as Microstack Chain
    App->>Mon: Create(chain, handler, user)
    Mon->>OS: Register address-change notification
    OS-->>Chain: Socket readiness or async completion
    Chain->>Mon: Process notification
    Mon->>Mon: Check for RTM_NEWADDR or RTM_DELADDR
    Mon->>App: Invoke onUpdate(monitor, user)
    Mon->>OS: Re-arm notification on Windows
```

## Creation and Lifecycle

### Creation

The caller supplies a chain, a handler, and an opaque user pointer:

```c
ILibIPAddressMonitor monitor = ILibIPAddressMonitor_Create(
    chain,
    addressChanged,
    applicationState
);
```

The function allocates the internal object with `ILibChain_Link_Allocate`, assigns the metadata string `ILibIPAddressMonitor`, configures the platform watcher when available, installs destruction handling, and adds the object to the supplied chain.

On Linux, a bind failure closes the socket, frees the allocated object, and returns `NULL`. The source does not show equivalent explicit validation for Windows socket creation or `WSAIoctl` failure, so callers should account for platform-specific failure handling when integrating the module.

### Callback Contract

The callback type is:

```c
typedef void(*ILibIPAddressMonitor_Handler)(
    ILibIPAddressMonitor sender,
    void *user
);
```

The callback is notification-oriented rather than data-oriented. No changed interface, address family, add/delete operation, or address payload is passed. A typical handler should therefore use `sender` and `user` to locate application state, then perform a fresh address query if exact state is required.

On Linux, multiple address messages read during one `PostSelect` call are coalesced into one callback. On Windows, each successful completion causes one callback before the request is re-armed.

### Destruction

`ILibIPAddressMonitor_Destroy` is registered as the chain-link destroy handler when monitoring is enabled. It closes the monitor socket and marks the descriptor invalid:

- Windows uses `closesocket` and `INVALID_SOCKET`.
- Linux uses `close` and `-1`.

The destroy path does not invoke the user callback. Applications should not assume that destruction is an address-change event.

## Dependency and Integration Boundaries

Microstack Ipaddressmonitor integrates directly with the following facilities visible in the implementation:

- **Microstack chain:** Provides link allocation, parent-chain scheduling, select hooks, metadata, and destruction registration.
- **Microstack memory helpers:** Provide smart allocation and canary validation for asynchronous state.
- **Windows Winsock and IP Helper APIs:** Provide `SIO_ADDRESS_LIST_CHANGE` and overlapped completion behavior.
- **Linux netlink and rtnetlink APIs:** Provide route/address notifications and message parsing.
- **POSIX descriptor APIs:** Provide `fcntl`, `fd_set`, `FD_SET`, `FD_ISSET`, `recv`, `close`, and socket binding.

The module is a notification adapter, not an address-management service. It does not itself depend on HTTP, WebRTC, cryptography, persistence, or scripting facilities.

## Process Flows

### Linux Notification Processing

```mermaid
flowchart TD
    Ready["Chain reports readable socket"] --> Receive["Receive netlink buffer"]
    Receive --> Messages["Walk netlink messages"]
    Messages --> AddressEvent{{"RTM_NEWADDR or RTM_DELADDR?"}}
    AddressEvent -->|"No"| More["Check next message"]
    AddressEvent -->|"Yes"| Mark["Mark update detected"]
    Mark --> More
    More --> Complete{{"More valid messages?"}}
    Complete -->|"Yes"| Messages
    Complete -->|"No"| Notify{{"Update detected?"}}
    Notify -->|"Yes"| Handler["Invoke onUpdate"]
    Notify -->|"No"| Return["Return to chain"]
    Handler --> Return
```

### Windows Notification Processing

```mermaid
flowchart TD
    Completion["WSAIoctl completion"] --> Canary{{"Memory canary valid?"}}
    Canary -->|"No"| Stop["Ignore completion"]
    Canary -->|"Yes"| Status{{"Successful completion and event object?"}}
    Status -->|"No"| Free["Free completion state when appropriate"]
    Status -->|"Yes"| Schedule["Schedule on Microstack thread"]
    Schedule --> Invoke["Invoke onUpdate"]
    Invoke --> Rearm["Issue SIO_ADDRESS_LIST_CHANGE again"]
```

## Operational Considerations

- **Thread context:** Linux callbacks run from the chain's select-processing path. Windows completion handling is explicitly marshalled onto the Microstack thread before calling application code.
- **Callback reentrancy:** The callback is invoked directly from the notification processing path. Handlers should avoid blocking the chain and should follow the surrounding application's callback and teardown conventions.
- **State freshness:** Notifications indicate that the address set changed; they do not identify the new state. Re-query interfaces after the callback.
- **IPv4 scope on Linux:** The current netlink group is `RTMGRP_IPV4_IFADDR`. IPv6 changes are not represented by this subscription in the provided implementation.
- **Build flags:** `NO_IPADDR_MONITOR` disables active monitoring, and Apple and FreeBSD are excluded from the POSIX implementation in this source.
- **Shutdown:** Windows asynchronous completion state has special lifetime requirements. The source intentionally avoids freeing the overlapped object during normal destruction.
- **Error visibility:** Linux bind failure is surfaced through a `NULL` return. Other socket and registration errors are not converted into a documented error code by this API.

## Limitations

The provided implementation has no explicit public function for querying current addresses, changing subscriptions, or distinguishing address additions from removals. It also does not expose an error-reporting callback. These responsibilities belong to the caller or to other networking facilities in the application.

Because the implementation is conditionally compiled, portability depends on both the target operating system and compile-time feature flags. Consumers should verify active monitoring on each supported build rather than relying only on successful object allocation.

## Source Components

The module's documented source components are all defined in `microstack/ILibIPAddressMonitor.c`:

- `_ILibIPAddressMonitor`, the internal monitor state.
- `nlmsghdr`, used to traverse Linux netlink messages.
- `sockaddr`, used when binding the Linux netlink address.
- `sockaddr_nl`, the Linux netlink endpoint configuration.

Together, these components implement the lifecycle, platform notification state, and message-processing path described above.
