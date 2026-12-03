# Microscript Duktape

## Purpose

The Microscript Duktape module embeds and exposes the Duktape 2.6.0 JavaScript engine used by MeshAgent's microscript subsystem. It provides the portable C ABI needed to create a JavaScript heap, exchange values through a stack-based API, evaluate or compile ECMAScript, manage memory and errors, and optionally attach a debugger.

This module is the engine layer rather than the complete microscript host. Host-facing capabilities such as streams, networking, file access, child processes, and script-container orchestration are implemented by neighboring Microscript modules in the module tree. Those modules use the context, value, callback, buffer, and error primitives defined here.

The indexed implementation consists of two headers:

- `microscript/duk_config.h` supplies platform, architecture, compiler, type, byte-order, math, memory, and feature configuration. Its core components are `meshagent.microscript.duk_config::duk_context` and `meshagent.microscript.duk_config::duk_hthread`.
- `microscript/duktape.h` supplies the public Duktape API and public data structures. Its core components are `meshagent.microscript.duktape::duk_function_list_entry`, `meshagent.microscript.duktape::duk_memory_functions`, `meshagent.microscript.duktape::duk_number_list_entry`, `meshagent.microscript.duktape::duk_thread_state`, and `meshagent.microscript.duktape::duk_time_components`.

## Architecture Overview

Microscript Duktape has three logical layers. The configuration layer normalizes the host build environment, the public API layer defines the embedding contract, and the host modules use that contract to expose MeshAgent functionality to JavaScript.

```mermaid
flowchart TD
    Build["Host compiler and platform"] --> Config["duk_config.h configuration"]
    Config --> Types["Portable Duktape types and feature flags"]
    Types --> Api["duktape.h public C API"]
    Api --> Heap["Duktape heap and execution context"]
    Api --> Host["Microscript host modules"]
    Host --> Script["MeshAgent JavaScript runtime"]
    Heap --> Script
```

The module does not define a separate application protocol. Instead, it establishes the in-process boundary between native MeshAgent code and JavaScript values. A `duk_context` identifies the active execution context and value stack; native functions receive that context, inspect arguments, push results, and return a `duk_ret_t` or throw a Duktape error.

## Component Responsibilities

### Configuration Layer

`duk_config.h` is generated for Duktape 2.6.0 and performs compile-time adaptation rather than runtime orchestration.

Its responsibilities include:

- Detecting operating systems such as Windows, Apple platforms, Linux, BSD, Android, Solaris, AIX, HPUX, QNX, Emscripten, and generic Unix or fallback targets.
- Detecting architectures including x86, x64, x32, ARM32, ARM64, MIPS, PowerPC, SPARC, RISC-V, SuperH, Motorola 68k, and generic targets.
- Detecting Clang, GCC, MSVC, Emscripten, TinyC, VBCC, and other compiler families.
- Selecting byte order and IEEE double layout, including little-endian, big-endian, and mixed-endian double handling.
- Defining portable integer, pointer, size, index, codepoint, floating-point, Boolean, return-code, and error-code types.
- Selecting alignment and object-layout behavior, packed value representations, compiler visibility attributes, inlining behavior, branch hints, byte swapping, and variadic argument copying.
- Mapping standard allocation, memory, string, math, time, setjmp, and floating-point operations to Duktape configuration macros.
- Enabling or disabling engine features and enforcing consistency checks for unsupported or conflicting configuration options.

The two configuration-layer core components represent the engine context types:

- `duk_context` is the public-facing alias for `struct duk_hthread`. Native host code passes it to nearly every API operation.
- `duk_hthread` is the internal thread representation referenced by the public context alias. The configuration header deliberately keeps the internal structure opaque to API consumers.

### Public API Layer

`duktape.h` is a single-file public header for Duktape 2.6.0. It includes the configuration header, prevents C++ name mangling with an `extern "C"` boundary, and declares the embedding API.

The public data structures have focused roles:

- `duk_memory_functions` groups custom allocation, reallocation, and free callbacks with their opaque user-data pointer.
- `duk_function_list_entry` describes a native function by property name, C callback, and argument count. It supports bulk installation of native functions on an object.
- `duk_number_list_entry` describes a named numeric constant for bulk installation.
- `duk_thread_state` stores opaque suspend and resume state. The public structure reserves a fixed byte area so callers do not depend on Duktape internals.
- `duk_time_components` represents a broken-down ECMAScript time value with year, month, day, time-of-day, milliseconds, and weekday fields.

The API also defines callback types for native functions, allocation, fatal errors, safe calls, string decoding or mapping, and debugger transport operations.

## Execution Model

The native embedding model is stack based. Arguments and return values are placed on the context's value stack. API calls use signed indices so callers can address values relative to the current frame or use special values such as `DUK_INVALID_INDEX`.

```mermaid
sequenceDiagram
    participant Host as "Native host"
    participant Ctx as "duk_context"
    participant Engine as "Duktape engine"
    participant Js as "JavaScript program"

    Host->>Ctx: Create heap and context
    Host->>Ctx: Push source, arguments, or callbacks
    Host->>Engine: Evaluate, compile, or call
    Engine->>Js: Execute ECMAScript
    Js-->>Engine: Produce values or throw
    Engine-->>Ctx: Update value stack
    Ctx-->>Host: Read result or protected-call error
    Host->>Ctx: Pop values and destroy heap
```

A typical native operation follows this pattern:

1. Validate or reserve stack capacity with `duk_check_stack()` or `duk_require_stack()`.
2. Read parameters with `duk_get_*`, `duk_opt_*`, or `duk_require_*` functions.
3. Convert values explicitly with `duk_to_*` only when coercion is intended.
4. Call JavaScript with `duk_call*` or a protected `duk_pcall*` variant.
5. Inspect, copy, convert, or return the resulting stack value.
6. Pop temporary values and preserve the stack contract expected by the caller.

## Heap and Memory Management

The heap is created with `duk_create_heap()` or the convenience macro `duk_create_heap_default()`, and released with `duk_destroy_heap()`. Custom memory behavior is supplied through `duk_memory_functions` or directly through the allocator arguments to `duk_create_heap()`.

The API distinguishes raw allocation helpers from managed allocation helpers:

- `duk_alloc_raw()`, `duk_realloc_raw()`, and `duk_free_raw()` avoid side effects such as garbage collection.
- `duk_alloc()`, `duk_realloc()`, and `duk_free()` are context-aware allocation operations.
- `duk_gc()` requests garbage collection and can receive `DUK_GC_COMPACT` to request heap compaction.
- `duk_get_memory_functions()` reports the active allocator callbacks.

The configured engine enables reference counting, a 32-bit reference count, double-linked heap structures, finalizers, voluntary garbage collection, and zeroed buffer data. The configuration also provides conservative limits for call stacks, compiler recursion, regular-expression execution, JSON and CBOR recursion, and the value stack.

## Values, Types, and Buffers

Duktape values are accessed through the context stack. The public type system includes undefined, null, Boolean, number, string, object, buffer, pointer, and light-function values. Additional predicates distinguish arrays, functions, native functions, ECMAScript functions, bound functions, threads, symbols, and buffer storage modes.

The API separates three access styles:

- **Get** operations inspect a value without coercion and return a default for invalid indices or mismatched types.
- **Opt** operations accept an explicit default for undefined or invalid values but reject incompatible non-null values.
- **Require** operations enforce an index and type contract by throwing a Duktape error when validation fails.

Buffers provide a native byte-oriented bridge. The API can push fixed, dynamic, or external buffers, create buffer objects such as ArrayBuffer and typed arrays, resize or steal buffer storage, and configure an external data pointer. The configuration enables buffer-object support and zero-initialized buffer data.

## Stack and Property Operations

The stack API supports index normalization, top management, capacity checks, swapping, duplication, insertion, removal, copying, moving values between contexts, and push or pop operations for primitive and object values.

Property operations support:

- String, length-delimited string, literal, array-index, and borrowed heap-pointer keys.
- Get, put, delete, and existence checks.
- Global-object access.
- Property descriptor retrieval and definition.
- Prototype and finalizer access.
- Object enumeration with controls for hidden properties, symbols, own properties, array indices, and proxy behavior.
- Object sealing, freezing, compaction, and bulk installation of native functions or numeric constants.

These APIs are the mechanism by which host modules construct JavaScript-visible objects and connect native callbacks to script code.

## Compilation, Evaluation, and Calls

The public API supports evaluation and compilation from strings or length-delimited buffers. Compile flags cover eval code, function code, strict mode, shebang comments, source retention, filenames, and safe execution. Convenience macros such as `duk_eval_string()`, `duk_peval_string()`, `duk_compile_string()`, and `duk_pcompile_string()` package common flag combinations.

Calls are available in direct, method, property, constructor, and protected forms:

- `duk_call()`, `duk_call_method()`, and `duk_call_prop()` execute and propagate errors.
- `duk_pcall()`, `duk_pcall_method()`, and `duk_pcall_prop()` return `DUK_EXEC_SUCCESS` or `DUK_EXEC_ERROR` and leave an error value on the stack when execution fails.
- `duk_new()` and `duk_pnew()` invoke constructors.
- `duk_safe_call()` runs a native callback with protected error handling.

The configured feature set includes ECMAScript 6 through 9 features, proxies, promises disabled, regular expressions, symbols, JSON, CBOR, base64 and hexadecimal encoding, bytecode dump and load support, tail calls, traceback generation, and the Duktape built-in object. The configuration should be treated as authoritative for the exact feature profile; the public header alone does not enable every possible Duktape feature.

## Error Handling

Errors use Duktape error codes such as `DUK_ERR_TYPE_ERROR`, `DUK_ERR_RANGE_ERROR`, `DUK_ERR_REFERENCE_ERROR`, `DUK_ERR_SYNTAX_ERROR`, and `DUK_ERR_URI_ERROR`. Native code can create or throw errors through raw functions or convenience macros. Protected calls convert a thrown error into a return status, while unprotected calls transfer control to the active Duktape error handler.

The API provides helpers to inspect error objects and distinguish error categories. Verbose errors, augmented error creation and throwing, traceback support, and a bounded traceback depth are enabled by configuration. Fatal errors use the configured fatal handler or default abort behavior when no handler is provided.

## Native Function Registration

Native functions are represented by `duk_c_function`, which receives a `duk_context *` and returns a `duk_ret_t`. Functions can be pushed individually with `duk_push_c_function()` or installed in bulk with a `duk_function_list_entry` array and `duk_put_function_list()`.

A native callback normally leaves its return values on the context stack and returns their count. It can instead return a negative `DUK_RET_*` value to request a standard error, or use a throwing API for a formatted and categorized exception.

```c
static duk_ret_t native_add(duk_context *ctx)
{
    duk_double_t left = duk_require_number(ctx, 0);
    duk_double_t right = duk_require_number(ctx, 1);

    duk_push_number(ctx, left + right);
    return 1;
}

static const duk_function_list_entry functions[] = {
    { "add", native_add, 2 },
    { NULL, NULL, 0 }
};
```

The example illustrates the contract exposed by `duk_function_list_entry`: a JavaScript property name, a native callback, and a declared argument count. The sentinel entry terminates the list.

## Threads, Suspension, and Debugging

The API can create Duktape threads and move or copy values between contexts. `duk_push_thread_raw()` supports a new global environment flag. The public suspend and resume functions use `duk_thread_state` as an opaque state container, allowing host code to suspend and resume execution without depending on internal thread layout.

Debugger support uses a callback-based transport. `duk_debugger_attach()` accepts read, write, peek, flush, request, and detached callbacks plus opaque user data. `duk_debugger_cooperate()`, `duk_debugger_notify()`, and `duk_debugger_pause()` allow the host to cooperate with the debugger protocol. The configured debug protocol version is 2, while general debug output and debugger support are not enabled as broad compile-time features by default.

## Date and Time Support

The API exposes the current time through `duk_get_now()` and converts between millisecond time values and `duk_time_components` through `duk_time_to_components()` and `duk_components_to_time()`.

`duk_config.h` selects date providers according to the detected platform. Linux, Android, BSD, Apple, Solaris, AIX, HPUX, QNX, and generic POSIX builds use `gettimeofday()`-style providers and reentrant GMT conversion where available. Windows selects Windows time-zone handling and may use a high-resolution time provider depending on the target version. Generic fallback builds use the C `time()` provider and ISO-oriented behavior.

## Portability and Safety Constraints

Several configuration choices are important when integrating the module:

- The build must have a detectable byte order. Compilation fails if byte-order detection cannot produce a supported value.
- The configuration refuses `__FAST_MATH__` because relaxed floating-point semantics can break ECMAScript and Duktape value behavior.
- Pointer, integer, and size types are detected or approximated for older and non-C99 toolchains. The resulting `duk_*` types must be used at the API boundary rather than assuming native C widths.
- Allocator callbacks receive opaque user data and must remain valid for the lifetime of the heap.
- Raw heap pointers obtained through APIs such as `duk_get_heapptr()` are borrowed references and must not outlive the associated heap object or heap.
- Error and protected-call behavior changes control flow. Native callbacks must preserve the expected stack shape before returning or throwing.
- `duk_thread_state` is intentionally opaque. Callers should use the suspend and resume API rather than inspect its reserved storage.
- The header is marked as a Duktape single-file build, so API visibility and internal linkage macros are configured for that embedding model.

## Configuration Feature Profile

The generated defaults establish the following broad runtime profile:

| Area | Enabled or selected behavior |
| --- | --- |
| ECMAScript | ES6, ES7, ES8, and ES9 support, including proxies and exponentiation |
| Built-ins | Array, Boolean, Date, Function, Global, JSON, Math, Number, Object, Performance, Reflect, RegExp, String, Symbol, and Duktape built-ins |
| Data | Buffer objects, zeroed buffer data, base64, hexadecimal, JSON, and CBOR support |
| Memory | Reference counting, mark-and-sweep support, voluntary GC, finalizers, compacting GC request, and 32-bit reference counts |
| Diagnostics | Verbose errors, augmented errors, tracebacks, and verbose executor errors |
| Execution | Tail calls, call-stack and recursion limits, value-stack limits, and cached activation or catcher structures |
| Debugging | Debugger notification support and protocol definitions in the public API, with broad debugger support disabled by default |
| Time | Date built-in with platform-selected current-time and time-zone providers |
| Optional behavior | Promise built-in, fast integers, external strings, execution timeout checks, and several torture or self-test modes disabled by default |

The table summarizes the generated configuration; it is not a substitute for checking the build's preprocessor overrides.

## Integration Guidance

When adding or changing a Microscript host feature, treat Microscript Duktape as the lowest-level JavaScript runtime contract:

1. Include the public Duktape header through the repository's normal build path.
2. Use `duk_context` for all stack and execution operations.
3. Register host functions and constants with `duk_function_list_entry` and `duk_number_list_entry` where bulk registration is appropriate.
4. Validate script input with `duk_require_*` or deliberately coerce with `duk_to_*`.
5. Use protected calls at host boundaries where script errors must be converted into native status handling.
6. Release temporary stack values and destroy heaps through the matching Duktape lifecycle functions.
7. Keep platform-specific behavior in configuration or host modules rather than changing the portable API contract.

## Limitations of This Documentation

The provided core components are public and configuration structures only. They describe the embedding contract and compile-time behavior, but they do not by themselves show how MeshAgent creates script containers, installs host modules, drives an event loop, or maps JavaScript operations to operating-system services. Those behaviors belong to the separate Microscript and MeshCore components listed in the module tree.
