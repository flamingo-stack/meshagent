
# Development Environment Setup

MeshAgent is a cross-platform native endpoint agent, written primarily in C with an embedded Duktape-based "Microscript" JavaScript runtime, plus supporting C++ components (Windows crypto, KVM input/capture) and vendored third-party libraries (OpenSSL, zlib, libjpeg-turbo). There is no `package.json` or `pom.xml` in this repository — it is built with native toolchains (`gcc`/`clang`/MSVC), not npm or Maven. This guide covers the editor, tools, and environment variables you need to work productively in this codebase.

> For the architectural big picture before you start editing code, see [`../../reference/architecture/README.md`](../../reference/architecture/README.md) and the generated [`ecosystem.md`](../../reference/architecture/ecosystem.md). MeshAgent currently publishes no artifact consumed by another indexed repository and the index coverage is partial, so treat this as a standalone native codebase rather than a package with downstream consumers.

## Before You Start

Read [`../../getting-started/prerequisites.md`](../../getting-started/prerequisites.md) and [`../../getting-started/introduction.md`](../../getting-started/introduction.md) first if you have not already — they cover account/community access and the project's overall purpose. This document assumes you can already clone the repository:

```bash
git clone https://github.com/flamingo-stack/meshagent.git
cd meshagent
```

## Repository Layout You Will Touch Most

| Directory | Contents |
| --- | --- |
| `meshcore/` | Agent-core native runtime: lifecycle, config, WebSocket control channel, KVM, crypto (`meshcore/agentcore.c`, `meshcore/signcheck.c`, `meshcore/wincrypto.cpp`) |
| `microscript/` | Duktape engine bindings and JS-facing native modules (`microscript/duktape.c`, `microscript/ILibDuktape_ScriptContainer.c`) |
| `microstack/` | Event-driven native networking/foundation layer (`microstack/ILibParsers.c`, `microstack/ILibAsyncSocket.c`, `microstack/ILibWebClient.c`, `microstack/ILibWebServer.c`) |
| `modules/` | Pure-JavaScript modules loaded at runtime by the Microscript engine (`modules/daemon.js`, `modules/amt.js`, `modules/win-registry.js`, etc.) |
| `meshconsole/` | Executable entry point (`meshconsole/main.c`) |
| `meshreset/` | Windows service reset/removal utility (`meshreset/main.c`) |
| `openframe/` | OpenFrame integration glue (machine ID / token extraction) |
| `lib-jpeg-turbo/`, `meshcore/zlib/`, `openssl/`, `openssl-1.1.1f/` | Vendored third-party libraries used by the KVM/compression/TLS code paths |
| `samples/webrtc/` | Standalone WebRTC sample clients (C and C#) — see `samples/webrtc/C# Sample/WebRTC Sample.csproj` |

For a deeper tour of how these layers interact at runtime, read [`../architecture/README.md`](../architecture/README.md).

## Required Development Tools

Because this is a native, multi-platform C/C++ codebase with an embedded scripting engine, your toolchain depends on which platform you are building for. At minimum you need:

| Tool | Why you need it |
| --- | --- |
| A C compiler (GCC or Clang on Linux/macOS, MSVC on Windows) | Compiles `meshcore/`, `microstack/`, `microscript/`, and vendored C sources |
| A C++ compiler (same toolchain, C++ mode) | Compiles C++ files such as `meshcore/wincrypto.cpp`, `meshcore/wincrypto-dualmode.cpp`, `meshcore/KVM/Windows/tile.cpp`, `meshservice/firewall.cpp` |
| `git` | Source control |
| Platform SDK / headers | Windows: Win32 SDK (`winsock2.h`, `Windows.h`, `Tlhelp32.h`); macOS: Xcode command line tools (CoreGraphics, IOKit, Carbon, ApplicationServices, CoreFoundation frameworks referenced in `meshconsole/main.c`); Linux: X11 development headers for the KVM subsystem (`meshcore/KVM/Linux/linux_kvm.c` uses X11/XTest) |
| OpenSSL development headers | The build links against OpenSSL; vendored headers live in `openssl/include/openssl` and `openssl-1.1.1f/include/openssl` |

> **Note:** No `cliFiles`, shell bootstrap scripts, or Docker Compose files were found in this repository's verified manifest. There is no single "run this script" bootstrap — building MeshAgent means invoking your platform's native compiler/toolchain directly against the sources under `meshcore/`, `microscript/`, and `microstack/`, linking the vendored `meshcore/zlib`, `lib-jpeg-turbo`, and OpenSSL headers as needed for your target platform.

### Platform-Specific Notes

- **Windows**: The service entry point lives in `meshservice/ServiceMain.c`; the reset/uninstall helper is `meshreset/main.c`, which uses the Win32 Service Control Manager APIs (`OpenSCManager`, `OpenService`, `ControlService`) and registry APIs directly — build this with an MSVC toolchain that provides `<windows.h>`, `<Tlhelp32.h>`, and `<shlobj.h>`.
- **macOS**: `meshconsole/main.c` links against `ApplicationServices`, `CoreGraphics`, and `CoreFoundation` frameworks when built with the `_LINKVM` KVM flag, and uses Mach-O section APIs (`mach-o/getsect.h`, `mach-o/ldsyms.h`) to read an embedded `Info.plist`. macOS-specific platform code also lives under `meshcore/MacOS/` (bundle detection, TCC permission checks, plist utilities).
- **Linux**: The KVM capture/input path under `meshcore/KVM/Linux/` (`linux_kvm.c`, `linux_tile.c`, `linux_events.c`, `linux_compression.c`) requires X11 and XTest headers to build.
- **Embedded Duktape runtime**: `microscript/duk_config.h` is a generated configuration header (genconfig.py, targeting Duktape v2.6.0) that auto-detects your OS/compiler/architecture via preprocessor macros — you generally do not need to regenerate it by hand for a standard desktop build.

## IDE Recommendations and Setup

Any editor capable of C/C++ IntelliSense and a compile-commands database works well here. Recommended options:

### Visual Studio Code (Cross-Platform)

VS Code is a good default for this repository because it handles the mixed C/C++/JavaScript nature of the codebase (native agent core plus the `modules/*.js` Microscript modules) in one editor.

Recommended extensions:

| Extension | Purpose |
| --- | --- |
| C/C++ (Microsoft) | IntelliSense, debugging, and code browsing for `meshcore/`, `microstack/`, `microscript/` |
| C/C++ Extension Pack | Bundles the C/C++ tools plus CMake Tools if you introduce a build-system wrapper locally |
| ESLint or plain JavaScript language support | Editing the `modules/*.js` Microscript JS modules (these run inside the embedded Duktape engine, not Node.js, so do not expect Node built-ins to resolve) |
| GitLens | Blame/history context when navigating long-lived files like `microstack/ILibParsers.c` |
| hexdump / Hex Editor | Occasionally useful when inspecting binary wire formats defined by `#pragma pack(push,1)` structs |

Because there is no `compile_commands.json` generator checked into the repository, IntelliSense accuracy will depend on manually configuring include paths (`meshcore/`, `microstack/`, `microscript/`, `openssl/include`, `lib-jpeg-turbo/includes`) in your workspace's C/C++ configuration.

### Visual Studio (Windows)

For Windows-specific work — the service host (`meshservice/`), the reset tool (`meshreset/`), the Windows KVM path (`meshcore/KVM/Windows/`), and `meshcore/wincrypto.cpp` — full Visual Studio gives you the Win32/MSVC debugger and resource editor (several directories ship a `resource.h`, e.g. `meshconsole/resource.h`, `meshreset/resource.h`, `meshservice/resource.h`). The included C# WebRTC sample project, `samples/webrtc/C# Sample/WebRTC Sample.csproj`, targets `.NET Framework 4.5` (`TargetFrameworkVersion` `v4.5`) and Windows Forms, and opens directly in Visual Studio.

### Xcode (macOS)

For macOS platform code (`meshcore/MacOS/`, the `_LINKVM` KVM path, and the Installation Assistant / TCC permission windows referenced from `meshconsole/main.c`), Xcode's framework-aware indexing understands `CoreGraphics`, `ApplicationServices`, `CoreFoundation`, and `IOKit` headers directly, which plain text editors do not.

### Editor Extensions and Plugins Checklist

Regardless of which editor you choose, confirm it can:

- Resolve C/C++ includes rooted at the repository root (`meshcore/`, `microstack/`, `microscript/`, `lib-jpeg-turbo/includes`, `openssl/include`, `openssl-1.1.1f/include`) so navigation and autocomplete work across subsystems.
- Syntax-highlight and lint plain JavaScript for the `modules/*.js` tree — these are Microscript/Duktape modules, not Node.js or browser scripts, so disable Node/browser-specific globals warnings if your linter assumes a different runtime.
- Highlight preprocessor branches (`#ifdef WIN32`, `#ifdef __APPLE__`, `#if defined(_POSIX)`) clearly, since nearly every cross-platform file in `meshcore/` and `microstack/` is guarded this way — see the platform dispatch at the top of `meshconsole/main.c` for a representative example.
- Respect `.editorconfig`/existing indentation in C files rather than reformatting whole files on save, since this is a long-lived codebase with consistent historical style.

## Required Development Tools Summary

```text
Core toolchain (pick based on target OS):
  - GCC or Clang (Linux/macOS)
  - MSVC (Windows, via Visual Studio or Build Tools)

Supporting tools:
  - git
  - OpenSSL development headers (see openssl/include/openssl, openssl-1.1.1f/include/openssl)
  - X11 + XTest development headers (Linux KVM builds only)
  - Xcode command line tools / frameworks (macOS KVM + install-UI builds only)
  - Windows SDK (Win32 service, registry, and KVM builds only)
```

## Environment Variables for Development

MeshAgent's native code reads a small number of environment variables and preprocessor-level platform defines rather than a `.env` file (there is no `.env.example` or npm-style config in this repository). The ones visible in the source are:

| Variable | Where it is read | Effect |
| --- | --- | --- |
| `LAUNCHED_FROM_FINDER` | `meshconsole/main.c` | On macOS, when set (and no install/uninstall flag is present on the command line), the agent checks this to decide whether it was double-clicked from Finder, and branches into the Installation Assistant UI, the TCC permissions UI, or a silent exit depending on which modifier key is held |

Beyond that single documented runtime variable, platform behavior in this codebase is controlled primarily through **compiler preprocessor defines**, not shell environment variables. These are effectively your "build-time configuration" and should be treated the same way you would treat environment variables when setting up a local toolchain:

| Define | Set by / meaning |
| --- | --- |
| `WIN32` | Enables the Windows code paths (winsock headers, Win32 service APIs); per rule `MESHAGEN-006` / `MESHAGEN-007-2`, any file including `<winsock2.h>`, `<ws2tcpip.h>`, `<Windows.h>`, `<WinBase.h>`, or `<iphlpapi.h>` must guard that include with `#ifdef WIN32` |
| `__APPLE__` | Enables macOS-specific code in `meshconsole/main.c` and `meshcore/MacOS/` |
| `_POSIX` | Enables POSIX signal handling and crash-handler installation paths (see the `BreakSink` handler in `meshconsole/main.c`) |
| `_LINKVM` | Enables the macOS KVM remote-control subsystem (CoreGraphics capture, XTest-equivalent input injection) |
| `_OPENBSD` | Enables an OpenBSD-specific executable path resolution (`realpath`) in `meshconsole/main.c` |
| `MEMORY_CHECK` | Enables CRT debug heap checks (`_CrtSetDbgFlag`, `_CrtDumpMemoryLeaks`) on Windows debug builds, as seen in `meshreset/main.c` |
| `_DEBUG` | Standard MSVC debug-build define; toggles `_CrtSetDbgFlag`/`DEBUG_NEW` blocks |

> Set these as compiler flags (`-DWIN32`, `-D_POSIX`, etc.) in your build invocation or IDE project settings rather than as shell environment variables — the codebase does not read them via `getenv()` except for `LAUNCHED_FROM_FINDER`.

### Runtime CLI Flags (Not Environment Variables, But Related)

`meshconsole/main.c` also accepts a set of command-line flags useful while developing/debugging locally, including `-export`, `-import`, `-exec <script>`, `-b64exec <base64>`, `-nodeid`, `-nodeid-base64`, `-name`, `-agentHash`, `-agentFullHash`, `-daemon`, and `-licenses`. These are handled directly in `wmain`/`main` in `meshconsole/main.c` and are the fastest way to exercise the embedded Microscript runtime without a full agent-server round trip (for example, `-exec` runs an arbitrary inline script, and `-nodeid` prints the agent's node ID via the `_agentNodeId` module).

## Naming and Style Conventions to Configure in Your Editor

The active code-review rules for this repository encode several strict naming boundaries between subsystems. Configuring your editor's snippets/templates to match these up front will save review cycles:

- Everything under `microstack/` must use the `ILib` prefix (`ILibParsers`, `ILibChain`, `ILibTransport_Send`) — this is the async networking stack's namespace.
- Everything under `microscript/` that binds native code to Duktape/JavaScript must use the `ILibDuktape_` prefix, and internal Duktape heap property keys must start with the `\xFF_` sentinel byte sequence to stay hidden from JS-visible enumeration.
- Public types/functions/macros in `meshcore/` must use `MeshAgent_`, `MeshAgentHost`, or `MeshCommand_` prefixes.
- `#pragma pack(push,1)` must always be paired with a matching `#pragma pack(pop)` in the same file.
- Windows-only headers (`winsock2.h`, `ws2tcpip.h`, `Windows.h`, `WinBase.h`, `iphlpapi.h`) must be wrapped in `#ifdef WIN32` guards so POSIX builds keep compiling.
- C enums follow `typedef enum TagName { ... } TagName;`, with the tag matching the typedef name.
- New first-party `.c`/`.h`/`.js` files under `meshcore/`, `microstack/`, `microscript/`, `modules/`, `samples/`, and `meshreset/` must carry the Apache License 2.0 header with the Intel Corporation copyright line; vendored third-party trees (`openssl/`, `openssl-1.1.1f/`, `lib-jpeg-turbo/`) are exempt.
- C++ files touching the `openframe/` integration follow the osquery conventions: an SPDX `(Apache-2.0 OR GPL-2.0-only)` header, an `osquery` namespace wrapper, and `osquery::Status` return values instead of thrown exceptions.

Many editors can enforce the header-comment and brace-style parts of this automatically via a file template or snippet; the naming-prefix rules are best caught by habit and by code review, since they are semantic rather than purely syntactic.

## Next: Local Development Workflow

Once your toolchain is installed and your editor can navigate `meshcore/`, `microstack/`, and `microscript/`, continue to [`./local-development.md`](./local-development.md) for day-to-day build/run/debug workflow, and to [`../contributing/guidelines.md`](../contributing/guidelines.md) before opening a pull request. Security-sensitive changes (anything touching `meshcore/signcheck.c`, `meshcore/wincrypto.cpp`, or the OpenSSL integration) should also be checked against [`../security/README.md`](../security/README.md).
