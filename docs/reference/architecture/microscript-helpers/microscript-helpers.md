# Microscript Helpers

The Microscript Helpers module is the native support layer that connects the Duktape JavaScript runtime with MeshAgent's native event chain, memory manager, networking primitives, timers, and event-emitter implementation. It is implemented by `microscript/ILibDuktape_Helpers.c` and declared by `microscript/ILibDuktape_Helpers.h`.

The module does not implement a standalone script feature. Instead, it provides the common invariants and adapter functions used by the other Microscript modules, including stream, networking, child-process, debugger, file-system, cryptography, and script-container integrations.

## Responsibilities

Microscript Helpers centralizes the following concerns:

- Tracking the native state associated with each `duk_context`.
- Dispatching callbacks safely onto the Microstack event-loop thread.
- Detecting expired script execution and preventing work during heap shutdown.
- Converting Duktape values and properties into native strings, buffers, pointers, integers, and heap references.
- Associating native allocations and callbacks with Duktape heap or object stashes.
- Creating JavaScript properties, methods, getters, setters, finalizers, and enums from native code.
- Scheduling native callbacks through JavaScript-style `setTimeout`, `setImmediate`, and `setInterval`.
- Translating socket addresses to and from JavaScript option objects.
- Routing native log messages and uncaught exceptions into the JavaScript process object.
- Supporting UTF-8 and Windows wide-character conversions.
- Performing controlled heap destruction and waiting for associated native threads.

## Architecture Overview

The module sits between Duktape and the Microstack runtime. Duktape owns JavaScript values and heap state, while Microstack owns the event chain, thread scheduling, memory helpers, and socket abstractions. Microscript Helpers preserves the association between these two runtimes through `ILibDuktape_ContextData` and event-loop dispatch records.

```mermaid
flowchart LR
    ScriptModules["Microscript Modules"] --> Helpers["Microscript Helpers"]
    Helpers --> Duktape["Duktape Context And Heap"]
    Helpers --> Chain["Microstack Event Chain"]
    Helpers --> Memory["ILib Memory Manager"]
    Helpers --> Events["Event Emitter"]
    Helpers --> Sockets["Native Socket Structures"]
    Duktape --> Helpers
    Chain --> Helpers
```

The module is shared by platform-specific and feature-specific components rather than being a platform service itself. Windows builds add APC-based shutdown checks and UTF-8 to UTF-16 conversion, while POSIX builds use native UTF-8 strings and timed thread joins.

## Core Components

### `ILibDuktape_ContextData`

`ILibDuktape_ContextData` is the native context record associated with a Duktape heap. It contains:

- `nonce`: a generation value used to reject callbacks targeting an obsolete context.
- `flags`: lifecycle flags, including `duk_destroy_heap_in_progress`.
- `apc_flags`: Windows-specific asynchronous procedure call state.
- `executionCount`, `executionTime`, and `maxExecutionTime`: nested execution and timeout bookkeeping.
- `threads`: the collection of native threads associated with the context.
- `fakechain`: whether the context owns a synthetic chain.
- `chain`: the Microstack chain used for scheduling.
- `user`: embedding-specific context data.

The context macros expose the main safety checks:

- `duk_ctx_context_data(ctx)` retrieves the context record after a memory-canary check.
- `duk_ctx_is_alive(ctx)` verifies that the Duktape context still has the expected allocation shape.
- `duk_ctx_is_valid(nonce, ctx)` verifies both liveness and generation identity.
- `duk_ctx_shutting_down(ctx)` detects heap destruction.
- `duk_ctx_chain(ctx)` returns the associated Microstack chain only while the context is alive.

These checks are particularly important for delayed callbacks. A timer or event-loop operation can outlive the JavaScript object that originally scheduled it, so callbacks must validate the context before dereferencing it.

### `Duktape_EventLoopDispatchData`

`Duktape_EventLoopDispatchData` is the private dispatch envelope used by `Duktape_RunOnEventLoop`. It retains the Duktape context, its nonce, the normal and abort handlers, context data, chain, and user payload.

The normal sink invokes the handler only when both of these conditions hold:

1. The context is alive.
2. The current context nonce equals the nonce captured when the work was queued.

If either condition fails, the abort sink releases or delegates the user payload instead of invoking stale JavaScript state. On Windows, an APC sanity check also detects heap destruction while a Microstack callback is pending.

### `Duktape_Console_Log_data`

`Duktape_Console_Log_data` carries a Duktape context and an `ILibDuktape_LogTypes` value while a log message is transferred to the chain thread. The message bytes are stored after the allocation record and released after `Duktape_Console_Log_Chain` invokes the JavaScript console method.

`Duktape_Console_Log` executes immediately when called from the chain thread. From another thread, it copies the message into a managed dispatch allocation and schedules the console operation on the chain.

### Native Socket Structures

The module exposes or uses the following socket-related structures:

- `sockaddr`: the generic native socket address representation.
- `sockaddr_in`: the IPv4 address representation used when constructing IPv4-compatible `sockaddr_in6` storage.
- `sockaddr_in6`: the common internal representation for IPv4 and IPv6 conversion helpers.

`Duktape_IPAddress4_FromString` and `Duktape_IPAddress6_FromString` populate a shared internal address buffer. `ILibDuktape_SockAddrToOptions` converts an address into a JavaScript object containing `host` and `port`; the IPv4 helper adapts an IPv4 integer into the same output shape.

### `timespec`

On POSIX systems, `timespec` is used during controlled shutdown to establish the timeout passed to `ILibThread_TimedJoinEx`. The structure is not a JavaScript-facing object; it supports native thread cleanup after the Duktape heap has been destroyed.

## Value And Property Conversion

The conversion functions standardize how native integrations read JavaScript values while preserving defaults and avoiding unnecessary copies.

### Property Readers

The property readers inspect an object or array index and return a default when a property is absent:

- `Duktape_GetBooleanProperty` reads a Boolean property.
- `Duktape_GetIntPropertyValue` reads an integer and ignores null or undefined values.
- `Duktape_GetUIntPropertyValue` reads an unsigned integer.
- `Duktape_GetStringPropertyValueEx` reads a string and optionally returns its length.
- `Duktape_GetStringPropertyIndexValueEx` performs the equivalent operation for an array index.
- `Duktape_GetPointerProperty` reads a native pointer.
- `Duktape_GetHeapptrProperty` reads a Duktape heap pointer.
- `Duktape_GetBufferPropertyEx` reads a buffer property and optionally returns its length.
- `Duktape_GetHeapptrIndexProperty` reads a heap pointer from an array index.

The `FromHeapptr` variants temporarily push a heap pointer and apply the same property access rules to it.

### Copying Readers

The `Duktape_Duplicate_` functions allocate native copies rather than returning pointers owned by Duktape:

- `Duktape_Duplicate_GetStringPropertyValueEx` copies a string property.
- `Duktape_Duplicate_GetBufferPropertyEx` copies a buffer property and appends a spare byte to the allocation.
- `Duktape_Duplicate_GetStringEx` copies the string at a stack index.

Callers own the returned memory and must release it with the project memory helpers.

### Buffer Normalization

`Duktape_GetBuffer` accepts several Duktape value forms:

1. Strings, returned as Duktape string data.
2. Buffers and buffer data, returned with their logical length.
3. Objects, JSON-encoded before conversion.
4. Null or undefined, returned as `NULL`.
5. Other value types, which raise a Duktape error.

For MeshAgent-managed buffers, the function recognizes the memory header and returns the logical payload rather than the raw allocation. This keeps native callers from accidentally treating allocator metadata as application data.

## Memory Ownership And Finalization

The module uses Duktape stashes and finalizers to keep native data alive for as long as JavaScript objects require it.

### Heap And Object Stashes

`Duktape_GetStashKey` formats a native pointer as a stash key. `ILibDuktape_Push_ObjectStash` creates or retrieves a private stash attached to the object at the top of the stack.

`ILibDuktape_Memory_Alloc` stores a fixed Duktape buffer in the heap stash. `ILibDuktape_Memory_AllocEx` stores a buffer in an individual object's stash. In both cases, the stash maintains a JavaScript reference so the backing memory remains reachable.

### Secure Buffer Cleanup

`duk_push_fixed_buffer_autoclear` and `duk_buffer_enable_autoclear` attach `duk_fixed_buffer_finalizer` to a buffer object. The finalizer securely zeros the buffer contents before Duktape releases the allocation. This is appropriate for temporary secret or cryptographic material.

`Duktape_PushBuffer` and `Duktape_PushDynamicBuffer` initialize Duktape buffers with the MeshAgent memory header, and `Duktape_DynamicBuffer_Resize` preserves that allocation model while changing the logical size.

### Heap Finalizers

`ILibDuktape_Helper_AddHeapFinalizer` stores a handler and user pointer in the heap stash and registers a Duktape finalizer. When the object is collected, `duk_ret_t ILibDuktape_Helper_AddHeapFinalizerSink` calls the native handler.

`ILibDuktape_CreateFinalizerEx` builds a one-shot event-emitter listener. This lets native code attach either normal or singleton finalization behavior without exposing the implementation details to JavaScript.

## Event, Property, And Method Adaptation

The module translates native callbacks into JavaScript property descriptors and methods. The getter and setter helpers include support for metadata and custom properties:

- `ILibDuktape_CreateEventWithGetter_SetEnumerable` creates a getter with optional enumeration.
- `ILibDuktape_CreateEventWithGetterEx` exposes a stored heap pointer through a getter.
- `ILibDuktape_CreateEventWithSetter` stores a JavaScript handler in a native heap-pointer location.
- `ILibDuktape_CreateEventWithGetterAndSetter` combines both operations.
- `ILibDuktape_CreateEventWithGetterAndSetterWithMetaData` attaches metadata to the generated accessor functions.
- `ILibDuktape_CreateReadonlyProperty_SetEnumerable` creates a getter-only property.
- `ILibDuktape_CreateInstanceMethodWithProperties` attaches additional properties to a native function before installing it on an object.

The header also defines stack-oriented macros for common JavaScript operations, including array queues, table access, buffer slicing and concatenation, string operations, event registration, and instance-method creation. These macros keep the stack manipulation conventions consistent across the other Microscript modules.

## Timers And Event-Loop Scheduling

### Microstack Dispatch

`Duktape_RunOnEventLoop` schedules a native callback on the Microstack chain. Its `handler` runs only for a valid context. Its `abortHandler` runs when the context is invalid or when the queued work is canceled during shutdown.

`Duktape_RunOnEventLoopEx` provides a convenience form where `freeOnShutdown` selects a built-in abort behavior that frees the user pointer.

### JavaScript Timers

The native timer adapters call the corresponding JavaScript global function and preserve native pointer arguments in an array:

- `ILibDuktape_Timeout` uses `setTimeout` and invokes its callback once.
- `ILibDuktape_Immediate` uses `setImmediate`, invokes its callback once, and removes the completed handle from the heap stash.
- `ILibDuktape_Interval` uses `setInterval` and retains the callback for repeated execution.

The sink functions reconstruct the pointer argument array and pass it to the native callback. Callback errors are routed through the process uncaught-exception path rather than being silently discarded.

```mermaid
sequenceDiagram
    participant Native as "Native Caller"
    participant Helper as "Microscript Helpers"
    participant Global as "Duktape Globals"
    participant Chain as "Microstack Chain"
    participant Callback as "Native Callback"

    Native->>Helper: Schedule timeout or immediate
    Helper->>Global: Invoke setTimeout or setImmediate
    Global-->>Helper: Return JavaScript handle
    Global->>Helper: Invoke sink with pointer arguments
    Helper->>Helper: Validate context and rebuild arguments
    Helper->>Callback: Execute native callback
    Helper->>Chain: Release managed dispatch state
```

## Execution Limits And Shutdown

`ILibDuktape_ExecutorTimeout_Start` and `ILibDuktape_ExecutorTimeout_Stop` maintain a nesting count around native-to-script execution. The first nested entry records uptime, and the final exit clears it. `ILibDuktape_EXEC_TIMEOUT_CHECK` compares elapsed uptime with `maxExecutionTime` and reports expiration once the limit is exceeded.

`Duktape_SafeDestroyHeap` performs shutdown in a defined order:

1. Marks the context as being destroyed.
2. Emits the JavaScript `process` `exit` event with the stored exit code.
3. Destroys the Duktape heap.
4. Destroys a synthetic chain when the context owns one.
5. Waits for associated native threads, using Windows wait APIs or POSIX timed joins.
6. Destroys the thread list and frees the context data.

Delayed callbacks must use the context liveness, nonce, and shutdown checks because heap destruction invalidates both JavaScript heap pointers and the event-emitter objects that hold them.

## Process And Exception Integration

`ILibDuktape_GetProcessObject` returns the Duktape heap pointer for the global `process` object. `ILibDuktape_Process_GetExitCode` reads the private process exit-code property.

`ILibDuktape_SetNativeUncaughtExceptionHandler` installs a native handler through the process event emitter and also records the handler on the process object so it can be restored during core-dump or recovery flows. `ILibDuktape_Process_UncaughtExceptionEx` formats the native context, combines it with the current Duktape error, and emits `uncaughtException`. Forced script termination is deliberately ignored because it represents an expected exit path.

`ILibDuktape_Error` formats a message, pushes it as a JavaScript string, and throws it through Duktape. Native helpers use this path when a value cannot be converted safely or when a required event is unavailable.

## Logging

`ILibDuktape_LogTypes` defines normal, warning, error, and informational log channels. `Duktape_Console_Log_ChainEx` maps these values to JavaScript console methods such as `log`, `warn`, `error`, `info1`, and `info2`.

`Duktape_Console_LogEx` provides formatted logging. `Duktape_Console_Log` is thread-aware: it logs synchronously on the chain thread and marshals the message to the chain when called elsewhere. `ILibDuktape_Log_Object` and `ILibDuktape_DisplayProperties` provide diagnostic views of object properties for native debugging.

## String And Address Interoperability

The string helpers preserve UTF-8 behavior on POSIX systems and perform explicit conversions on Windows:

- `ILibDuktape_String_AsWide` obtains a JavaScript string and returns a temporary wide-character representation on Windows.
- `ILibDuktape_String_PushWideString` converts a wide string into a Duktape string.
- `ILibDuktape_String_WideToUTF8` converts a native wide string into temporary UTF-8 storage.
- `ILibDuktape_String_UTF8ToWide` and `ILibDuktape_String_UTF8ToWideEx` convert UTF-8 input into wide-character storage or a Duktape buffer.

On non-Windows platforms these functions are intentionally lightweight because native strings are already expected to be UTF-8.

The address helpers use `ILibInet_pton` and `ILibInet_ntop2` to provide platform-independent parsing and formatting. They expose addresses to JavaScript using the same `{ host, port }` option shape consumed by network-oriented Microscript modules.

## Integration Boundaries

Microscript Helpers is a shared dependency for the surrounding runtime:

- Stream modules use its buffer, timer, finalizer, property, and event-accessor helpers.
- Network and HTTP modules use its socket conversion and exception-routing functions.
- The script-container layer uses context data, execution limits, process integration, and safe heap destruction.
- The event-emitter implementation supplies the event and finalizer primitives used by this module.
- Duktape supplies the context, heap, stack, buffer, property, and function APIs wrapped here.
- Microstack supplies chain dispatch, memory, thread, linked-list, and socket support.

Because these integrations share context state and stash keys, changes to allocation ownership, callback validation, or shutdown ordering can affect nearly every native-backed JavaScript feature.

## Operational Invariants

Maintainers should preserve these invariants when changing Microscript Helpers:

1. Never invoke a delayed callback without validating context liveness and its nonce.
2. Do not use Duktape heap pointers after `duk_destroy_heap` begins.
3. Keep native allocations reachable from a heap or object stash for their full JavaScript lifetime.
4. Release copied strings, buffers, and dispatch envelopes with the matching MeshAgent memory helpers.
5. Marshal console operations and other Duktape calls onto the owning chain thread.
6. Preserve the logical buffer length separately from allocator metadata.
7. Route native errors through the Duktape exception or process exception path.
8. Keep platform-specific conversions and shutdown behavior aligned between Windows and POSIX builds.
9. Retain the private stash-key conventions because other Microscript components depend on them.
10. Emit the process exit event before destroying the heap and join associated native threads afterward.

## Source Scope

The documented core components are defined in `microscript/ILibDuktape_Helpers.c` and `microscript/ILibDuktape_Helpers.h`. The implementation contains additional functions and macros beyond the structures listed in the module tree; they are included here because they form the operational API of the same module.