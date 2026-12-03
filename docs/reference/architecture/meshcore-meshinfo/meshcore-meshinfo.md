# Meshcore Meshinfo

The Meshcore Meshinfo module provides platform-specific system and network inspection for MeshAgent. Its primary output is a compact JSON document describing local network interfaces, including addresses, masks, gateways, hardware addresses, DNS suffixes, and selected interface metadata. The module also exposes platform-specific power-state operations.

The implementation is concentrated in `meshcore/meshinfo.c` and is compiled through conditional platform branches. Windows uses Winsock and IP Helper APIs, while POSIX targets use sockets, interface `ioctl` calls, and Linux procfs data. The module relies on MicroStack parser and crypto utility APIs for parsing and address conversion.

## Responsibilities

Meshcore Meshinfo has four closely related responsibilities:

- Discover local network interfaces and serialize them as JSON.
- Resolve default DNS suffix and gateway information on POSIX systems.
- Resolve gateway MAC addresses using Windows ARP APIs or the POSIX ARP cache.
- Translate agent power-state requests into operating-system operations where supported.

The module is an implementation component rather than a standalone service. Callers allocate or receive the JSON response through `MeshInfo_GetSystemInformation`, then consume the resulting `netif` collection as part of broader agent telemetry or control flows.

## Architecture Overview

```mermaid
flowchart TD
    Caller["MeshAgent Caller"] --> Info["MeshInfo_GetSystemInformation"]
    Info --> Interfaces["info_GetLocalInterfaces"]
    Interfaces --> Platform{{"Platform Build"}}
    Platform --> Windows["Windows Adapter APIs"]
    Platform --> Posix["POSIX Socket and Procfs APIs"]
    Windows --> Json["Network Interface JSON"]
    Posix --> Json
    Json --> Response["netif JSON Response"]
    Caller --> Power["MeshInfo_PowerState"]
    Power --> PowerPlatform{{"Power-State Backend"}}
    PowerPlatform --> WinPower["Windows Power APIs"]
    PowerPlatform --> UnixPower["Unix Reboot or Sleep APIs"]
```

The source uses compile-time selection rather than a runtime platform abstraction. This keeps each platform path close to its native APIs, but means that field availability and power-state behavior differ by target.

## Component Relationships

The five indexed structures in the module represent both external operating-system data and the parser data used to inspect text files:

| Component | Role in Meshcore Meshinfo |
| --- | --- |
| `ifconf` | Holds the POSIX interface enumeration buffer passed to `SIOCGIFCONF`. |
| `ifreq` | Represents an individual POSIX interface request and carries names, addresses, flags, hardware addresses, and masks. |
| `sockaddr_in` | Interprets IPv4 interface addresses and subnet masks before conversion to text. |
| `parser_result` | Represents a tokenized result when parsing `/etc/resolv.conf` or `/proc/net/route`. |
| `parser_result_field` | Represents one token or line in a parser result and provides traversal through parsed fields. |

The `ifconf`, `ifreq`, and `sockaddr_in` structures come from the host networking headers. `parser_result` and `parser_result_field` are supplied by the MicroStack parser implementation. The module also uses MicroStack crypto/address helpers, especially `ILibInet_pton`, `ILibInet_ntop`, and `ILIBCRITICALEXIT`.

```mermaid
flowchart LR
    Ifconf["ifconf Enumeration"] --> Ifreq["ifreq Interface Record"]
    Ifreq --> Sockaddr["sockaddr_in IPv4 Data"]
    Resolv["resolv.conf"] --> Parser["parser_result"]
    Route["proc/net/route"] --> Parser
    Parser --> Fields["parser_result_field"]
    Ifreq --> Json["Serialized Interface"]
    Fields --> Json
```

## System Information Flow

`MeshInfo_GetSystemInformation` creates a 64 KiB working buffer and starts the response with a `netif` array. It delegates interface discovery to `info_GetLocalInterfaces`, appends the closing JSON syntax, and shrinks the allocation to the exact response length. If allocation, discovery, or serialization fails, it frees the buffer and returns no result.

```mermaid
sequenceDiagram
    participant Caller
    participant MeshInfo
    participant Platform
    participant OS
    Caller->>MeshInfo: Request system information
    MeshInfo->>MeshInfo: Allocate response buffer
    MeshInfo->>Platform: Enumerate local interfaces
    Platform->>OS: Query adapters or interface ioctls
    OS-->>Platform: Interface metadata
    Platform->>Platform: Resolve gateway, DNS, and MAC data
    Platform-->>MeshInfo: Append interface JSON
    MeshInfo-->>Caller: Return netif JSON text
```

The serialized top-level shape is:

```json
{
  "netif": [
    {
      "name": "interface-name",
      "v4addr": "192.0.2.10",
      "v4mask": "255.255.255.0",
      "v4gateway": "192.0.2.1",
      "gatewaymac": "001122aabbcc",
      "mac": "001122aabbcc",
      "dnssuffix": "example.invalid",
      "type": "6"
    }
  ]
}
```

The example shows fields emitted by the implementation, not a promise that every field appears on every platform. Fields are conditional on operating-system APIs, available data, interface naming, and successful lookups.

## Windows Interface Discovery

The Winsock 2 path implements `info_GetLocalInterfaces` with Windows IP Helper APIs:

1. `GetAdaptersInfo` obtains adapter records, including adapter type, IPv4 address, mask, gateway, and physical address.
2. `GetAdaptersAddresses` obtains richer adapter metadata, including the friendly name, description, DNS suffix, gateways, and prefixes.
3. Adapter records are matched by interface index.
4. Each adapter is serialized as one JSON object.
5. `SendARP` attempts to resolve the gateway hardware address.
6. Allocated adapter buffers are released before returning.

Windows records can include:

- `type`, from the adapter type reported by the operating system.
- `name`, from the adapter friendly name.
- `desc`, from the adapter description.
- `mac`, when the physical address length is six bytes.
- `dnssuffix`, when a DNS suffix is available.
- `v4addr`, `v4mask`, and `v4gateway`, from the adapter's IPv4 lists.
- `gatewaymac`, when ARP returns a six-byte address.

The `_MINCORE` configuration disables this discovery path and returns zero. Allocation or adapter-query failures also return zero, allowing the caller to discard the incomplete response.

## POSIX Interface Discovery

The POSIX path uses an IPv4 datagram socket and `SIOCGIFCONF` to obtain the interface list. It then performs additional `ioctl` calls for each candidate interface:

- `SIOCGIFFLAGS` verifies that interface metadata can be read.
- Loopback interfaces whose names begin with `lo` are skipped.
- `SIOCGIFHWADDR` supplies the hardware address when available.
- `SIOCGIFADDR` supplies the IPv4 address.
- `SIOCGIFNETMASK` supplies the IPv4 subnet mask.

The implementation skips duplicate interface records and uses a grow-until-stable allocation strategy for the `ifconf` request buffer. It closes the socket and frees the request buffer on the normal return path.

The current interface classification is intentionally limited. Names beginning with `eth` receive type `6`; wireless classification is present only as a commented TODO. IPv6 discovery is not implemented in the shown code.

The `NACL` and `_FREEBSD` configurations return zero from the POSIX interface function. This makes the feature unavailable on those configurations rather than attempting to use unsupported interface APIs.

## POSIX Supporting Lookups

### Reading Variable-Length Files

`utilx_readfile2` reads a file in 1,023-byte chunks into a dynamically growing buffer. It is used for procfs and resolver files whose lengths are not assumed in advance. The returned buffer is NUL-terminated and must be released by the caller.

### DNS Suffix Lookup

`info_GetDefaultFqdn` reads `/etc/resolv.conf`, splits it into lines, then splits each line on spaces. It searches for a `domain` directive and returns the following token as the default DNS suffix. The `ifname` argument is currently ignored, as indicated by the source TODO, so the result is system-wide rather than interface-specific.

### Default Gateway Lookup

`info_GetDefaultGateway` reads `/proc/net/route`, skips the header, and tokenizes route records on tab characters. It selects a record whose interface name matches the requested interface and whose destination is `00000000`, then converts the hexadecimal gateway value into four bytes. Endianness is corrected when needed before the address is formatted with `ILibInet_ntop`.

This lookup is IPv4-only. A missing route, malformed route record, or nonmatching interface produces no gateway field.

### Gateway Hardware Address Lookup

`info_GetHwAddress` reads `/proc/net/arp` and searches for the requested IPv4 address. It validates expected colon positions in the MAC representation, converts six hexadecimal octets, and returns a newly allocated six-byte address. The implementation rejects overly long addresses and `0.0.0.0`.

The POSIX `SendARP` wrapper converts the destination address to text and delegates to `info_GetHwAddress`. IPv6 support is explicitly marked as a TODO.

## JSON Output Contract

The interface serializer builds JSON directly with formatted string operations. Objects are comma-separated and enclosed in the `netif` array. The output is successful only when at least one interface record is emitted and the final buffer operations do not report an error.

Important behavior for consumers:

- A zero return from `info_GetLocalInterfaces` causes `MeshInfo_GetSystemInformation` to free the response and return zero.
- Optional properties are omitted when their platform lookup fails or produces no data.
- The response is text, not a parser object; callers must parse the returned JSON themselves.
- The implementation uses a fixed 65,536-byte working allocation before shrinking the result, so unusually large interface inventories may be constrained by that limit.
- Values are inserted through formatted output rather than a JSON builder. Callers should treat the response as an implementation-generated payload and validate it before forwarding it externally.

## Power-State Control

`MeshInfo_PowerState` maps `AgentPowerStateActions` values to platform operations.

### Windows

On regular Windows builds, the implementation can handle display activation, keep-awake requests, beeps, logoff, shutdown, reboot, sleep, and hibernation. Shutdown-related operations acquire the process shutdown privilege, perform the requested operation, restore privilege state, and close the token handle. The `force` argument affects forced logoff and sleep or hibernation behavior. Ctrl+Alt+Delete is available only when `_LINKVM` supplies the KVM helper.

On `_MINCORE`, only shutdown and reboot are implemented through `InitiateSystemShutdownEx`; other actions are unavailable.

### Unix-Like Targets

The non-Windows path treats several actions as no-ops, including display activation, keep-awake, beep, Ctrl+Alt+Delete, and logoff. Shutdown and reboot use platform-specific reboot calls where available, or Linux reboot syscalls on the general Linux path. Linux hibernation uses `LINUX_REBOOT_CMD_SW_SUSPEND` when that constant is available. macOS sleep is represented with I/O Kit calls in the source branch, while Android includes reboot and optional vibration or flash integrations.

VxWorks and FreeBSD use a stub that returns zero. Unsupported or unimplemented actions therefore report failure rather than pretending that a state transition occurred.

```mermaid
flowchart TD
    Request["Power-State Request"] --> Action{{"Supported Action?"}}
    Action -->|"No"| Failure["Return 0"]
    Action -->|"Yes"| Platform{{"Target Platform"}}
    Platform --> Win["Windows Privilege and Power API"]
    Platform --> Unix["Unix Reboot or Sleep API"]
    Platform --> Stub["Unsupported Target Stub"]
    Win --> Result["Return Success or Failure"]
    Unix --> Result
    Stub --> Failure
```

## Error Handling and Resource Ownership

The module follows a mostly explicit ownership model:

- `MeshInfo_GetSystemInformation` owns the response buffer and transfers it to the caller only on success.
- POSIX file readers allocate file contents for the caller, and lookup functions release temporary parser and file buffers before returning.
- Windows adapter buffers are released on both successful completion and most query-failure paths.
- Temporary gateway and MAC buffers are freed after each field is serialized.
- Critical allocation failures call `ILIBCRITICALEXIT` rather than returning an ordinary error.
- Platform query failures generally produce a zero return or omit the affected optional field.

When maintaining this code, failure paths should preserve the invariant that a returned response is either a complete, NUL-terminated JSON string or no response at all.

## Portability Boundaries

The following boundaries are visible in the implementation:

- The file is guarded against Apple builds at the outermost level, even though Apple-specific power branches appear in the non-Windows implementation section.
- Interface discovery is IPv4-oriented. IPv6 structures may be present in shared platform headers, but this module does not enumerate IPv6 interface data in the shown implementation.
- POSIX gateway and ARP discovery depends on Linux files under `/proc` and is not generally portable to every POSIX operating system.
- FreeBSD and Native Client configurations intentionally disable local-interface discovery or power operations.
- Wireless interface type detection is not enabled.
- JSON escaping is not handled by a dedicated encoder, so names and descriptions containing JSON-sensitive characters require care when this module is extended.

## Maintenance Guidance

Changes to this module should preserve the platform separation and the output field names consumed by MeshAgent callers. New fields should be added consistently to both the Windows and POSIX serializers when equivalent data is available. Any IPv6 implementation should define how addresses, prefixes, gateways, and gateway hardware addresses are represented without changing the existing IPv4 contract.

Before changing allocation sizes or serialization behavior, test systems with multiple adapters, missing gateways, missing resolver configuration, long adapter names, and interfaces that expose no hardware address. Power-state changes should be tested separately on each supported operating system because the same action can be a real system transition, a no-op, or an unsupported operation depending on the build target.

## Summary

Meshcore Meshinfo is the MeshAgent boundary between platform networking and agent-readable system metadata. Its interface path discovers local adapters and emits a compact `netif` JSON payload, while its power path translates agent actions into native operating-system controls. The module is intentionally lightweight and platform-aware, but its current contract is primarily IPv4 and includes Linux-specific resolver, route, and ARP lookups on POSIX systems.
