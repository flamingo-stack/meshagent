# Microscript Eventemitter Impl

The Microscript Eventemitter Impl module implements the native C side of the `events` module exposed to Microscript through the Duktape JavaScript runtime. It supplies event-emitter objects, listener registration and removal, synchronous dispatch, one-shot listeners, listener inspection, event forwarding, lifecycle finalization, and several runtime utilities used by the broader Microscript integration.

The module's indexed core component is `ILibDuktape_EventEmitter_EmitStruct`, a compact listener descriptor containing a callback pointer and a one-shot flag. The surrounding implementation in `microscript/ILibduktape_EventEmitter.c` owns the event-emitter behavior and uses the descriptor as the per-listener record stored in Duktape arrays.

## Scope and Responsibilities

Microscript Eventemitter Impl bridges three concerns:

- **Duktape integration:** Creates JavaScript objects and methods, manages heappointers, validates arguments, and invokes callbacks with the emitter as `this`.
- **Event lifecycle:** Registers listeners, dispatches events, removes listeners, reports listener metadata, and finalizes emitter-owned resources.
- **Runtime composition:** Supports explicit and implicit event sets, event inheritance, event forwarding between objects, moderated callbacks, hidden properties, reference diagnostics, and native helper calls.

It is an implementation module rather than a standalone service. Its public behavior becomes available when `ILibDuktape_EventEmitter_Init()` registers the `events` module search handler.

## Architecture Overview

```mermaid
flowchart TD
    Runtime["Duktape Runtime"] --> Loader["Module Search Handler"]
    Loader --> Events["events Module"]
    Events --> Emitter["EventEmitter Object"]
    Emitter --> Registry["Event Table"]
    Emitter --> ReturnTable["Last Return Value Table"]
    Emitter --> Lifecycle["Finalizer and Reference Tracking"]
    Emitter --> Forwarding["Event Forwarding"]
    Emitter --> Moderation["Moderated Callback"]
    Emitter --> Helpers["Duktape Helpers and Polyfills"]
    Registry --> Descriptor["Listener Descriptor"]
    Descriptor --> EmitStruct["ILibDuktape_EventEmitter_EmitStruct"]
```

The implementation stores the native emitter state in a Duktape buffer attached to the JavaScript object through a hidden data property. The state keeps the Duktape context, emitter object, listener table, return-value table, and listener-count bookkeeping. Event names map to arrays of listener objects; each listener object stores its callback and whether it is a one-shot listener.

## Core Component: Emit Descriptor

`ILibDuktape_EventEmitter_EmitStruct` is defined as follows:

```c
// Conceptual shape from ILibduktape_EventEmitter.c
struct ILibDuktape_EventEmitter_EmitStruct {
    void *func;
    int once;
};
```

The descriptor represents the minimum information required to dispatch a listener:

| Field | Meaning |
| --- | --- |
| `func` | Pointer to the Duktape callback or JavaScript function associated with the listener. |
| `once` | Nonzero when the listener must be removed before its first invocation. |

The implementation also attaches additional JavaScript-side metadata to listener functions and forwarding sinks. This metadata identifies infrastructure listeners, event names, target objects, proxy functions, and finalizer relationships without expanding the C descriptor.

## Event-Emitter Construction

`ILibDuktape_EventEmitter_Create()` initializes an emitter on the current Duktape stack object. If the object already contains emitter data, the existing emitter is reused. Otherwise, the function:

1. Allocates the native emitter state as a Duktape buffer.
2. Creates the event table and last-return-value table.
3. Initializes the listener-count spin lock and count representation.
4. Installs listener registration methods.
5. Creates the built-in `removeListener`, finalizer, `newListener`, and `newListener2` events.
6. Installs the embedded finalizer.

Two event policies are supported:

- **Implicit events:** Any event name can be registered on demand. This is the default for ordinary event-emitter construction.
- **Explicit events:** Events must first be declared with `createEvent`. Registration against an undeclared event fails, which is useful for controlled object APIs.

```mermaid
flowchart TD
    Create["Create Emitter"] --> Existing{{"Emitter Already Attached?"}}
    Existing -->|"Yes"| Reuse["Reuse Native State"]
    Existing -->|"No"| State["Allocate Native State"]
    State --> Tables["Create Event and Return Tables"]
    Tables --> Methods["Install Emitter Methods"]
    Methods --> Builtins["Create Infrastructure Events"]
    Builtins --> Finalizer["Attach Finalizer"]
    Reuse --> Ready["Emitter Ready"]
    Finalizer --> Ready
```

## Listener Registration

The `on` implementation is shared by `on`, `once`, `prependListener`, and `prependOnceListener`. Function properties on the registered native callback identify whether the operation is one-shot and whether it should be inserted at the beginning of the listener array.

Registration follows this sequence:

1. Validate the event name and callback.
2. Read the emitter state from the current object.
3. Create the event array for implicit events, or reject the operation for an undeclared explicit event.
4. Create a listener object containing `func` and `once`.
5. Emit `newListener`, except when registering `newListener` or `newListener2` itself.
6. Insert the listener at the front or back of the event array.
7. Emit `newListener2` for non-infrastructure event names.
8. Return the emitter object for method chaining.

The event name is limited by `ILibDuktape_EventEmitter_MaxEventNameLen`, which is 255 characters for internal listener-count processing.

## Dispatch Semantics

`ILibDuktape_EventEmitter_emit()` dispatches listeners synchronously and in registration order. It first validates the event name, locates the listener array, and clones the array before mutation. Cloning prevents removal of one-shot listeners from invalidating the dispatch traversal.

Before invoking callbacks, the implementation removes every one-shot listener from the live event array and emits `removeListener` for each removed callback. It then shifts listeners from the cloned array and invokes each callback with the emitter as `this` and the supplied event arguments.

A callback's non-`undefined` return value is retained as the event's latest return value. The value is available through `emit_returnValue`; the implementation also records per-event values in the last-return-value table.

```mermaid
sequenceDiagram
    participant Caller
    participant Emitter
    participant Table
    participant Listener
    Caller->>Emitter: emit(name, args)
    Emitter->>Table: Find listener array
    Table-->>Emitter: Listener array
    Emitter->>Emitter: Clone array and remove once listeners
    Emitter->>Emitter: Emit removeListener notifications
    loop Each listener in registration order
        Emitter->>Listener: Call with emitter as this
        Listener-->>Emitter: Return value or undefined
        Emitter->>Emitter: Store non-undefined return value
    end
    Emitter-->>Caller: Boolean indicating whether a listener ran
```

For implicit emitters, emitting an unknown event returns `false`. For explicit emitters, the same condition raises an error identifying the missing event and object. Callback exceptions are converted into an EventEmitter dispatch error, except for the special script-termination path used by `Process.exit()`, which is rethrown so termination semantics are preserved.

## Listener Removal and Inspection

The module provides the following listener-management operations:

| Operation | Behavior |
| --- | --- |
| `removeListener(eventName, listener)` | Removes the first matching callback and emits `removeListener`. |
| `removeAllListeners(eventName)` | Removes all listeners for one event and emits one removal notification per callback. |
| `removeAllListeners()` | Removes non-infrastructure listeners across all events while preserving finalizer and removal infrastructure. |
| `listeners(eventName)` | Returns the callback functions currently registered for an event. |
| `listenerCount(eventName)` | Returns the length of the event's listener array. |
| `eventNames()` | Returns event names with at least one non-infrastructure listener, excluding the finalizer event. |

The no-argument removal path deliberately filters infrastructure listeners. This prevents internal hooks for listener counting, forwarding, and lifecycle management from being accidentally destroyed by application cleanup.

## Infrastructure Events

Several events are internal implementation mechanisms:

- `newListener` observes listener registration and supports hooks and lazy forwarding.
- `newListener2` updates the serialized listener-count table.
- `removeListener` updates listener counts and signals removal.
- `~` is the finalizer event used during object cleanup.

Infrastructure listener descriptors are marked so inspection and broad removal operations can distinguish runtime plumbing from application listeners.

## Event Forwarding

`ILibDuktape_EventEmitter_ForwardEvent()` connects a source event to a target event. When the target already has listeners, the module immediately installs a sink on the source. When the target has no listeners, it waits for the target's `newListener` event and installs the source sink lazily when the requested target event is first observed.

Forwarding records the target object and target event on the sink function. A matching finalizer hook removes the target reference when the source is finalized, reducing the chance that a forwarding relationship keeps an otherwise unused object alive. `ILibDuktape_EventEmitter_DeleteForwardEvent()` removes the source-side sink and associated lifecycle hooks.

```mermaid
flowchart LR
    Source["Source Emitter"] -->|"source event"| Sink["Forwarding Sink"]
    Sink -->|"target event and arguments"| Target["Target Emitter"]
    Target -->|"newListener when lazy"| Hook["Forwarding Hook"]
    Source -->|"finalizer event"| Cleanup["Remove Sink and Target Reference"]
```

`ILibDuktape_EventEmitter_ForwardEventEx()` provides a related proxy mechanism. It binds target listeners to the target object, attaches proxy metadata, subscribes the proxies to the source, and mirrors later target additions and removals through `newListener` and `removeListener` hooks.

## Event Inheritance and Explicit Event APIs

The `inherits` helper attaches EventEmitter behavior to an existing object and returns an emitter utility object. The utility exposes:

- `createEvent(name)`, which declares an event and installs a property setter.
- `addMethod(name, func)`, which exposes a method on the target object through the Duktape property mechanism.

The EventEmitter constructor can also be invoked with a Boolean argument. A true argument enables explicit event mode and exposes `createEvent` and `addMethod`; otherwise, the object uses implicit event mode.

An event property setter provides a convenient subscription form. Assigning a function registers it with `on`; assigning `null` or `undefined` removes all listeners for that event. This lets native modules expose event-backed properties while retaining the same listener registry and notification semantics.

## Moderated Callbacks

`moderated(func[, interval])` wraps a callback so repeated calls are suppressed when their arguments are strictly equal to the previous call's arguments. An optional interval in milliseconds adds time-based suppression. When a call is accepted, the wrapper stores the arguments and timestamp, then invokes the original callback.

This facility is useful for noisy state-change events where identical updates should not repeatedly reach script code. It is independent of the listener arrays: the moderated function is an ordinary callback that can be registered with `on` or another event API.

## Return Values

The `emit_returnValue` helper has three modes:

- With no arguments, it returns the most recent return value for the current emission.
- With one argument, it reads the stored return value associated with a key.
- With two arguments, it writes a keyed return value and reports no value.

Only non-`undefined` listener returns replace the current event return value. A later listener that returns `undefined` does not erase an earlier meaningful return value.

## Lifecycle and Memory Safety

The implementation is tightly coupled to Duktape heap lifetime:

- Native state is stored in a Duktape-managed buffer and retrieved through a hidden property.
- Heappointers preserve references to the emitter, event table, and return-value table.
- Memory canaries and context-alive checks cause operations to stop when an emitter or runtime has already been finalized.
- The embedded finalizer emits `~` before cleanup and can print object identifiers, metadata, listener counts, event names, and reference details when finalizer diagnostics are enabled.
- Forwarding finalizers remove target references and trigger optional garbage-collection diagnostics.

Native callers should use the helper functions that accept an emitter or Duktape index rather than manipulating hidden properties directly. Examples include `ILibDuktape_EventEmitter_AddOn`, `ILibDuktape_EventEmitter_AddOnce`, `ILibDuktape_EventEmitter_RemoveAllListeners`, and `ILibDuktape_EventEmitter_CreateEventEx`.

## Listener-Count Bookkeeping

Listener counts are maintained in a serialized table protected by `listenerCountTableLock`. Listener additions and removals are observed through infrastructure listeners on `newListener2` and `removeListener`. The count table is updated by parsing and rewriting its JSON representation, allowing `ILibDuktape_EventEmitter_HasListeners2()` to answer whether a named event has listeners without traversing the main event arrays.

The count path is defensive: it checks the emitter canary, verifies that the Duktape context is alive, bounds the event-name length, and uses a caller-supplied default when no count is available.

## Runtime Utility Surface

`ILibDuktape_EventEmitter_PUSH()` exposes the `events` module utility object with these capabilities:

| Utility | Purpose |
| --- | --- |
| `inherits` | Adds EventEmitter behavior to an existing object. |
| `EventEmitter` | Creates implicit or explicit event emitters. |
| `moderated` | Suppresses duplicate or overly frequent callback invocations. |
| `all`, `hiddenProperties`, `allOwnProperties` | Enumerates visible, hidden, or own properties for diagnostics and integration. |
| `showReferences` | Prints tracked object references and event/property information. |
| `addHiddenReference` | Adds a hidden property reference. |
| `deleteProperty` | Deletes one or multiple hidden properties. |
| `setFinalizerMetadata` | Associates diagnostic text with an emitter finalizer. |
| `_refCountPointer` | Exposes a reference-count pointer wrapper with `eval` and `set`. |
| `getProperty` and `setProperty` | Access properties using the module's hidden-property naming convention. |

`ILibDuktape_EventEmitter_Init()` registers this utility object under the module name `events`, so script code obtains it through the runtime's module-loading mechanism.

## Dependencies and Integration Boundaries

The implementation includes and relies on the following runtime boundaries:

- **Duktape:** JavaScript values, calls, arrays, objects, properties, heap references, finalizers, and context lifetime.
- **Duktape helpers:** Buffer properties, hidden metadata, method construction, exception conversion, object identifiers, and reference inspection.
- **Duktape module search:** Registration of the `events` module.
- **Duktape polyfills:** Array and method behavior expected by the implementation.
- **Generic marshal:** Native pointer exposure for reference-count helpers.
- **Microstack parser and synchronization utilities:** Listener-count parsing and spin-lock protection.

The module is used by other Microscript facilities that need event-driven behavior, including stream, networking, process, WebRTC, and script-container integrations. Those modules may add their own event names and callbacks, but the event registration, dispatch, forwarding, and cleanup rules remain centralized here.

## Operational Flow

```mermaid
flowchart TD
    Load["Load events Module"] --> Construct["Construct or Inherit Emitter"]
    Construct --> Declare["Declare Event if Explicit"]
    Declare --> Register["Register on or once Listener"]
    Register --> NotifyAdd["Notify newListener and newListener2"]
    NotifyAdd --> Emit["Emit Named Event"]
    Emit --> Invoke["Invoke Listeners Synchronously"]
    Invoke --> Store["Store Last Return Value"]
    Store --> Inspect["Inspect or Remove Listeners"]
    Inspect --> Finalize["Run Finalizer and Forwarding Cleanup"]
```

## Error and Edge-Case Behavior

- Non-string event names are rejected by `on` and `emit`.
- Missing events are errors for explicit emitters and return `false` for implicit emitters.
- A listener exception aborts the remaining dispatch and is reported with the event name, emitter identifier, exception text, and callback name.
- `Process.exit()` termination is propagated rather than converted into an ordinary dispatch error.
- Removing a listener that is not registered is a no-op.
- Removing all listeners preserves infrastructure listeners required for bookkeeping and lifecycle behavior.
- Operations against finalized emitters are guarded by canary and context checks where native state is accessed.
- Forwarding is lazy when the target has no listeners, avoiding unnecessary source subscriptions.

## Maintenance Guidance

Changes to this module should preserve the correspondence between the JavaScript listener arrays and the native emitter state. In particular:

1. Keep one-shot removal before callback invocation so a callback cannot observe itself as still registered.
2. Continue emitting `newListener` and `removeListener` for application-visible changes.
3. Preserve infrastructure markers when adding internal hooks.
4. Maintain finalizer cleanup for forwarding sinks and target references.
5. Keep Duktape stack cleanup balanced on success, error, and callback-exception paths.
6. Treat hidden property names as runtime ABI details; changing them can break helpers and existing script modules.

The principal implementation file is `microscript/ILibduktape_EventEmitter.c`, and the indexed core component for this module is `ILibDuktape_EventEmitter_EmitStruct`.