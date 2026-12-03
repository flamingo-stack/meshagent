# Microscript Eventemitter

The Microscript Eventemitter module provides the native C integration layer for event-driven behavior inside the Duktape JavaScript runtime. It owns an emitter context, exposes listener-management helpers, bridges native callbacks to JavaScript functions, supports one-shot and prepended listeners, and can forward events between emitter objects.

The module is centered on `ILibDuktape_EventEmitter`. Its public interface is declared in `microscript/ILibDuktape_EventEmitter.h` and is designed to be used by other Microscript modules that need asynchronous notifications or JavaScript-compatible event semantics.

## Purpose And Scope

Microscript Eventemitter addresses four integration concerns:

- **Emitter ownership:** Associates an event emitter with a Duktape context and an underlying native object.
- **Listener registration:** Adds regular or one-shot callbacks, including callbacks implemented as native Duktape C functions.
- **Event dispatch:** Creates events, invokes JavaScript `emit` methods, and exposes return-value retrieval helpers.
- **Event composition:** Adds hooks and forwards events from one emitter to another, including renamed target events.

The header exposes the contract and data required by callers. The exact listener storage layout, callback ordering details, and cleanup implementation are private to the implementation.

## Architectural Position

Microscript Eventemitter sits between Duktape and native Microscript components. Duktape supplies the JavaScript execution context and callable functions; the event emitter stores the native association and listener bookkeeping; consumers use the API to publish or subscribe to events.

```mermaid
flowchart LR
    NativeConsumer["Native Microscript Consumer"] -->|"Register or Emit"| EventEmitter["ILibDuktape EventEmitter"]
    EventEmitter -->|"Duktape API Calls"| Duktape["Duktape Context"]
    Duktape -->|"Invoke JavaScript Listeners"| JavaScript["Microscript JavaScript Code"]
    EventEmitter -->|"Optional Forwarding"| OtherEmitter["Target Event Emitter"]
    EventEmitter -->|"Synchronization"| SpinLock["Listener Count Spin Lock"]
```

The module is a foundational event primitive rather than a transport or scheduler. Modules such as streams, networking, process integration, and script containers can build higher-level behavior on top of it, but this interface does not itself define network protocols, thread scheduling, or event payload schemas.

## Core Data Structure

### `ILibDuktape_EventEmitter`

`ILibDuktape_EventEmitter` is the native state object associated with one Duktape event emitter.

| Field | Type | Responsibility |
| --- | --- | --- |
| `ctx` | `duk_context *` | Duktape context used to inspect objects and invoke JavaScript functions. |
| `object` | `void *` | Native object associated with the emitter. The header does not constrain its concrete type. |
| `table` | `void *` | Opaque listener or event table storage. |
| `retValTable` | `void *` | Opaque storage for event return values. |
| `lastReturnValue` | `void *` | Opaque reference to the most recently available return value. |
| `listenerCountTable` | `const char *` | Key or table identifier used for listener-count bookkeeping. |
| `listenerCountTableLength` | `size_t` | Length associated with `listenerCountTable`. |
| `listenerCountTableLock` | `ILibSpinLock` | Synchronizes listener-count bookkeeping. |
| `eventType` | `ILibDuktape_EventEmitter_Types` | Identifies explicit or implicit event behavior. |

The structure intentionally keeps several members opaque. Consumers should use the API functions instead of modifying tables or return-value state directly.

## Event Types And Callback Contracts

The `ILibDuktape_EventEmitter_Types` enumeration defines two modes:

- `ILibDuktape_EventEmitter_Type_EXPLICIT` (`0`): an explicitly configured event emitter.
- `ILibDuktape_EventEmitter_Type_IMPLICIT` (`1`): an implicitly configured event emitter.

The header does not document behavioral differences beyond these labels, so callers should preserve the value returned or established by the implementation rather than assuming that the modes are interchangeable.

Native event callbacks use this signature:

```c
typedef void(*ILibDuktape_EventEmitter_Handler)(
    duk_context *ctx,
    void *object,
    char *eventName,
    void *duk_eventArgs
);
```

Hook callbacks use a different signature and observe listener-related operations:

```c
typedef void(*ILibDuktape_EventEmitter_HookHandler)(
    ILibDuktape_EventEmitter *sender,
    char *eventName,
    void *hookedCallback
);
```

Event names are mutable `char *` parameters in the C interface. Callers should provide valid, null-terminated event-name strings for the duration required by the invoked operation.

## Lifecycle

A typical emitter lifecycle is:

```mermaid
stateDiagram-v2
    [*] --> Created
    Created --> Initialized: "Create and initialize"
    Initialized --> Listening: "Add listeners"
    Listening --> Listening: "Emit or forward events"
    Listening --> Initialized: "Remove listeners"
    Initialized --> [*]: "Release through implementation lifecycle"
```

`ILibDuktape_EventEmitter_Create()` allocates or establishes the native association for a Duktape context. `ILibDuktape_EventEmitter_Init()` initializes the event-emitter integration in a Duktape context, including the JavaScript-facing behavior used by the helper macros. Lookup functions retrieve an emitter from a Duktape stack index, from `this`, from the current stack value, or from an object heap pointer.

The header does not expose a destroy function. Cleanup is therefore expected to be managed by the implementation's Duktape lifetime and finalization behavior. The reserved finalizer key `ILibDuktape_EventEmitter_FinalizerDebugMessage` indicates that finalization diagnostics are part of the implementation's internal protocol.

## Listener Management

### Registering Listeners

The API supports native callback references and Duktape C functions:

- `ILibDuktape_EventEmitter_AddOn()` adds a native event handler associated with a heap pointer.
- `ILibDuktape_EventEmitter_AddOnEx()` adds a Duktape C function using a Duktape stack index.
- `ILibDuktape_EventEmitter_AddOnce()` registers a native handler for one invocation.
- `ILibDuktape_EventEmitter_AddOnceEx()` and `ILibDuktape_EventEmitter_AddOnceEx3()` provide one-shot registration for Duktape C functions.
- `ILibDuktape_EventEmitter_PrependOnce()` adds a one-shot callback at the front of the listener sequence.

The `AddOn_Infrastructure` macro is a specialized path for infrastructure callbacks. It prepares a JavaScript `on` method call, marks the callback with the reserved infrastructure property, invokes the method, and removes the call result from the Duktape stack.

### Querying And Removing Listeners

`ILibDuktape_EventEmitter_HasListeners2()` checks whether an event has listeners and accepts a caller-provided default value. The `ILibDuktape_EventEmitter_HasListeners` macro supplies `0` as that default, while `ILibDuktape_EventEmitter_HasListenersEx` first resolves the emitter from a Duktape stack index.

`ILibDuktape_EventEmitter_RemoveAllListeners()` corresponds to the JavaScript `EventEmitter.removeAllListeners()` operation. Its `eventName` argument allows the implementation to remove listeners for a selected event; callers should follow the implementation's handling for a null or special event name because that behavior is not specified in the header.

### Hooks

`ILibDuktape_EventEmitter_AddHook()` registers an `ILibDuktape_EventEmitter_HookHandler` for an event. `ILibDuktape_EventEmitter_ClearHook()` removes the hook. Hooks are useful when native code needs visibility into listener attachment or callback association without becoming the event listener itself.

## Event Dispatch And Return Values

`ILibDuktape_EventEmitter_CreateEventEx()` creates an event with a virtual dispatcher. This is the native-side setup operation for events whose dispatch is represented through the Duktape-facing emitter object.

The setup macros reduce repetitive Duktape stack manipulation:

- `ILibDuktape_EventEmitter_SetupEmit()` prepares an emitter's `emit` method and pushes the event name.
- `ILibDuktape_EventEmitter_SetupEmitEx()` prepares a method call from an existing Duktape stack index.
- `ILibDuktape_EventEmitter_SetupOn()` prepares the `on` method.
- `ILibDuktape_EventEmitter_SetupPrependOnce()` prepares `prependOnceListener`.
- `ILibDuktape_EventEmitter_SetupRemoveListener()` prepares `removeListener`.
- `ILibDuktape_EventEmitter_GetEmitReturn()` prepares `emit_returnValue`, supplies the event name, and calls it. If that protected call fails, the macro pushes `null` as the fallback result.

A dispatch therefore crosses the native and JavaScript boundary as follows:

```mermaid
sequenceDiagram
    participant Native as Native Consumer
    participant Emitter as Event Emitter
    participant Duktape as Duktape Context
    participant Listener as JavaScript Listener
    Native->>Emitter: Prepare event and event name
    Emitter->>Duktape: Invoke emit method
    Duktape->>Listener: Dispatch listener callbacks
    Listener-->>Duktape: Return callback result
    Duktape-->>Emitter: Complete dispatch
    Emitter-->>Native: Expose return value when requested
```

The event-emitter structure includes `retValTable` and `lastReturnValue` because the API supports retrieving dispatch results. The header does not define whether multiple listener return values are aggregated, replaced, or otherwise transformed; consumers should use `ILibDuktape_EventEmitter_GetEmitReturn()` rather than reading opaque fields.

## Event Forwarding

Event forwarding connects a source event to a target emitter. `ILibDuktape_EventEmitter_ForwardEventEx()` performs forwarding using source and target Duktape stack indexes. `ILibDuktape_EventEmitter_ForwardEvent()` forwards from a source event name to a target event name, allowing event renaming. `ILibDuktape_EventEmitter_DeleteForwardEvent()` removes a previously configured source forwarding relationship.

```mermaid
flowchart TD
    Source["Source Emitter"] -->|"source event"| Forwarder["Forwarding Configuration"]
    Forwarder -->|"target event"| Target["Target Emitter"]
    Target -->|"emit"| TargetListeners["Target Listeners"]
```

Forwarding is a composition mechanism: it does not require the source and target objects to share a native implementation, provided both are addressable through the Duktape context and the expected emitter methods.

## Public API Reference

### Creation And Lookup

| Function | Role |
| --- | --- |
| `ILibDuktape_EventEmitter_Create(duk_context *ctx)` | Creates an emitter for a Duktape context. |
| `ILibDuktape_EventEmitter_GetEmitter(duk_context *ctx, duk_idx_t i)` | Resolves an emitter from a Duktape stack index. |
| `ILibDuktape_EventEmitter_GetEmitter_fromThis(duk_context *ctx)` | Resolves the emitter represented by the current JavaScript `this` value. |
| `ILibDuktape_EventEmitter_GetEmitter_fromCurrent(ctx)` | Macro alias that resolves the emitter at stack index `-1`. |
| `ILibDuktape_EventEmitter_GetEmitter_fromObject(duk_context *ctx, void *objHeapptr)` | Resolves an emitter from an object heap pointer. |
| `ILibDuktape_EventEmitter_Init(duk_context *ctx)` | Initializes the Duktape event-emitter integration. |

### Listener And Hook Operations

| Function | Role |
| --- | --- |
| `ILibDuktape_EventEmitter_AddOn` / `AddOnEx` | Adds a persistent native or Duktape callback. |
| `ILibDuktape_EventEmitter_AddOnce` / `AddOnceEx` / `AddOnceEx3` | Adds a callback that is removed after one dispatch. |
| `ILibDuktape_EventEmitter_PrependOnce` | Adds a one-shot callback at the front of the listener order. |
| `ILibDuktape_EventEmitter_HasListeners2` | Tests listener presence with an explicit default result. |
| `ILibDuktape_EventEmitter_RemoveAllListeners` | Removes listeners through the emitter's JavaScript-compatible operation. |
| `ILibDuktape_EventEmitter_AddHook` | Adds a native hook handler. |
| `ILibDuktape_EventEmitter_ClearHook` | Clears a native hook handler. |

### Dispatch And Forwarding Operations

| Function | Role |
| --- | --- |
| `ILibDuktape_EventEmitter_CreateEventEx` | Creates an event with a virtual dispatcher. |
| `ILibDuktape_EventEmitter_ForwardEventEx` | Configures forwarding using Duktape stack indexes. |
| `ILibDuktape_EventEmitter_ForwardEvent` | Configures forwarding, optionally renaming the event. |
| `ILibDuktape_EventEmitter_DeleteForwardEvent` | Deletes a forwarding configuration. |

## Integration Guidance

When integrating a native module with Microscript Eventemitter:

1. Initialize the Duktape event-emitter support before creating or exposing emitter-backed objects.
2. Retain the returned emitter association and use lookup helpers when entering from a Duktape callback.
3. Prefer `AddOn` for persistent native handlers and `AddOnce` for bounded lifecycle notifications.
4. Use the setup macros to preserve the expected Duktape stack order when invoking JavaScript methods.
5. Check return values from functions that return `int`; a non-success result should be handled by the caller.
6. Treat `table`, `retValTable`, and `lastReturnValue` as opaque implementation state.
7. Remove listeners or forwarding rules when the owning native object is no longer active.
8. Avoid retaining Duktape heap pointers beyond the lifetime guaranteed by the implementation.

## Threading And Safety Considerations

Listener-count bookkeeping has an `ILibSpinLock`, which indicates synchronization around that portion of the emitter state. This does not make arbitrary Duktape access thread-safe. Duktape operations should remain on the context's supported execution thread, and native callers should coordinate with the owning event loop before invoking JavaScript methods.

Event names and callback pointers cross the C and JavaScript boundary. They must remain valid for the operation in which they are used, and callback code should not assume that opaque emitter tables can be accessed directly. One-shot listeners are especially useful for preventing stale callback registrations when a native operation has a single completion notification.

## Failure And Cleanup Boundaries

The API uses integer return values for several registration and forwarding operations, allowing callers to detect setup failures. The `GetEmitReturn` macro explicitly converts a failed protected Duktape call into a `null` value, so callers must distinguish a valid null result from a failed callback invocation if that distinction matters to their application.

The public header does not provide an explicit destructor or a detailed error enumeration. Cleanup, finalization, error reporting, and the lifetime of heap pointers are implementation responsibilities governed by the Duktape integration.

## Summary

Microscript Eventemitter is the event bridge for native Microscript components embedded in Duktape. Its single core state structure binds a Duktape context to native ownership, listener storage, return-value bookkeeping, and event mode. The API covers creation, lookup, persistent and one-shot listeners, listener queries, hooks, JavaScript method invocation, return-value retrieval, and event forwarding. Higher-level modules can use these primitives to expose consistent event-driven interfaces without duplicating Duktape stack and callback plumbing.
