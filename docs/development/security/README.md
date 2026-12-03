
# Security

MeshAgent is a native, cross-platform endpoint agent (C, with embedded Duktape/JavaScript "Microscript" modules) that runs with elevated system privileges on Windows, Linux, and macOS. It authenticates to a Mesh server or OpenFrame control plane, receives and executes remotely delivered JavaScript, performs cryptographic identity operations, and — on supported platforms — exposes a KVM (remote desktop) channel. Because the agent runs as a system service with broad local permissions and accepts remotely delivered code, security is a first-class architectural concern rather than an add-on.

This document explains how authentication, encryption, input handling, and secret management are implemented across the codebase, the classes of vulnerability the design guards against, and what reviewers and contributors should check before merging changes that touch these areas.

> This repository has no fresh dependency/consumer graph recorded (`get_repo_ecosystem` coverage is `partial`, with one repository not indexed). Statements below are scoped to what is verifiable from the committed source and the reference architecture docs, not to downstream consumers.

## Table Of Contents

- [Authentication And Authorization Patterns](#authentication-and-authorization-patterns)
- [Data Encryption And Secure Storage](#data-encryption-and-secure-storage)
- [Input Validation And Sanitization](#input-validation-and-sanitization)
- [Common Security Vulnerabilities And Mitigations](#common-security-vulnerabilities-and-mitigations)
- [Security Testing And Code Review Guidelines](#security-testing-and-code-review-guidelines)
- [Environment Variables And Secrets Management](#environment-variables-and-secrets-management)

## Authentication And Authorization Patterns

### Control-Channel Authentication

The agent's primary trust boundary is the authenticated WebSocket control channel between the agent host (`meshcore/agentcore.c`) and the Mesh server / OpenFrame control plane. Per the architecture overview, the agent host validates, persists, and schedules every incoming command before dispatching it into the Microscript runtime — commands are never executed directly off the wire.

```mermaid
sequenceDiagram
    participant Server as Mesh Server
    participant Agent as MeshAgent Host
    participant Script as Microscript Runtime
    Server->>Agent: Authenticated command or MeshCore update
    Agent->>Agent: Validate, persist, and schedule command
    Agent->>Script: Dispatch JSON or binary operation
    Script-->>Agent: Script result or control request
    Agent-->>Server: Response, telemetry, or updated state
```

The `connect` command-line mode in `meshconsole/main.c` enables a *temporary* authentication capability flag before the host is created; all other modes start with a zero capability mask. This is a deliberate least-privilege default: the executable does not grant itself the authenticated-connect capability unless explicitly invoked that way.

### Certificate-Based Identity

Rather than static shared secrets, MeshAgent establishes identity through self-signed certificates bound to a persistent private key:

- On Windows, `meshcore/wincrypto.cpp` (CNG, 64-bit) and `meshcore/wincrypto-dualmode.cpp` (CNG or legacy CAPI depending on architecture) each implement `wincrypto_open`, which locates or creates an RSA identity (preferring 3072-bit keys, falling back to 2048-bit) and a self-signed SHA-384 root certificate valid from one year in the past to thirty years in the future.
- The certificate is marked as a Certificate Authority with key-usage restricted to certificate/CRL signing; derived, shorter-lived certificates created via `wincrypto_mkCert` carry narrower enhanced key usages (TLS server auth, TLS client auth, or Intel AMT console/agent/local-console roles), so a compromised derived certificate cannot be used to mint further identities.
- Non-Windows and TLS-enabled builds use the shared `microstack/ILibCrypto.c` / `microstack/ILibCrypto.h` layer (`util_mkCertEx`, `util_sign`, `util_verify`, `util_encrypt`, `util_decrypt`) built on OpenSSL's `X509`/`EVP_PKEY` types, documented in [`../../reference/architecture/microstack-crypto/microstack-crypto.md`](../../reference/architecture/microstack-crypto/microstack-crypto.md).

```mermaid
flowchart TD
    Open["wincrypto_open / util_mkCertEx"] --> Provider["Select CNG / CAPI / OpenSSL Backend"]
    Provider --> Store["Open Certificate Store"]
    Store --> Find["Find Certificate By Subject"]
    Find --> Valid{"Private Key Usable?"}
    Valid -->|"Yes"| Ready["Reuse Existing Identity"]
    Valid -->|"No"| Generate["Generate RSA Key Pair"]
    Generate --> SelfSign["Create Self-Signed Root Certificate"]
    SelfSign --> Ready
    Ready --> Operate["Sign / Verify / Encrypt / Decrypt"]
```

See [`../../reference/architecture/meshcore-wincrypto/meshcore-wincrypto.md`](../../reference/architecture/meshcore-wincrypto/meshcore-wincrypto.md) for the full comparison of the context-based CNG implementation versus the dual-mode CNG/CAPI implementation, and their respective component docs at [`../../reference/architecture/meshcore-wincrypto/meshcore-wincrypto/wincrypto_context/wincrypto_context.md`](../../reference/architecture/meshcore-wincrypto/meshcore-wincrypto/wincrypto_context/wincrypto_context.md) and [`../../reference/architecture/meshcore-wincrypto/meshcore-wincrypto/wincrypto_dualmode/wincrypto_dualmode.md`](../../reference/architecture/meshcore-wincrypto/meshcore-wincrypto/wincrypto_dualmode/wincrypto_dualmode.md).

### Executable And Peer Authentication

Two additional mechanisms authenticate *process identity* rather than network identity:

- `meshcore/signcheck.c` validates executable authenticity, integrity, architecture, and version compatibility before treating a binary as a trusted self-update artifact (see [`../../reference/architecture/meshcore-signcheck/meshcore-signcheck.md`](../../reference/architecture/meshcore-signcheck/meshcore-signcheck.md)).
- On macOS, `meshcore/KVM/MacOS/mac_kvm_auth.c` (`verify_peer_codesign`) verifies that a process connecting to the local KVM Unix-domain socket carries the **same code-signing identity** as the running agent, by comparing `SecCodeCopySigningInformation` code-directory hashes (`kSecCodeInfoUnique`) for the agent's own process and the peer's PID. A mismatch, an unsigned peer, or a failed `SecCodeCheckValidity` check all cause the connection to be rejected. This closes off local privilege-escalation paths where an unrelated process tries to attach to the KVM socket and inject input or read screen data.

### macOS Privacy And Installation Authorization

Because macOS gates screen recording, accessibility, and full-disk access behind user consent (TCC), the agent routes any action that could trigger a permission prompt through explicit, user-initiated entry points rather than attempting silent escalation:

- `meshconsole/main.c` only shows the Installation Assistant or TCC permissions window when the process was launched from Finder **and** the Command or Shift modifier key was held — a normal double-click exits without presenting UI, and install/upgrade/uninstall command-line flags bypass the Finder-launch heuristic entirely so headless automation is not blocked by a UI check that would never resolve.
- `meshcore/MacOS/Install_UI/mac_authorized_install.h` documents `execute_meshagent_install` / `execute_meshagent_upgrade`, which use macOS Authorization Services to show the native OS authentication dialog before running privileged install/upgrade commands — the agent never bundles or prompts for a password itself.
- `meshcore/MacOS/TCC_UI/mac_permissions_window.h` exposes both a blocking `show_tcc_permissions_window` and a non-blocking `show_tcc_permissions_window_async`, the latter spawned as a child process via `ILibProcessPipe_Manager_SpawnProcessEx3` so the privacy-prompting UI runs with the correct user context rather than as root.

> **Note:** Treat `-tccCheck`, `-kvm1`, and the Finder-launch modifier-key paths in `meshconsole/main.c` as security-relevant control flow. Reordering the "forbidden flag" check ahead of the `LAUNCHED_FROM_FINDER` check is intentional — it prevents install/upgrade/uninstall automation from being interrupted by a permission prompt.

## Data Encryption And Secure Storage

### Transport Encryption

Network-facing components depend on the embedded OpenSSL distribution (`openssl-1.1.1f/include/openssl`, `openssl/include/openssl`) for TLS. The `microstack/ILibCrypto.h` adapter layer selects between three backends at compile time:

| Build Configuration | Hash/Crypto Backend |
| --- | --- |
| TLS enabled (default) | OpenSSL (`EVP_MD_CTX`, `X509`, `EVP_PKEY`) |
| `MICROSTACK_NOTLS` + Windows | Windows BCrypt (`BCRYPT_CTX`) |
| `MICROSTACK_NOTLS` + non-Windows | Bundled `microstack/nossl/` digest implementations (MD5, SHA-1, SHA-224/256, SHA-384/512) |

The OpenFrame-specific TLS certificate-checking module (documented in [`../../reference/architecture/meshcore-openframe/tls_certificate_checking.md`](../../reference/architecture/meshcore-openframe/tls_certificate_checking.md) and [`../../reference/architecture/meshcore-openframe/tls_certificate_checking/tls_certificate_checking.md`](../../reference/architecture/meshcore-openframe/tls_certificate_checking/tls_certificate_checking.md)) evaluates platform-native certificate trust and caches certificate verdicts for the control-channel connection, implemented in `meshcore/openframe_tls_check.c`.

### Stream-Level Encryption (AES-256-CTR)

`microscript/ILibDuktape_EncryptionStream.c` exposes a JavaScript-facing `EncryptionStream` module that wraps AES-256 in CTR mode using OpenSSL's `EVP_CIPHER_CTX`, documented in [`../../reference/architecture/microscript-encryptionstream/microscript-encryptionstream.md`](../../reference/architecture/microscript-encryptionstream/microscript-encryptionstream.md). Scripts create a stream pair:

```javascript
const EncryptionStream = require('EncryptionStream');
const streamPair = EncryptionStream.Create({ key, iv });
```

Key implications for anyone extending this module:

- **AES-CTR provides confidentiality only, not integrity.** `EVP_DecryptFinal` failure triggers an `error` event with the message `Decrypt Error`, but this is not a substitute for an authenticated-encryption mode — a caller that needs tamper detection must add its own MAC or switch ciphers.
- **Key/IV reuse across independent messages is unsafe** in CTR mode because it can reveal relationships between plaintexts. The module does not enforce uniqueness; this is the caller's responsibility.
- Key and IV sizes are **not validated** by this module before being passed to OpenSSL — callers must supply correctly sized material.
- `GenerateRandom(numBytes)` returns cryptographically suitable random bytes via the platform `util_random` helper, suitable as a building block for key/IV generation, but the module does not label or separate key material from nonce material.

```mermaid
flowchart LR
    PlainInput["Plaintext Input"] --> DecryptedStream["decryptedStream.write"]
    DecryptedStream --> EncryptUpdate["EVP_EncryptUpdate (AES-256-CTR)"]
    EncryptUpdate --> CipherOutput["Ciphertext Output"]
    CipherInput["Ciphertext Input"] --> EncryptedStream["encryptedStream.write"]
    EncryptedStream --> DecryptUpdate["EVP_DecryptUpdate (AES-256-CTR)"]
    DecryptUpdate --> PlainOutput["Plaintext Output"]
```

### PKCS#7 Signing And Decryption

Both Windows crypto backends (`wincrypto.cpp`, `wincrypto-dualmode.cpp`) implement `wincrypto_sign` (CMS/PKCS#7 signed message, SHA-384 with RSA) and `wincrypto_decrypt` (streaming PKCS#7 decode via `CryptMsgOpenToDecode` / `CryptMsgControl`). The decrypt path accumulates plaintext into a bounded `wincrypto_stream` buffer that **rejects writes exceeding its allocated capacity**, which prevents a malformed or oversized PKCS#7 payload from overflowing the output buffer.

### Secure Storage

- `microstack/ILibSimpleDataStore.c` / `.h` provides the file-backed key/value store used for persistent agent configuration (referenced throughout `meshcore/agentcore.c` and used by `meshreset/main.c` to remove the `CoreModule` entry during a reset). Treat values stored here — node identifiers, configuration state — as sensitive local data protected only by filesystem permissions, not by the datastore itself.
- Windows identity and provider metadata is persisted under the registry path `Software\Open Source\MeshAgent2`: service builds use `HKEY_LOCAL_MACHINE`, console builds use `HKEY_CURRENT_USER`. This distinction matters for review — a service-mode code path that accidentally reads/writes `HKEY_CURRENT_USER` will silently diverge from the running service's actual identity.
- Private key material is never returned through the public wincrypto API; only certificate bytes, signatures, decrypted content, or password-protected PFX blobs cross the API boundary. `wincrypto_getcert` returns a pointer valid only while the context remains open — holding it past `wincrypto_close` is a use-after-free.

> Debug-only key export (`util_exportkeys` under `_SSL_KEYS_EXPORTABLE`, and `util_savekeys` under `_DEBUG` in `microstack/ILibCrypto.h`) must never be enabled in a production build; saved or exported TLS key material can fully compromise encrypted sessions.

## Input Validation And Sanitization

MeshAgent's most sensitive input-validation surface is **remotely delivered JavaScript and commands**, not web form input, so "sanitization" here primarily means bounding buffers, validating lengths, and constraining what a script or network peer can do.

### Buffer And Length Discipline

- `meshcore/wincrypto.cpp`'s `wincrypto_open` explicitly rejects a root-subject string longer than 64 characters before doing any further processing — X.509 distinguished names are bounded at the API edge rather than relying on downstream encoders to fail safely.
- The PKCS#7 decrypt streaming callback (`wincrypto_stream`) rejects any chunk that would exceed the caller-allocated output capacity, preventing uncontrolled growth from attacker-supplied ciphertext size.
- `microscript/ILibDuktape_EncryptionStream.c` processes stream data in fixed 4,096-byte chunks against local `out[5000]` stack buffers sized comfortably above the chunk size plus cipher block overhead — a pattern worth preserving if this code is touched: any change to the chunk size must be checked against the buffer size it writes into.

### Validated Output Paths

`meshconsole/main.c`'s `-nodeid-base64` mode is a good example of defensive output encoding: rather than printing an arbitrary computed string, it explicitly validates the result against `/^[A-Za-z0-9@$=]+$/` before printing, specifically to "ensure no debug logs leak through" a channel that is documented as machine-readable. Any new machine-readable CLI output mode should follow this same pattern — validate the final output shape, don't just trust the generating code path.

### Command Dispatch Surface

The first command-line argument in `meshconsole/main.c` is treated as untrusted-ish dispatch input and is matched against an explicit table of known values (`-export`, `-import`, `-exec`, `-b64exec`, `-nodeid`, `-daemon`, `connect`, etc.) documented in [`../../reference/architecture/meshconsole-main/meshconsole-main.md`](../../reference/architecture/meshconsole-main/meshconsole-main.md). `-exec` and `-b64exec` are intentionally powerful (they run arbitrary caller-supplied JavaScript) and are local-invocation-only modes, not something reachable from the network control channel — do not conflate the command-line debug/utility surface with the remote-command surface when reasoning about trust boundaries.

### Platform-Specific String Handling

The service-identifier parser in `meshconsole/main.c` (`parse_service_id` / `discover_service_id_from_plist`) treats `.plist` contents under `/Library/LaunchAgents` as untrusted external strings: paths are copied into fixed-size stack buffers with `strncpy` and explicit NUL-termination, and falls back to the default identifier `meshagent` when nothing can be parsed, rather than propagating a malformed identifier into the running service's behavior.

## Common Security Vulnerabilities And Mitigations

| Vulnerability Class | Where It Applies | Mitigation In This Codebase |
| --- | --- | --- |
| Local socket spoofing / impersonation | macOS KVM Unix-domain socket | `verify_peer_codesign` in `meshcore/KVM/MacOS/mac_kvm_auth.c` compares code-directory hashes of the connecting PID against the agent's own signature before accepting a KVM session |
| PID reuse attacks | Peer verification by PID | Acknowledged directly in `mac_kvm_auth.h`/`.c`: an `#if 0`-gated `verify_peer_codesign_audit` sketches an audit-token-based alternative that avoids PID reuse; current code still verifies signature validity (`SecCodeCheckValidity`) in addition to the PID lookup |
| Buffer overflow from oversized/attacker-controlled input | PKCS#7 decrypt, X.509 subject names | Bounded output accumulators (`wincrypto_stream`) and explicit length checks (64-character subject limit) reject oversized input rather than growing unboundedly |
| Weak or reused cryptographic material | AES-256-CTR stream encryption | Documented operational constraints against key/IV reuse; `GenerateRandom` provided for callers that need fresh material, though the module does not enforce correct usage |
| Privilege escalation via unprompted permission grants | macOS TCC (Accessibility, Full Disk Access, Screen Recording) | Explicit, user-gated entry points only (Finder modifier keys, Authorization Services dialogs) rather than silent or background elevation |
| Unauthenticated or tampered self-update | Executable replacement / update flow | `meshcore/signcheck.c` validates signature, integrity, architecture, and version compatibility before treating an update artifact as trusted (see [`../../reference/architecture/meshcore-signcheck/meshcore-signcheck.md`](../../reference/architecture/meshcore-signcheck/meshcore-signcheck.md)) |
| Debug information disclosure | `-nodeid-base64` and similar machine-readable CLI output | Output is validated against a strict character-class regex before being printed, specifically to block log leakage |
| Use of weak legacy digests (MD5, SHA-1) | `microstack/ILibCrypto.h` exposes `util_md5`, `util_sha1` alongside SHA-256/384 | These are retained for compatibility/non-security hashing (for example CRC-like dedup) only; new security-sensitive signing or fingerprinting work should use SHA-256 or SHA-384, matching the SHA-384 choice already used for certificate signing throughout `wincrypto.cpp` and `wincrypto-dualmode.cpp` |
| Leftover session/socket artifacts enabling spoofed sessions | macOS KVM startup | `meshconsole/main.c` removes stale socket and session files under `/var/run/meshagent` before normal linked-KVM startup, so a stale artifact cannot be raced into use before the real socket is bound |

### Memory And Lifecycle Safety

Both wincrypto implementations are explicit about native-resource ownership: `wincrypto_close` must release the certificate context, provider handle, and certificate store in that order, and the dual-mode implementation's 64-bit (CNG) and 32-bit (CAPI) paths maintain **separate handle types and cleanup paths** — a change to provider acquisition in one architecture branch must be mirrored in the signing, decryption, and close logic for that same branch, per the maintenance notes in [`../../reference/architecture/meshcore-wincrypto/meshcore-wincrypto/wincrypto_dualmode/wincrypto_dualmode.md`](../../reference/architecture/meshcore-wincrypto/meshcore-wincrypto/wincrypto_dualmode/wincrypto_dualmode.md).

For the JPEG codec used by the KVM capture pipeline ([`../../reference/architecture/lib-jpeg-turbo-core/lib-jpeg-turbo-core.md`](../../reference/architecture/lib-jpeg-turbo-core/lib-jpeg-turbo-core.md)), the memory manager's virtual-array and backing-store abstraction is the boundary that keeps a maliciously large or malformed image from exhausting resident memory — any change to `jpeg_mem_available` or backing-store handling should be treated as security-relevant, not purely a performance concern.

## Security Testing And Code Review Guidelines

This repository has no `get_code_rules` entries currently active for C/C++ and no dedicated test harness files were found in the material surfaced for this document. In their absence, apply the following checklist drawn directly from the invariants documented alongside the source:

**For any change touching `meshcore/wincrypto.cpp`, `meshcore/wincrypto-dualmode.cpp`, or `microstack/ILibCrypto.c`:**
- Confirm both the 64-bit (CNG) and 32-bit (CAPI) code paths were updated together if either acquisition, signing, decryption, or close logic changed.
- Confirm certificate validity windows, key-usage flags, and basic-constraints extensions are not weakened without a documented reason.
- Confirm no private key material, PFX blob, or decrypted plaintext is logged, printed, or left in a buffer that outlives its owning context.

**For any change touching `microscript/ILibDuktape_EncryptionStream.c`:**
- Confirm encryption and decryption `EVP_CIPHER_CTX` objects remain independent so each direction tracks its own stream position.
- Confirm the finalizer (`ILibDuktape_EncryptionStream_Finalizer`) still frees both cipher contexts.
- Confirm backpressure propagation through the peer resume callbacks is preserved — breaking it can cause unbounded buffering of ciphertext or plaintext.

**For any change touching `meshcore/KVM/MacOS/mac_kvm_auth.c` or the TCC/Installation Assistant UI paths:**
- Confirm `verify_peer_codesign` is still called before a KVM session is allowed to proceed, and that both `SecCodeCheckValidity` and the code-directory-hash comparison are present (checking only one is a bypassable check).
- Confirm the Finder-launch modifier-key check still runs before any command processing that could trigger a TCC prompt, and that the `has_forbidden_flag` bypass list stays in sync with the actual set of non-interactive install/upgrade/uninstall flags.

**For any change touching `meshcore/signcheck.c`:**
- Confirm signature, integrity, architecture, and version checks are evaluated before an update artifact is treated as trusted — see [`../../reference/architecture/meshcore-signcheck/meshcore-signcheck.md`](../../reference/architecture/meshcore-signcheck/meshcore-signcheck.md) for the expected contract.

**General review habits:**
- Treat any buffer written from network- or script-controlled length fields as requiring an explicit bound check at the point of use, following the pattern in `wincrypto_stream` and the 64-character subject-length check.
- Prefer SHA-256/SHA-384 for any new security-sensitive hashing; MD5/SHA-1 in `microstack/ILibCrypto.h` exist for compatibility, not as a precedent for new use.
- When adding a new CLI mode intended for machine consumption (in the style of `-nodeid-base64`), validate the final output against an explicit character class before printing.

Because this repository exposes no package manifest (`pom.xml`/`package.json`) and `get_repo_ecosystem` reports no recorded downstream consumers under partial coverage, do not assume a change here is isolated — an absent consumer entry is not evidence of no consumer, only evidence that this repository's graph snapshot does not currently see one.

## Environment Variables And Secrets Management

MeshAgent does not use a `.env`-style configuration model; secrets and identity material are handled through two mechanisms instead:

**1. Platform certificate/key stores, not environment variables.** Private keys are created and held by the Windows CNG/CAPI provider or by OpenSSL-backed certificate objects, and are never exposed as plaintext environment values. The only persisted *non-key* metadata is the selected provider name, written under the registry value `KeyStore` at `Software\Open Source\MeshAgent2`.

**2. A small number of recognized environment variables control platform launch behavior, not credentials:**

| Variable | Where Read | Purpose |
| --- | --- | --- |
| `LAUNCHED_FROM_FINDER` | `meshconsole/main.c` | Signals that the process was started by double-clicking the bundle in Finder, so the modifier-key-gated Installation Assistant / TCC flow can run |

No other environment-variable-driven secret configuration was found in the inlined material. When introducing new configuration:

- Prefer the existing persistent-store mechanisms (`microstack/ILibSimpleDataStore.c`, the platform certificate store, or the Windows registry path already used by wincrypto) over new environment variables for anything secret.
- If a new environment variable must gate security-relevant behavior (as `LAUNCHED_FROM_FINDER` does), document it next to the variable's read site and treat its absence as the secure default, matching the existing pattern where a normal (non-Finder, non-modifier) launch exits without presenting any UI.
- Never commit example credentials, tokens, or passwords into source, fixtures, or this documentation. Where a real default would normally be shown, refer the reader to their own environment configuration instead.

For the broader module layout referenced throughout this document, see [`../../reference/architecture/README.md`](../../reference/architecture/README.md) and the dependency-graph summary in [`../../reference/architecture/ecosystem.md`](../../reference/architecture/ecosystem.md). For local build and run instructions, see [`../setup/environment.md`](../setup/environment.md) and [`../setup/local-development.md`](../setup/local-development.md); for the overall architecture of the agent, see [`../architecture/README.md`](../architecture/README.md); and for the project's test organization, see [`../testing/README.md`](../testing/README.md).
