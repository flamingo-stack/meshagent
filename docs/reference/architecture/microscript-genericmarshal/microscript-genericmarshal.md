# Microscript Genericmarshal

The Microscript Genericmarshal module is the native bridge between the Duktape JavaScript runtime and dynamically loaded C libraries. It exposes native memory, function pointers, callbacks, object handles, synchronous calls, asynchronous calls, and thread-aware event dispatch through the `_GenericMarshal` module.

The implementation is concentrated in [`microscript/ILibDuktape_GenericMarshal.c`](https://github.com/flamingo-stack/meshagent/blob/main/microscript/ILibDuktape_GenericMarshal.c). It integrates Duktape with the MicroStack chain, event emitters, linked lists, hash tables, memory management, and platform dynamic-loader APIs.

## Purpose And Scope

Microscript Genericmarshal solves four related problems:

- Representing native addresses and allocated memory as JavaScript-managed variables.
- Loading shared libraries and exposing selected native symbols as JavaScript methods.
- Converting native callback invocations into Duktape event emissions.
- Running native functions on worker threads while returning results to the Duktape event loop.

It is a low-level foreign-function interface. Callers are responsible for supplying compatible argument sizes, calling conventions, pointer ownership, callback signatures, and platform-specific behavior.

## Architecture Overview

```mermaid
flowchart LR
    JS["Duktape JavaScript"] --> GM["_GenericMarshal API"]
    GM --> VAR["Native Variables"]
    GM --> PROXY["Native Proxy"]
    GM --> CALLBACK["Callback Bridges"]
    PROXY --> LOADER["Dynamic Library Loader"]
    LOADER --> NATIVE["Native Symbols"]
    NATIVE --> CALLBACK
    CALLBACK --> EVENTS["Duktape EventEmitter"]
    EVENTS --> JS
    GM --> CHAIN["MicroStack Chain"]
    CHAIN --> WORKER["Worker Threads"]
```

The module is installed through `ILibDuktape_GenericMarshal_init`. That initializer registers `_GenericMarshal` with the Duktape module-search system and attaches a chain-destroy handler. Requiring `_GenericMarshal` creates an object populated by `ILibDuktape_GenericMarshal_Push`.

## Core Components

### Duktape Genericmarshal Proxy

`Duktape_GenericMarshal_Proxy` stores the Duktape context, the JavaScript callback heap pointer, and the JavaScript proxy object. Native callback sinks use this state to reconstruct a JavaScript method call from raw pointer-sized arguments.

The proxy supports callbacks with zero through nine parameters. The final native argument is treated as the opaque proxy state for callback sinks with parameters, so the callback can locate its JavaScript function and receiver.

### Duktape Global Generic Data

`Duktape_GlobalGeneric_Data` represents a global callback registration and its cross-thread dispatch state. It stores:

- The target `ILibDuktape_EventEmitter`.
- The Duktape context nonce and MicroStack chain.
- The calling thread identifier.
- A semaphore used while a native caller waits for JavaScript execution.
- The pointer-sized callback arguments.
- Windows dispatcher state when a Windows APC dispatcher is active.

The global callback list is protected with the MicroStack linked-list locking APIs and is cleaned when a Duktape context or chain is destroyed.

### Marshalled Object

`Duktape_MarshalledObject` stores a Duktape context and heap pointer in a fixed-size buffer. `WrapObject` places the object in the heap stash to keep it alive, while `UnWrapObject` validates that the buffer belongs to the same Duktape context before restoring and removing the object.

### Custom Event Dispatch Data

`GenericMarshal_CustomEventHandler_Dispatch_Data` carries an emitter, raw arguments, argument count, return value, and semaphore. If a callback arrives on a non-chain thread, the module schedules the dispatch on the MicroStack thread and waits for completion.

### Asynchronous FFI Data

`ILibDuktape_FFI_AsyncData` owns the state of an asynchronous native call. It tracks the native function, optional redirection function, worker thread, promise heap pointer, argument storage, abort state, last platform error, and semaphores coordinating work availability, start, and completion.

## Native Memory Variables

A native variable is a Duktape object marked with the `_GenericMarshal.Variable` identifier. It contains an address in `_ptr`, a byte size in `_size`, and an auto-free flag. `ILibDuktape_GenericMarshal_Variable_PUSH` creates this representation and installs accessors, methods, and a finalizer.

### Creation Methods

The module exposes these constructors:

| Method | Behavior |
| --- | --- |
| `CreateVariable(size)` | Allocates a variable-sized native memory region. |
| `CreateVariable(string)` | Allocates and copies a null-terminated string. |
| `CreateVariable(buffer)` | Wraps the supplied buffer memory without taking ownership. |
| `CreateInteger()` | Creates a four-byte integer variable. |
| `CreateShort()` | Creates a two-byte integer variable. |
| `CreatePointer()` | Creates a variable sized to hold a pointer. |

A string may request a wide Windows representation by supplying an options object with `wide` set to true. Wide conversion is not supported by this implementation on non-Windows platforms.

### Value And Memory Access

Native variables provide the following accessors and methods:

- `Val` reads or writes two-byte and four-byte integer values, or assigns another variable's pointer.
- `String` reads a null-terminated narrow string.
- `AnsiString` and `Wide2UTF8` convert memory to a JavaScript string using the module's wide-string helper.
- `HexString` returns hexadecimal bytes without separators.
- `HexString2` returns hexadecimal bytes in the alternate formatted representation.
- `Deref(offset, length)` creates a child variable at an address or address range. The child retains a `_root` reference so the source variable remains alive.
- `toBuffer()` exposes the memory as a Node-compatible external buffer.
- `pointerBuffer()` returns a buffer containing the address value.
- `getPointerPointer()` creates a variable containing a pointer-to-pointer representation.
- `increment(offset, replace)` adjusts the address, or replaces it when the second argument is true.
- `autoFree(enabled)` controls whether the finalizer frees the address.

The finalizer only frees memory when the auto-free property is enabled. Variables wrapping Duktape buffers disable auto-free and retain the original buffer through an internal duplicate-buffer property.

## Dynamic Native Proxies

`CreateNativeProxy` loads a shared library and returns a proxy object. On Windows it uses `LoadLibraryA` or `LoadLibraryExA`; on POSIX systems it uses `dlopen` with `RTLD_NOW`. When the proxy is finalized, the module calls `FreeLibrary` or `dlclose` for libraries it loaded.

```mermaid
flowchart TD
    START["CreateNativeProxy"] --> LOAD{{"Library Loaded?"}}
    LOAD -->|"no"| ERROR["Raise Loader Error"]
    LOAD -->|"yes"| PROXY["Create Native Proxy"]
    PROXY --> METHOD["CreateMethod"]
    METHOD --> SYMBOL["Resolve Native Symbol"]
    SYMBOL --> INVOKE["Create Synchronous Or Async Method"]
    INVOKE --> CALL["Invoke Function Pointer"]
```

`CreateMethod` resolves a symbol with `GetProcAddress` or `dlsym` and adds a JavaScript method to the proxy. It accepts either a method name and optional exposed name, or an options object containing:

- `method`: native symbol name.
- `newName`: JavaScript method name.
- `threadDispatch`: causes the ordinary method to return a dispatcher event and invoke the native function on a worker thread.
- `dereferencePointer`: treats the resolved symbol as a pointer to another function pointer.

Each created method retains the native address in `_address` and the exposed name in `_exposedName`. It also receives an `async` companion with `abort`, `wait`, `thread`, and `threadId` operations.

## Native Invocation Model

`ILibDuktape_GenericMarshal_MethodInvoke` accepts at most 20 arguments. JavaScript numbers, pointers, and native-variable objects are converted to pointer-sized values. Native-variable arguments contribute their `_ptr` address.

The default invocation path selects one of the `R0` through `R20` function-pointer signatures. Each signature returns a pointer-sized value and accepts pointer-sized arguments. The result is returned as a native variable containing the return value, with `_LastError` set from `GetLastError` on Windows or `errno` on POSIX systems.

On 32-bit Windows builds, the module also supports the `COM_VARIANT` call type. That path passes selected arguments as Windows `VARIANT` values through the `C2` through `C20` signatures. Custom handlers are selected through the high-bit custom-handler flags and currently include Windows-specific handler indices implemented by the source.

### Synchronous Calls

A normal generated method executes on the calling thread unless `threadDispatch` was requested. Synchronous calls are appropriate when the native operation is short and does not block the Duktape event loop.

### Thread-Dispatched Calls

A method configured with `threadDispatch` returns a dispatcher event object rather than the native return value. The native operation runs on a new thread, then `ILibDuktape_GenericMarshal_MethodInvoke_ThreadSink_Return` schedules a `done` event on the Duktape event loop. The event receives a native variable containing the pointer-sized return value.

```mermaid
sequenceDiagram
    participant JS as Duktape JavaScript
    participant M as Genericmarshal
    participant W as Worker Thread
    participant C as MicroStack Chain
    JS->>M: Invoke thread-dispatched method
    M->>W: Start native call
    M-->>JS: Return dispatcher event
    W->>C: Schedule completion
    C->>M: Publish done event
    M-->>JS: Emit done with return variable
```

## Asynchronous Calls And Promises

The `async` companion method uses a reusable worker thread and returns a promise-like Duktape object. Arguments are copied into `_varArray` so referenced JavaScript objects remain reachable until the call completes.

The worker loop waits on `workAvailable`, invokes the native function, captures the platform error value, and schedules promise resolution on the Duktape event loop. The resolved value is a native variable containing the pointer-sized native result. `abort` either joins a worker that has not started a promise operation or rejects an active promise with `ABORT` when graceful cancellation is not possible.

`wait` uses the same worker infrastructure but suppresses promise creation and blocks until the result is available. It cannot be used for Windows dispatcher operations marked with `WAITING_FOR_RESULT__DISPATCHER`.

```mermaid
flowchart TD
    ASYNC["Call async method"] --> STORE["Retain Arguments"]
    STORE --> QUEUE["Signal Worker"]
    QUEUE --> RUN["Invoke Native Function"]
    RUN --> RESULT["Capture Result And Last Error"]
    RESULT --> EVENT["Schedule On Duktape Event Loop"]
    EVENT --> RESOLVE["Resolve Promise"]
    ASYNC --> ABORT["abort"]
    ABORT --> REJECT["Reject Or Join Worker"]
```

## Callback Bridges

### Callback Proxies

`CreateCallbackProxy(callback, parameterCount)` returns an object with `Callback` and `State` properties. `Callback` is a native function pointer selected for the requested parameter count, and `State` is the proxy state pointer. Native code should pass the callback pointer and state pointer according to the expected ABI.

The native sinks convert each pointer-sized argument into a non-owning native variable, invoke the JavaScript callback with the proxy object as `this`, and route exceptions through `ILibDuktape_Process_UncaughtException`.

### Generic Global Callbacks

`GetGenericGlobalCallback(parameterCount)` returns a native callback pointer variable and registers a `GlobalCallback` event. Supported ordinary callback arities range from zero through eight parameters. The callback can be closed with `close`, and `CallingThread` reports the native thread associated with the current dispatch.

If a native callback arrives from another thread, the module copies the arguments, schedules work on the Duktape chain, and waits on a semaphore for the JavaScript handler to return. This preserves Duktape thread affinity while allowing synchronous native callback APIs to receive a pointer-sized return value.

`GetGenericGlobalCallbackEx(parameterCount)` exposes a second callback family with registered arities through the source's callback table. Its `PutGenericGlobalCallbackEx` counterpart releases the callback slot. Custom event-handler indices are available on Windows for selected ABI-specific callbacks.

### Windows Dispatchers

On Windows, `StartDispatcher` creates an APC-based dispatcher for a global callback associated with another thread. `EndDispatcher` supplies the return pointer and schedules completion on the originating thread. The dispatcher rejects duplicate starts and cannot be started when the callback already runs on the current thread.

## Object And Pointer Utilities

The module provides utilities for retaining JavaScript identity across native boundaries:

- `ObjectToPtr(object)` returns a non-owning native variable containing the object's Duktape heap pointer.
- `ObjectToPtr_Verify(object, variable)` verifies that a variable points to the supplied object.
- `WrapObject(object)` serializes a context-bound heap pointer into a fixed-size external buffer while retaining the object in the heap stash.
- `UnWrapObject(buffer)` validates the context and restores the original object.
- `StashObject(object)` stores the object in the module stash and returns a non-owning pointer variable.
- `UnstashObject(variable, remove)` retrieves the stashed object, optionally removing it.
- `MarshalFunction(variable, index, callType)` converts a pointer stored in a variable into a callable JavaScript function.
- `MarshalFunctions(variable, names)` creates multiple marshalled functions and assigns their exposed names.

Wrapped objects are context-bound. Passing a wrapped buffer to a different Duktape context, or passing a buffer with the wrong size, produces an error rather than dereferencing the stored pointer.

## Native Data Association

`PutData(nativeKey, nativeValue, eventObject)` associates one native address with another native value in the global `marshal_data` hash table. When an event object is supplied, the association is also retained in the Duktape heap stash for callback lifetime management. `RemoveData` removes the association for a key.

The Windows custom handler with index 55 uses this table to locate a window procedure and an optional event emitter. The table is protected by the MicroStack hash-table lock during lookup, insertion, and removal.

## Threading And Lifetime Rules

The module relies on strict ownership and thread-affinity rules:

1. Duktape objects must be accessed on the context's event-loop or MicroStack chain thread.
2. Cross-thread callbacks schedule work through `Duktape_RunOnEventLoop` or `ILibChain_RunOnMicrostackThread` and wait where a native caller requires a synchronous return.
3. Native-variable memory is freed only when auto-free is enabled.
4. Dereferenced variables retain their root variable to prevent premature reclamation.
5. Native proxy finalizers unload libraries loaded by the proxy.
6. Async finalizers signal worker shutdown; during context shutdown, worker handles may be deferred to the context thread list.
7. Global callback registrations are removed when the Duktape context or chain is finalized.
8. Callback arguments are represented as non-owning variables unless the caller explicitly transfers ownership.

## Error Handling And Limits

Common errors include invalid variable parameters, unsupported variable sizes, missing native symbols, invalid wrapped objects, duplicate asynchronous operations, unavailable callback indices, and more than 20 native method arguments. Callback proxies reject more than nine callback parameters, while ordinary generic global callbacks reject more than eight parameters.

Native calls do not perform type discovery. A successful symbol lookup does not guarantee that the supplied argument layout or calling convention is correct. Incorrect signatures can corrupt memory or crash the process.

## Public API Summary

| API | Role |
| --- | --- |
| `CreateVariable`, `CreateInteger`, `CreateShort`, `CreatePointer` | Allocate or wrap native memory. |
| `CreateNativeProxy` | Load a native library. |
| `NativeProxy.CreateMethod` | Resolve and expose a native symbol. |
| `CreateCallbackProxy` | Build a callback function pointer and state pair. |
| `GetGenericGlobalCallback` | Register a thread-aware global callback. |
| `GetGenericGlobalCallbackEx` | Register an extended callback-table entry. |
| `PutGenericGlobalCallbackEx` | Release an extended callback entry. |
| `WrapObject`, `UnWrapObject` | Preserve Duktape object identity through a buffer. |
| `StashObject`, `UnstashObject` | Store and retrieve objects by heap pointer. |
| `ObjectToPtr`, `ObjectToPtr_Verify` | Convert and validate object pointers. |
| `MarshalFunction`, `MarshalFunctions` | Turn native function addresses into callable methods. |
| `PutData`, `RemoveData` | Associate native addresses with callback data. |
| `GetCurrentThread` | Return the current native thread identifier as a string. |

## Operational Guidance

Use fixed-size constructors such as `CreateInteger` and `CreatePointer` when the native signature is known. Use `Deref` to model structures and pointer fields without copying memory, and call `toBuffer` only when an external buffer view is compatible with the native API.

Prefer `async` or `threadDispatch` for blocking native operations. Use `wait` only when the caller can safely block and the operation is not a dispatcher-only call. Always retain callback proxies and their state for at least as long as native code can invoke them, and close global callbacks when native registration ends.

Because the module exposes raw addresses and dynamic library entry points, it should be used only with trusted native libraries and validated signatures. Memory ownership, ABI compatibility, and callback lifetime are application responsibilities.
