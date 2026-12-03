# Meshconsole Main

## Overview

The Meshconsole Main module is the native executable entry point for MeshAgent. It converts platform-specific process arguments into MeshAgent runtime behavior, optionally prepares embedded JavaScript, configures signal and exception handling, starts the native agent host, and returns the host's exit code.

The module is implemented in `meshconsole/main.c`. It is intentionally thin in terms of business logic: the executable coordinates startup and dispatches substantial functionality to the MeshAgent host, Duktape script container, MicroStack utilities, macOS permission and installation helpers, and the optional macOS KVM server.

The module supports Windows, POSIX systems, and macOS-specific application-bundle, permission, installation, and KVM workflows. Its two documented core data structures are the platform directory-entry type `dirent` and the POSIX signal-action type `sigaction`. These are not application-level domain objects; they provide operating-system integration for filesystem cleanup and signal configuration.

## Responsibilities

Meshconsole Main is responsible for:

- Selecting the native entry point, including `wmain` on Windows and `main` elsewhere.
- Converting Windows wide-character arguments to UTF-8-compatible narrow strings.
- Installing optional POSIX crash diagnostics and platform-specific shutdown handlers.
- Detecting embedded JavaScript and mapping command-line modes to generated scripts.
- Handling informational, licensing, version, update, debugging, identity, and execution commands that can exit before the agent host starts.
- Supporting macOS Finder launches, installation assistance, TCC permission checks, application-bundle working-directory setup, and KVM session startup.
- Configuring signal, console-control, and exception behavior before starting the host.
- Creating, starting, stopping, and destroying the `MeshAgentHostContainer`.
- Exposing diagnostic helpers for chain snapshots and timer information.

## Architectural Position

Meshconsole Main is the process boundary between the operating system and the reusable MeshAgent runtime. It does not implement the agent protocol itself. Instead, it prepares inputs and lifecycle state for `MeshAgent_Create`, `MeshAgent_Start`, `MeshAgent_Stop`, and `MeshAgent_Destroy`.

```mermaid
flowchart LR
    OS["Operating System"] --> Entry["Meshconsole Main Entry Point"]
    Entry --> Args["Argument And Environment Dispatch"]
    Entry --> Platform["Platform Integration"]
    Entry --> Script["Embedded JavaScript Selection"]
    Entry --> Host["MeshAgent Host Container"]
    Host --> Core["Agent Core Runtime"]
    Host --> Micro["MicroStack And Microscript Services"]
    Platform --> Host
```

The module tree places Meshconsole Main beside the platform KVM modules, agent core, microscript modules, and MicroStack modules. Those neighboring modules provide the implementations that the entry point invokes; Meshconsole Main supplies process-level orchestration rather than duplicating their internal protocols.

## Startup Lifecycle

The normal startup path follows a staged sequence. Some command-line modes terminate earlier and therefore do not create an agent host.

```mermaid
sequenceDiagram
    participant OS as Operating System
    participant Main as Meshconsole Main
    participant Script as Script Container
    participant Host as Agent Host
    participant Runtime as Agent Runtime
    OS->>Main: Start process with arguments
    Main->>Main: Normalize platform arguments
    Main->>Main: Apply platform launch policy
    Main->>Script: Detect embedded JavaScript
    Script-->>Main: Script buffer and length
    Main->>Main: Map command mode when required
    Main->>Host: Create host with capability flags
    Main->>Host: Attach embedded script
    Main->>Host: Start host
    Host->>Runtime: Run agent event loop
    Runtime-->>Host: Exit status
    Host-->>Main: Return from start loop
    Main->>Host: Destroy host
    Main-->>OS: Return exit code
```

### Early Process Stages

Before normal host startup, the entry point performs platform-dependent preparation:

1. On OpenBSD, it records the resolved executable path.
2. On Windows, it converts `wargv` entries into allocated narrow-character strings and later frees them with `wmain_free`.
3. On POSIX systems, it may install the MicroStack crash handler unless stack debugging is disabled.
4. On macOS, it adjusts the working directory for an application bundle.
5. On macOS Finder launches, it handles modifier-key workflows before command processing that could trigger TCC prompts.
6. It asks the script container whether JavaScript is embedded in the executable.

### Host Creation And Shutdown

When no early-return command has claimed the process, the module creates a host with `MeshAgent_Create`. The temporary capability mask is enabled when the first argument is `connect`; otherwise the initial mask is zero. The selected JavaScript pointer and length are copied into the host's embedded-script fields.

`MeshAgent_Start` runs in a retry loop while it returns a nonzero value. Once the start loop finishes, the entry point reads `agentHost->exitCode`, destroys the host, clears the global host pointer, and returns the captured code.

Windows additionally wraps host startup in structured exception handling and emits Windows exception diagnostics. POSIX builds release the optional crash-handler allocation after host destruction.

## Command Dispatch

The first argument controls several process modes. The following table describes behavior implemented directly by Meshconsole Main.

| Argument | Behavior | Host Started |
| --- | --- | --- |
| `-export` | Generates a script that expands embedded code through `code-utils`, then exits through the script. | Only through the script runtime |
| `-import` | Generates a script that shrinks code through `code-utils`, then exits through the script. | Only through the script runtime |
| `-exec` | Executes the following argument as JavaScript when no embedded script is already selected. | Script-dependent |
| `-b64exec` | Base64-decodes the following argument into JavaScript. | Script-dependent |
| `-nodeid` | Prints the agent node identifier through `_agentNodeId`. | Script-dependent |
| `-nodeid-base64` | Prints a validated base64 representation of the node identifier. | Script-dependent |
| `-name` | Prints the service name from `_agentNodeId`. | Script-dependent |
| `-agentHash` | Prints the first 16 hexadecimal characters of the executable SHA-384 hash. | Script-dependent |
| `-agentFullHash` | Prints the full executable SHA-384 hash. | Script-dependent |
| `-daemon` | Generates the `daemon.agent()` script. | Script-dependent |
| `-licenses` | Prints MeshAgent, Duktape, and zlib license notices and exits. | No |
| `-info` | Prints build, commit, TLS, architecture, and detected-OS information through a generated script. | Script-dependent |
| `-updaterversion` | Prints updater protocol version `1` and exits. | No |
| `-version` | On macOS, prints `CFBundleShortVersionString` from the embedded plist. Other platforms report that the mode is unsupported. | No |
| `-kvm1` | On linked macOS KVM builds, starts the reversed-architecture KVM server. | No normal host |
| `-tccCheck` | On linked macOS KVM builds, checks permissions in a child process and communicates one result byte through a pipe. | No normal host |
| `-faddr` | Formats a chain debug address and prints it. | No |
| `-fdelta` | Formats a chain debug delta and prints it. | No |
| `connect` | Enables the temporary authentication capability before normal host startup. | Yes |
| `-update:` | Generates an `agent-installer` update script when no other script has been selected. | Yes through the script |

The embedded script takes precedence in several modes. The `--no-embedded=1` and `--no-embedded="1"` arguments explicitly disable an embedded script, allowing command-specific behavior to proceed.

## Embedded JavaScript Selection

The entry point obtains embedded JavaScript with `ILibDuktape_ScriptContainer_CheckEmbedded`. The resulting buffer and length are treated as process startup state. The selection rules are:

- An embedded script is used when present unless explicitly disabled.
- `-export`, `-import`, `-exec`, `-b64exec`, identity modes, hashing modes, `-daemon`, and `-info` can synthesize a script when no embedded script is active.
- `-update:` creates a script that supports both a newer `*` argument form and a legacy argument form.
- The selected script is assigned to `meshCoreCtx_embeddedScript` and `meshCoreCtx_embeddedScriptLen` before host startup.

```mermaid
flowchart TD
    Start["Read Process Arguments"] --> Embedded["Check For Embedded JavaScript"]
    Embedded --> Disabled{{"Explicitly Disabled?"}}
    Disabled -->|"Yes"| None["Clear Embedded Script"]
    Disabled -->|"No"| Existing["Retain Embedded Script"]
    None --> Mode["Inspect Command Mode"]
    Existing --> Mode
    Mode --> Generated{{"Mode Requires Generated Script?"}}
    Generated -->|"Yes"| Build["Build Or Decode Script"]
    Generated -->|"No"| Host["Attach Current Script To Host"]
    Build --> Host
```

## Platform Integration

### Windows

Windows uses `wmain` and converts each wide-character argument to an allocated narrow string. The converted array is passed to the host and released on every relevant return path.

The console handler recognizes `CTRL_C_EVENT` and `CTRL_BREAK_EVENT`. If a host exists, it requests a graceful stop with `MeshAgent_Stop`; other control events are not handled. Normal host execution is enclosed in structured exception handling, and the module configures the C runtime to report memory leaks during debugging builds.

### POSIX

POSIX builds can install a crash handler through `ILib_POSIX_InstallCrashHandler`. They ignore `SIGPIPE` and register `BreakSink` for `SIGINT`.

The first interrupt prints a graceful-shutdown message and asks the host to stop. A second interrupt prints a force-exit message and exits with status `1`. This gives the running agent one opportunity to terminate cleanly while still providing an emergency escape path.

The `sigaction` component is used to install an ignored `SIGPIPE` handler through an explicit `struct sigaction`. The handler mask is cleared and flags are set to zero before registration.

### macOS Application Launches

When compiled for macOS, the entry point adjusts the working directory for application bundles and recognizes Finder launches through the `LAUNCHED_FROM_FINDER` environment variable.

- A Command-key launch redirects standard output and error to `/tmp/meshagent-install-ui.log`, opens the installation assistant, and exits after the assistant closes.
- A Shift-key launch opens the TCC permissions window and returns its result.
- A normal Finder launch exits without opening a user interface.
- Install, upgrade, uninstall, full-install, full-uninstall, and update flags suppress the Finder launch check so those operations can proceed through their command paths.

The `get_embedded_version` helper reads the Mach-O `__TEXT,__info_plist` section, parses it as a Core Foundation property list, and returns `CFBundleShortVersionString` as an allocated C string. The caller frees the returned value.

### macOS KVM And TCC Modes

When `_LINKVM` is enabled, `-kvm1` starts the reversed-architecture KVM server. A service identifier can be supplied with `--serviceId=`. If it is absent, Meshconsole Main resolves its executable path, scans `/Library/LaunchAgents` for plist files, and uses shared plist helpers to find the LaunchAgent whose `ProgramArguments` references the executable.

The service identifier parser removes an optional `-agent` suffix and separates identifiers of the form `meshagent.service.company` into service and company names. If no identifier can be found, the default identifier is `meshagent`.

The `-tccCheck` path checks Accessibility, Full Disk Access, and Screen Recording permissions in a child process. If all permissions are granted, it writes a zero byte to the supplied pipe. Otherwise, it shows the TCC permissions window and writes a byte indicating whether the user selected the do-not-remind option.

Before normal linked-KVM startup, stale socket and session files are removed. The module also clears entries under `/var/run/meshagent` while preserving the directory itself. This prevents stale session artifacts from triggering a KVM launch before the socket is ready.

The `dirent` component supports both LaunchAgent discovery and cleanup of the runtime directory. The code checks directory entry names and, for cleanup, distinguishes directories from regular files through `d_type`.

## Data And Resource Ownership

Meshconsole Main uses several ownership conventions that maintainers must preserve:

- `ILibString_Copy`, `ILibMemory_AllocateRaw`, and `ILibBase64Decode` produce script buffers that are passed to the host as embedded-script memory.
- macOS version strings, service identifiers, plist-derived paths, and parsed service names are dynamically allocated and explicitly freed by their owning paths.
- Windows argument buffers are released with `wmain_free` before early returns and after normal execution.
- The host is always destroyed after the startup loop completes, and the global `agentHost` pointer is reset to `NULL`.
- The POSIX crash-handler allocation is released after normal host teardown when stack debugging is enabled.
- Pipe descriptors used by `-tccCheck` are closed by the child after the result byte is written.

Because early-return paths are numerous, changes to argument dispatch should be checked for platform-specific cleanup regressions, especially on Windows where the argument array is separately allocated.

## Diagnostics And Debugging Hooks

Three process-level helpers are defined after `main`:

- `_fdsnap` evaluates a Duktape expression that prints a MicroStack chain snapshot and timer information.
- `_fdsnap2` routes console output to the log destination before printing the same snapshot and timer information.
- `_timerinfo` retrieves timer metadata with `ILibChain_GetMetadataForTimers`, prints it, and releases the returned string.

These helpers depend on the global `agentHost` and `gILibChain` state. They are intended for diagnostics after the runtime has been initialized and should not be called before the corresponding host and chain objects exist.

## Failure And Exit Behavior

The entry point returns a negative value when macOS bundle working-directory setup fails. Explicit informational and utility modes generally return zero after printing their result. The TCC child returns `1` when its pipe argument is missing and otherwise returns after communicating its result.

Normal agent execution returns the exit code stored by the host. A second POSIX interrupt exits immediately with status `1`. Windows structured exception handling reports the exception and performs platform cleanup, while the normal C return value remains governed by the path that completed execution.

## Maintenance Guidance

When modifying Meshconsole Main:

- Preserve the ordering of macOS Finder and TCC checks, because early permission prompts are intentionally avoided for unsupported launch contexts.
- Keep generated JavaScript modes mutually consistent with embedded-script precedence and `--no-embedded` handling.
- Add cleanup to every new early-return path, including Windows argument cleanup where applicable.
- Keep signal handlers minimal and delegate shutdown to `MeshAgent_Stop` rather than destroying the host directly from a signal context.
- Treat service identifiers and plist values as untrusted external strings; preserve bounded copies and explicit allocation cleanup.
- Avoid writing diagnostic output in modes that promise machine-readable output, particularly `-nodeid-base64`.
- Retain the host lifecycle order: create, attach script, start, capture exit code, destroy, and clear the global pointer.
- Test command dispatch separately on Windows, POSIX, regular macOS launches, Finder launches, and linked-KVM macOS builds.

## Summary

Meshconsole Main is the executable coordinator for MeshAgent. Its core flow is platform preparation, command and script selection, host creation, runtime startup, and deterministic teardown. The `dirent` and `sigaction` structures anchor its operating-system integration: directory entries support macOS service and session management, while signal actions support safe POSIX shutdown behavior. All higher-level networking, scripting, authentication, remote desktop, compression, and platform services remain delegated to the agent-core, microscript, MicroStack, and platform modules assembled by the executable.
