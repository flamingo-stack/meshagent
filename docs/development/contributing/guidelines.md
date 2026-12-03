
# Contributing Guidelines

MeshAgent is a cross-platform native endpoint agent, written primarily in C, with an embedded Duktape-based Microscript (JavaScript) runtime. It is the device-side component in the Flamingo OpenFrame stack, and the code it runs is pulled across multiple platforms (Windows, Linux, macOS, POSIX), so consistency in style, commit discipline, and review are what keep a change safe to ship across all of them.

This document describes how to prepare, submit, and get a change into `flamingo-stack/meshagent` merged. It covers code style, branch naming, the pull request process, commit message format, and the review checklist the automated and human reviewers apply.

> **Note:** This project does not use GitHub Issues or GitHub Discussions for tracking work. Day-to-day coordination happens on the OpenMSP Slack community (https://www.openmsp.ai/, invite: https://join.slack.com/t/openmsp/shared_invite/zt-36bl7mx0h-3~U2nFH6nqHqoTPXMaHEHA). Use the pull request description itself (see the template below) to describe the change and link any relevant external ticket.

## Before You Start

Read these first if you have not already:

- [`../README.md`](../README.md) — development overview
- [`../setup/environment.md`](../setup/environment.md) — environment setup
- [`../setup/local-development.md`](../setup/local-development.md) — local build and run workflow
- [`../architecture/README.md`](../architecture/README.md) — how the pieces of this repository fit together
- [`../../reference/architecture/README.md`](../../reference/architecture/README.md) — repository overview (Meshconsole, agentcore, Microscript, Microstack, KVM, security layers)

## Repository Layout At A Glance

Knowing which layer you are touching tells you which naming convention and header rules apply:

| Directory | Layer | Naming Convention |
| --- | --- | --- |
| `meshcore/` | Agent-core: lifecycle, control channel, scripts, updates, KVM coordination | `MeshAgent_`, `MeshAgentHost`, `MeshCommand_` prefixes |
| `microstack/` | Async networking/event foundation (chains, sockets, parsers, crypto, WebRTC) | `ILib` prefix |
| `microscript/` | Duktape bindings exposing native functionality to JavaScript | `ILibDuktape` prefix |
| `modules/` | Duktape (ES5.1) JavaScript modules loaded by the agent | CommonJS only |
| `meshconsole/` | Executable entry point | — |
| `lib-jpeg-turbo/`, `meshcore/zlib/`, `openssl/`, `openssl-1.1.1f/` | Vendored third-party libraries | Exempt from this project's own conventions |
| `samples/webrtc/` | Native C and C# WebRTC demonstration samples | — |

Before writing new code, skim the matching module under [`../../reference/architecture/README.md`](../../reference/architecture/README.md) so the new code lands in the right layer rather than crossing the `ILib` / `ILibDuktape` / `MeshAgent_` boundaries.

## Code Style And Conventions

### C / C++ (`meshcore/`, `microstack/`, `microscript/`, `meshconsole/`, `meshreset/`, `meshservice/`)

- **Namespace by layer.** Symbols defined under `microstack/` must be prefixed `ILib` (e.g. `ILibParsers`, `ILibChain`, `ILibAsyncSocket_Send`). Symbols defined under `meshcore/` that form the agent's external API must be prefixed `MeshAgent_`, `MeshAgentHost`, or `MeshCommand_`. Do not blur these boundaries — a function living in `meshcore/agentcore.c` should not adopt the `ILib` prefix, and vice versa.
- **License header.** Every first-party `.c`/`.h` file must open with the Apache License 2.0 block comment, including the Intel Corporation copyright line and the canonical URL `http://www.apache.org/licenses/LICENSE-2.0`. Vendored third-party trees (`openssl/`, `openssl-1.1.1f/`, `lib-jpeg-turbo/`) are exempt — do not add or alter their headers.
- **Enums.** Declare enumerations as `typedef enum TagName { ... } TagName;` — the tag name and the typedef name must match. Do not introduce anonymous enums or tag/typedef mismatches.
- **Packed structs.** Any `#pragma pack(push,1)` used for wire-format structs must be closed with a matching `#pragma pack(pop)` in the same file immediately after the struct definitions. Never leave pack state open — it corrupts alignment for every subsequent declaration in the translation unit.
- **Platform headers.** Windows-only headers (`<winsock2.h>`, `<ws2tcpip.h>`, `<Windows.h>`, `<WinBase.h>`, `<iphlpapi.h>`) must only be included inside `#ifdef WIN32` (or equivalent) guards, since this code must also compile on Linux/macOS/POSIX targets.

Example of the expected shape for a new microstack function:

```c
#ifdef WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

typedef enum ILibExampleState
{
    ILibExampleState_Idle,
    ILibExampleState_Active
} ILibExampleState;

#pragma pack(push,1)
struct ILibExampleWireFormat
{
    unsigned char Version;
    unsigned short Length;
};
#pragma pack(pop)

void ILibExample_DoWork(void *chain)
{
    /* ... */
}
```

### JavaScript (`modules/`, `samples/*.js`)

- **CommonJS only.** Use `require()` and `module.exports`; ES6 `import`/`export` is forbidden because the runtime is Duktape (ES5.1-compatible), which does not support ES module syntax.
- **Inline `require()`.** Call `require()` inline at the point of use inside a function body rather than hoisting it to a module-level variable declaration. Modules may not be resolvable at parse time in the Duktape module-loading environment, so this is a correctness convention, not just a style preference.
- **Brace style.** Use Allman style — the opening brace goes on its own line — for function declarations, `if`/`else`, `for`, `try`/`catch`, and object literals passed as arguments.
- **License header.** Same Apache 2.0 + Intel Corporation header requirement as the C sources, for all first-party `.js` files under `modules/`, `samples/`, `microscript/`, `microstack/`, `meshcore/`, and `meshreset/`.

```javascript
module.exports = function ()
{
    var obj = {};

    obj.start = function ()
    {
        var logger = require('logger.js'); // inline require, not hoisted
        logger.log('starting');
    };

    return obj;
};
```

### General

- Keep changes scoped to the layer you are editing. A fix to KVM capture behavior on Linux (`meshcore/KVM/Linux/`) should not also refactor unrelated Microstack networking code in the same pull request.
- Do not modify vendored third-party sources (`openssl/`, `openssl-1.1.1f/`, `lib-jpeg-turbo/`) to fix a local build problem; isolate the fix in this project's own integration code instead.
- Match the existing patterns in the file you are editing before introducing a new one — this repository has established, consistent conventions per layer, and the automated review enforces them.

## Branch Naming And PR Process

1. **Branch from the default branch.** Create your working branch off the repository's default branch.
2. **Name branches by intent**, using a short prefix that matches the kind of change:
   - `fix/` — bug fixes
   - `feat/` — new functionality
   - `chore/` — build, tooling, or maintenance changes that do not alter behavior
   - `docs/` — documentation-only changes

   Follow the prefix with a short, hyphenated description of the change, for example `fix/linux-kvm-tile-detection` or `feat/webrtc-datachannel-retry`.
3. **Keep pull requests focused.** One logical change per pull request — a single bug fix, a single feature, or a single refactor. This keeps the diff reviewable and keeps the automated code review's findings attributable to one concern.
4. **Open the pull request against the default branch** and fill out the pull request template (see below). Reference any related OpenMSP Slack discussion in the description rather than a GitHub issue, since this project does not use GitHub Issues.
5. **Address review feedback in the same branch.** Push additional commits rather than force-pushing over history that reviewers have already commented on, unless a maintainer asks for a squash/rebase before merge.
6. **CI must pass** before merge: the repository's GitHub Actions workflows build and check the change (see `.github/workflows/`), and the automated code reviewer will attach findings based on the active rule catalog described below.

### Pull Request Template

The repository ships a pull request template at `.github/PULL_REQUEST_TEMPLATE.md`. It asks for:

- **Description** — a clear, concise description of what the pull request changes.
- **Improvements** — a step-by-step list of the specific improvements made.
- **Task** — a link to the related task (for example a ClickUp task), or any related requirement.

Fill in each section; an empty template is not a substitute for context the reviewer needs.

### Requesting A Review

Reviews on this repository are handled by the Flamingo Code Review workflow. In practice, as a contributor you do not need to configure anything — opening or updating a pull request, or commenting `@flamingo-review` on it, is enough to trigger a pass. If you want the bot to re-read the entire cumulative diff rather than just what changed since the last pass, comment `@flamingo-review full`.

## Commit Message Format

Write commit messages that explain **what changed and why**, not just what files were touched. Follow these conventions:

- **Subject line**: a short, imperative summary (for example `Fix tile-change detection on Linux KVM capture`, not `Fixed bug` or `updates`).
- **Keep the subject under ~72 characters** where practical, and do not end it with a period.
- **Body (when the change is non-trivial)**: a blank line after the subject, then paragraphs explaining the motivation and approach. Call out any platform-specific implications (Windows vs. Linux vs. macOS) explicitly, since this repository builds across all of them.
- **Reference context, not GitHub issues.** Since this project tracks work in the OpenMSP Slack community rather than GitHub Issues, mention the relevant Slack thread or ClickUp task in the body instead of an issue number if it helps a reviewer understand the motivation.
- **One logical change per commit** where feasible — do not mix a license-header fix with a functional change in the same commit, as that makes the automated and human review of the functional change harder to follow.

Example:

```text
Guard Windows-only headers in ILibIPAddressMonitor

ILibIPAddressMonitor.c included <iphlpapi.h> unconditionally, which
broke the POSIX build. Wrap the include in #ifdef WIN32 to match the
convention used elsewhere in microstack/.
```

## Review Checklist

Before requesting review, confirm your change satisfies the following. These mirror the rules the automated code reviewer enforces against this repository, grouped by what they protect.

### Licensing And Headers

- [ ] Every new or modified first-party `.c`, `.h`, or `.js` file (under `meshcore/`, `microstack/`, `microscript/`, `modules/`, `samples/`, `meshreset/`) carries the Apache License 2.0 header with the Intel Corporation copyright line and the `http://www.apache.org/licenses/LICENSE-2.0` URL.
- [ ] No header was added to, or altered on, a vendored third-party file under `openssl/`, `openssl-1.1.1f/`, or `lib-jpeg-turbo/`.

### Naming And Structure

- [ ] Symbols added under `microstack/` use the `ILib` prefix.
- [ ] Public symbols added under `meshcore/` use `MeshAgent_`, `MeshAgentHost`, or `MeshCommand_`.
- [ ] Enums use `typedef enum TagName { ... } TagName;` with matching tag and typedef names.
- [ ] Any `#pragma pack(push,1)` added has a matching `#pragma pack(pop)` in the same file.

### Portability

- [ ] Any new inclusion of a Windows-only header (`winsock2.h`, `ws2tcpip.h`, `Windows.h`, `WinBase.h`, `iphlpapi.h`) is wrapped in `#ifdef WIN32`.
- [ ] The change was considered against all platforms it can run on (Windows, Linux, macOS/POSIX), not just the one it was developed on — check the relevant platform directory under `meshcore/KVM/` or `meshcore/MacOS/` if the change touches platform-specific code.

### JavaScript Modules

- [ ] New or modified files in `modules/` use `require()`/`module.exports` only — no ES6 `import`/`export`.
- [ ] `require()` calls are inline at point of use inside functions, not hoisted to module top-level.
- [ ] Brace style is Allman (opening brace on its own line).

### General Quality

- [ ] The change is scoped to one logical concern, matching its branch name and commit message.
- [ ] The pull request description, improvements list, and task link in `.github/PULL_REQUEST_TEMPLATE.md` are filled in.
- [ ] No unrelated reformatting or refactoring is bundled with a functional fix.
- [ ] If the change affects security-relevant code (signature checks in `meshcore/signcheck.c`, certificate/crypto handling in `meshcore/wincrypto.cpp`, `meshcore/wincrypto-dualmode.cpp`, `microstack/ILibCrypto.c`, or TLS checking), the reasoning behind the change is spelled out in the pull request description so reviewers can evaluate the security implication, not just the diff.

## Getting Help

If you are unsure where a change belongs, how a layer is expected to behave, or want feedback before opening a pull request, ask in the OpenMSP Slack community (https://www.openmsp.ai/) rather than opening a GitHub Discussion or Issue — this repository does not use either.
