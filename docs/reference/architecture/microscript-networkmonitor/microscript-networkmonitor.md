# Microscript Networkmonitor

The Microscript Networkmonitor module exposes host network-interface changes to the Duktape-based Microscript runtime. It combines a JavaScript-facing event emitter with the Microstack IP address monitor and an address set maintained in native code. The module reports that an address set changed, then identifies addresses that were added or removed.

The implementation is contained in `microscript/ILibDuktape_NetworkMonitor.c`. Its primary component is `ILibDuktape_NetworkMonitor`, a native state object associated with the Duktape object registered under the `NetworkMonitor` module name.

## Purpose and Scope

Microscript Networkmonitor has four responsibilities:

- Register the `NetworkMonitor` module with the Duktape module-search system.
- Capture the initial set of active interface addresses from Duktape's `os.networkInterfaces()` result.
- Subscribe to Microstack address-monitor notifications and translate them into Duktape events.
- Release the address set and detach the native monitor when the JavaScript object is finalized.

The module does not itself open application sockets, perform DNS lookups, or transmit network data. It observes local interface-address state and publishes change notifications to script code.

## Architecture Overview

The module is a boundary adapter between three execution domains: Duktape, the Microstack chain, and native address-set bookkeeping.

```mermaid
flowchart LR
    Script["Microscript application"] -->|"require NetworkMonitor"| Search["Duktape module search"]
    Search --> Push["ILibDuktape_NetworkMonitor_PUSH"]
    Push --> Emitter["Duktape event emitter"]
    Push --> AddressMonitor["Microstack IP address monitor"]
    Push --> Snapshot["Initial address snapshot"]
    AddressMonitor -->|"native update callback"| Sink["ILibDuktape_NetworkMonitor_EventSink"]
    Sink --> Emitter
    Sink --> Compare["Compare address tables"]
    Compare --> Emitter
    Emitter --> Script
```

### Native State

`ILibDuktape_NetworkMonitor` stores the resources needed throughout the object's lifetime:

| Field | Role |
| --- | --- |
| `ctx` | Duktape context used to evaluate the operating-system interface list and emit script events. |
| `emitter` | Native event-emitter state and the JavaScript object receiving `change`, `add`, and `remove`. |
| `addressMonitor` | Microstack `ILibIPAddressMonitor` handle registered on the host chain. |
| `addressTable` | Hashtable containing the last known set of active interface addresses. |

The native state is stored in a fixed Duktape buffer attached to the JavaScript object. The property key is `\xFF_ILibDuktape_NetworkMonitor`, which keeps the implementation pointer hidden from ordinary script property enumeration.

## Initialization and Registration

`ILibDuktape_NetworkMonitor_Init()` registers a module-search handler named `NetworkMonitor`. When Duktape resolves that module, the handler invokes `ILibDuktape_NetworkMonitor_PUSH()`.

`ILibDuktape_NetworkMonitor_PUSH()` performs the following operations:

1. Pushes a new JavaScript object onto the Duktape stack.
2. Allocates a fixed buffer large enough for `ILibDuktape_NetworkMonitor` and clears it.
3. Creates the native event emitter and associates it with the object.
4. Creates an `ILibIPAddressMonitor` on the supplied Microstack chain.
5. Registers the `change`, `add`, and `remove` events.
6. Installs the native finalizer.
7. Builds the initial active-address table.

The initial address snapshot is taken after the monitor is created. This gives later callbacks a baseline against which the next enumeration can be compared.

## Building the Address Snapshot

`ILibDuktape_NetworkMonitor_CreateTable()` evaluates the Duktape expression `require('os').networkInterfaces();`. It expects an object whose properties represent interface names and whose values are arrays of interface-address records.

For every record, the function selects entries that satisfy both conditions:

- The record has an `address` property.
- The record's `status` property is `up`, defaulting to `up` when the property is absent through the helper's default-value behavior.

The address string is inserted into an `ILibHashtable` as a set member. The stored value is the constant pointer `0x01`; the value is not used as address metadata. Consequently, the module tracks presence or absence of an address, rather than interface name, address family, prefix length, or any other record field.

```mermaid
flowchart TD
    Start["Enumerate os.networkInterfaces()"] --> Adapter["Visit each interface property"]
    Adapter --> Records["Visit each address record"]
    Records --> Valid{{"Has address and is up?"}}
    Valid -->|"No"| Next["Continue enumeration"]
    Valid -->|"Yes"| Store["Insert address into hashtable"]
    Store --> Next
    Next --> More{{"More records?"}}
    More -->|"Yes"| Records
    More -->|"No"| Result["Return address set"]
```

If evaluating the Duktape expression fails, the code reports the uncaught exception with the `NetworkMonitor:` prefix and removes the failed evaluation result from the stack. Successful enumeration creates and returns a new hashtable.

## Event Model

The module creates three events on the emitter object:

| Event | When it is emitted | Payload |
| --- | --- | --- |
| `change` | At the beginning of every native address-monitor callback. | No address argument. |
| `add` | For an address present in the new snapshot but absent from the previous snapshot. | The address string. |
| `remove` | For an address present in the previous snapshot but absent from the new snapshot. | The address string. |

The callback emits `change` before rebuilding and comparing the address tables. It then emits `add` events for new addresses and `remove` events for addresses that disappeared. Event callbacks are invoked through Duktape's protected method-call API. If a script listener throws, the module reports the exception with an operation-specific prefix and continues native cleanup.

The event ordering for one native update is therefore:

```mermaid
sequenceDiagram
    participant Monitor as "IP address monitor"
    participant Sink as "NetworkMonitor callback"
    participant JS as "Duktape event emitter"
    participant OS as "Duktape os module"
    participant Old as "Previous address table"
    participant New as "New address table"
    Monitor->>Sink: "Address state update"
    Sink->>JS: "Emit change"
    Sink->>OS: "Enumerate networkInterfaces()"
    OS-->>New: "Active address set"
    Sink->>New: "Find addresses absent from previous set"
    New->>JS: "Emit add(address) for each new address"
    Sink->>Old: "Find addresses absent from new set"
    Old->>JS: "Emit remove(address) for each removed address"
    Sink->>Old: "Destroy previous table"
    Sink->>Sink: "Replace previous table with new table"
```

## Change Detection

`ILibDuktape_NetworkMonitor_EventSink()` receives the monitor callback and its `ILibDuktape_NetworkMonitor` state. It creates a new table from the current Duktape interface view, then performs two directional set differences:

1. Enumerate the new table. If an address is not in the old table, emit `add` with that address.
2. Enumerate the old table. If an address is not in the new table, emit `remove` with that address.

After both passes, the old table is destroyed and the new table becomes the retained baseline. This replacement means each callback compares only the latest observed state with the immediately preceding state.

```mermaid
flowchart TD
    Update["Native network update"] --> Change["Emit change"]
    Change --> Current["Create current address table"]
    Current --> Added["Current minus previous"]
    Added --> AddEvents["Emit add(address)"]
    AddEvents --> Removed["Previous minus current"]
    Removed --> RemoveEvents["Emit remove(address)"]
    RemoveEvents --> Destroy["Destroy previous table"]
    Destroy --> Replace["Store current as baseline"]
```

Because the key is the address string, a change that preserves the same address text is not reported as an add or remove even if another interface detail changed. Conversely, moving an address between interfaces can be invisible when the resulting address set is unchanged.

## Dependency Relationships

The module's direct dependencies are narrow:

- **Duktape** supplies `duk_context`, stack operations, protected calls, enumeration, fixed buffers, and JavaScript evaluation.
- **`ILibDuktape_EventEmitter`** supplies the JavaScript event object, event registration, and protected event emission.
- **`ILibDuktape_Helpers`** supplies property extraction, native-buffer access, uncaught-exception reporting, finalizer registration, and chain access.
- **`ILibParsers`** supplies the native hashtable and chain lifecycle utilities used for snapshots and cleanup.
- **`ILibIPAddressMonitor`** supplies the platform-aware notification source for local IP-address changes.

The address monitor is a notification source, not the source of address records. The records themselves are reacquired from Duktape's `os.networkInterfaces()` API during initialization and after each notification.

## Lifecycle and Cleanup

The finalizer retrieves the native state from the hidden Duktape property and destroys `addressTable` when it exists. If the Microstack chain is still active, it removes `addressMonitor` from that chain using `ILibChain_SafeRemoveEx()`.

When chain destruction is already in progress, the finalizer returns without attempting an additional chain removal. This avoids modifying a chain that is being torn down while still releasing the owned address table.

```mermaid
stateDiagram-v2
    [*] --> Registered
    Registered --> Active: "PUSH completes"
    Active --> Active: "Address update callback"
    Active --> Finalizing: "Duktape finalizer"
    Finalizing --> [*]: "Destroy table and detach monitor"
    Active --> ChainDestroying: "Chain teardown"
    ChainDestroying --> [*]: "Finalizer skips safe removal"
```

## Error Handling and Operational Considerations

- Duktape evaluation errors are reported through the Microscript uncaught-exception helper. The failed result is popped before returning from snapshot creation.
- Event-listener exceptions are protected by `duk_pcall_method()`. They are reported with `NetworkMonitor.change(): ` or `NetworkMonitor.OnAdd/Remove(): ` context rather than escaping directly through native callback code.
- The address table is a set, so duplicate records for the same address collapse to one entry.
- Only records treated as up are included in snapshots. Consumers should not assume that an omitted address represents a complete interface inventory; it may be down, missing an address field, or unavailable during enumeration.
- The implementation uses a Duktape context from a native monitor callback. Correct operation therefore depends on the callback being delivered in the owning Microstack chain's execution model.
- The module does not expose address metadata. Consumers that need interface names or address-family details must obtain them separately from the operating-system API.

## Source Component Reference

The documented implementation is the `ILibDuktape_NetworkMonitor` component in `microscript/ILibDuktape_NetworkMonitor.c`. The key functions are:

- `ILibDuktape_NetworkMonitor_Init()` — registers the `NetworkMonitor` module handler.
- `ILibDuktape_NetworkMonitor_PUSH()` — creates the JavaScript object and native monitor state.
- `ILibDuktape_NetworkMonitor_CreateTable()` — converts active Duktape interface records into an address set.
- `ILibDuktape_NetworkMonitor_EventSink()` — handles native updates and coordinates event emission.
- `ILibDuktape_NetworkMonitor_EventSink_OnEnumerateCurrent()` — emits one `add` or `remove` event for a set difference.
- `ILibDuktape_NetworkMonitor_Finalizer()` — releases the snapshot and monitor registration.
