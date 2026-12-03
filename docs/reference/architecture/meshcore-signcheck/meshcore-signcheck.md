# Meshcore Signcheck

## Overview

The Meshcore Signcheck module validates that a Mesh Agent executable is authentic, compatible with the running agent, and suitable for the requested update operation. Its implementation is concentrated in `meshcore/signcheck.c` and is represented in the module index by the `meshagent.meshcore.signcheck::util_cert` component.

The module performs platform-specific verification:

- On supported Windows builds, it delegates Authenticode verification to Windows Trust APIs, then checks the certificate hash, executable architecture identifier, and embedded file version.
- On non-Windows builds, and on Windows builds that use the portable path, it reads Mesh Agent's appended signature block, verifies the signed metadata and executable digest, checks the signing certificate, and compares the embedded architecture and version values.

A verification result is deliberately narrow: `1` means the file passes every applicable check, and `0` means it must not be accepted.

Source implementation: [Meshcore Signcheck source](https://github.com/flamingo-stack/meshagent/blob/main/meshcore/signcheck.c).

## Responsibilities

### Authenticity

The module confirms that the executable was signed by one of the certificate identities in the compiled-in trust set, represented by `TrustedCertificates` and `TrustedCertificatesCount`.

### Integrity

The portable verification path hashes the executable bytes that precede the appended signature block and compares that digest with the digest stored in the signed metadata.

### Compatibility

The module extracts two compatibility values from the signature or Windows version resource:

- `agentid`: identifies the expected executable architecture or agent variant.
- `ver`: identifies the executable version.

The architecture value must match the current build's expected identifier. The version must equal `MESH_AGENT_VERSION` for an ordinary verification, or be at least that version when `upgrade` is nonzero.

### Resource Cleanup

Both paths release verification state, cryptographic contexts, allocated buffers, certificate objects, and open files before returning. The Windows path explicitly closes the WinTrust state created for verification.

## Architecture Overview

```mermaid
flowchart LR
    Caller["Update Orchestrator"] --> Verify["signcheck_verifysign()"]
    Verify --> Platform{{"Windows Trust Path?"}}
    Platform -->|"Yes"| Win["WinVerifyTrust and Certificate Inspection"]
    Platform -->|"No"| Portable["Portable Signature Block Verification"]
    Win --> Trust["Trusted Certificate Hash Check"]
    Portable --> Crypto["Signature, Metadata, and File Digest Checks"]
    Crypto --> Trust
    Trust --> Compat["Architecture and Version Checks"]
    Compat --> Result["Return 1 or 0"]
```

The module is a verification boundary rather than a general certificate-management service. It consumes a file path and the requested update mode, uses platform or Mesh cryptographic facilities, and returns a decision to its caller.

## Core Component

### `util_cert`

`util_cert` is the indexed core component associated with the signcheck implementation. In the portable path, it stores the parsed signing certificate state used by the signature decoder and certificate conversion routines.

The implementation initializes its certificate fields before parsing:

- `cert.pkey` stores the parsed public-key state.
- `cert.x509` stores the parsed X.509 state.

The certificate state is passed to `util_verify`, converted back to an encoded certificate with `util_to_cer`, hashed with `util_sha384`, and released with `util_freecert`.

The component therefore participates in certificate parsing and lifecycle management, while `signcheck_verifysign` coordinates the complete executable-verification policy.

## Dependencies

The source includes the following local interfaces:

- `MeshDefines.h` supplies build and compatibility values such as `MESH_AGENTID`, `g_agentid`, and `MESH_AGENT_VERSION`.
- `signcheck.h` supplies the signcheck interface.
- `microstack/ILibParsers.h` supplies shared utility and message facilities used by the implementation.
- `microstack/ILibCrypto.h` supplies certificate and digest operations, including `util_verify`, `util_to_cer`, `util_sha384`, and `util_freecert`.

Windows builds additionally use WinTrust, version-resource, and Windows process-library APIs. The portable path uses standard file I/O and OpenSSL-compatible digest context APIs.

```mermaid
flowchart TD
    Signcheck["Meshcore Signcheck"] --> Defines["Mesh Defines"]
    Signcheck --> Header["Signcheck Interface"]
    Signcheck --> Parsers["Microstack Parsers"]
    Signcheck --> Crypto["Microstack Crypto"]
    Signcheck --> Windows["Windows Trust and Version APIs"]
    Crypto --> Certificate["util_cert State"]
    Crypto --> Digest["SHA-384 Digest Operations"]
```

The module tree also identifies other consumers of the shared `util_cert` concept, including Meshcore Agentcore, Microscript SHA256, Microscript WebRTC, and several Microstack networking modules. Those entries indicate shared certificate-related infrastructure; they do not imply that those modules call `signcheck_verifysign`.

## Verification Contract

The public operation is documented in the source as:

```c
int signcheck_verifysign(char* filename, int upgrade);
```

Its inputs are:

- `filename`: the path of the executable to inspect.
- `upgrade`: a mode selector. A nonzero value requests an executable whose version is at least the current agent version. A zero value requires an exact version match.

Its output is:

- `1`: the signature, certificate, architecture, and version checks passed.
- `0`: any required check failed, the file could not be read, or verification encountered an invalid structure.

The function does not expose a detailed failure reason. Diagnostic output is limited to the architecture mismatch message `BAD-ARCH-CHECK` in the observed implementation.

## Windows Verification Flow

The Windows branch is compiled when `WIN32` is defined and `_MINCORE` is not defined. It uses `WinVerifyTrust` with `WINTRUST_ACTION_GENERIC_VERIFY_V2` and disables user-interface prompts by setting `dwUIChoice` to `WTD_UI_NONE`.

The flow is:

1. Convert the supplied multibyte path to a wide-character path.
2. Configure a `WINTRUST_FILE_INFO` and `WINTRUST_DATA` structure for file verification.
3. Call `WinVerifyTrust` with hash-only provider behavior.
4. Obtain provider state, the first signer, and the first certificate in the signer chain.
5. Hash the encoded certificate and compare it with the trusted certificate entries.
6. Close the WinTrust provider state.
7. Read the executable version resource.
8. Construct the version number from the Windows fixed-file version fields.
9. Derive the agent identifier, including the 64-bit adjustment guarded by `_WIN64`.
10. Compare the identifier with `MESH_AGENTID`.
11. Compare the version using exact-match or upgrade semantics.

```mermaid
sequenceDiagram
    participant Caller as "Caller"
    participant Check as "Signcheck"
    participant Trust as "WinVerifyTrust"
    participant Cert as "Certificate Provider"
    participant File as "Executable Version Resource"

    Caller->>Check: "filename, upgrade"
    Check->>Trust: "Verify signed file"
    Trust-->>Check: "Provider state"
    Check->>Cert: "Get signer certificate"
    Cert-->>Check: "Certificate encoding"
    Check->>Check: "Hash and compare trusted certificate"
    Check->>Trust: "Close verification state"
    Check->>File: "Read fixed file version"
    File-->>Check: "Version and agent identifier"
    Check-->>Caller: "1 for accepted file, 0 otherwise"
```

A failed trust call, missing signer state, missing certificate, untrusted certificate, failed version-resource lookup, architecture mismatch, or version mismatch causes rejection.

## Portable Verification Flow

The portable branch is used when the Windows Trust branch is not compiled. It expects a Mesh-specific signature block appended to the executable.

### Signature Trailer

The implementation reads the final 16 bytes of the file as four network-order integers:

- The first value is the signature block length.
- The second value must be `1`.
- The third value must be `0x11BB22DD`.
- The fourth value must be `0x21CB32ED`.

The file must be longer than the trailer and the declared signature block must fit before the trailer. Otherwise, verification jumps to cleanup and rejects the file.

### Signed Metadata

After reading the signature block, the code calls `util_verify`. It requires a returned metadata length of exactly 72 bytes. It extracts:

- The version from the metadata at integer index `16`.
- The agent identifier from the metadata at integer index `17`.
- The expected executable digest from the 48-byte region beginning at offset `48`.

The metadata is interpreted in network byte order for the version and agent identifier.

### Executable Digest

The code hashes the executable from offset zero through the byte immediately before the signature block. It uses SHA-384 and reads the file in 4096-byte chunks. The computed 48-byte digest must equal the digest stored in the signed metadata.

### Certificate Trust

The parsed certificate is converted to its encoded form with `util_to_cer`. The encoded certificate is hashed and compared against the compiled-in trusted certificate values. The file is accepted only when one trusted certificate matches, the version is nonzero, and the agent identifier is nonzero.

```mermaid
flowchart TD
    Open["Open Executable"] --> Length["Read File Length"]
    Length --> Trailer["Read 16 Byte Trailer"]
    Trailer --> TrailerCheck{{"Trailer Valid?"}}
    TrailerCheck -->|"No"| Reject["Reject"]
    TrailerCheck -->|"Yes"| Block["Read Signature Block"]
    Block --> VerifyBlock["Verify Signature Block"]
    VerifyBlock --> MetadataCheck{{"Metadata Length Is 72?"}}
    MetadataCheck -->|"No"| Reject
    MetadataCheck -->|"Yes"| Values["Extract Version and Agent Identifier"]
    Values --> AgentCheck{{"Agent Identifier Matches?"}}
    AgentCheck -->|"No"| Reject
    AgentCheck -->|"Yes"| Digest["Hash Unsigned File Bytes"]
    Digest --> DigestCheck{{"Digest Matches Metadata?"}}
    DigestCheck -->|"No"| Reject
    DigestCheck -->|"Yes"| Cert["Encode and Hash Certificate"]
    Cert --> TrustCheck{{"Certificate Trusted?"}}
    TrustCheck -->|"No"| Reject
    TrustCheck -->|"Yes"| Version["Compare Version Policy"]
    Version --> Accept["Accept"]
```

## Version Policy

The final version decision is shared conceptually by both platform paths:

```mermaid
flowchart TD
    VersionInput["Verified File Version"] --> UpgradeMode{{"Upgrade Requested?"}}
    UpgradeMode -->|"Yes"| Minimum["Version Greater Than or Equal To Current"]
    UpgradeMode -->|"No"| Exact["Version Equal To Current"]
    Minimum --> Decision["Return Verification Result"]
    Exact --> Decision
```

The source comments describe a nonzero `upgrade` value as accepting a higher version. The implementation uses `ver >= MESH_AGENT_VERSION`, so the current version itself also satisfies upgrade mode. With `upgrade == 0`, only `ver == MESH_AGENT_VERSION` succeeds.

## Trust Configuration

The trust policy is compiled into the source through `TrustedCertificates` and `TrustedCertificatesCount`. This has operational consequences:

- Trust changes require rebuilding and distributing the agent.
- Certificate rotation must preserve compatibility with the deployed verifier.
- The module does not appear to retrieve trust anchors dynamically.
- Certificate-chain trust is supplemented by an explicit certificate-identity allowlist.

The source currently declares two trusted certificate entries. The exact byte values are part of the executable's trust policy and should be handled like key material in code review and release procedures.

## Error Handling And Cleanup

The function uses a fail-closed structure. Most parsing, I/O, allocation, cryptographic, and compatibility failures transfer control to cleanup and return `0`.

The portable cleanup sequence accounts for:

- An allocated `EVP_MD_CTX`.
- The parsed `util_cert` object.
- The encoded certificate buffer.
- The signed metadata buffer.
- The digest input buffer.
- The signature block buffer.
- The open file handle.

The Windows path closes the WinTrust state after certificate inspection, including when certificate trust fails. This is important because the verification call requests provider state that must be explicitly released.

## Security And Maintenance Considerations

### Certificate Digest Size Must Stay Consistent

The source declares each entry in `TrustedCertificates` as 32 bytes, while the portable path computes a SHA-384 certificate hash and compares 48 bytes. The Windows path also declares a 32-byte local hash buffer while calling `util_sha384`. This size relationship should be reviewed carefully before changing or extending the trust policy because inconsistent digest lengths can cause incorrect comparisons or memory-safety problems.

### Metadata Parsing Assumes A Fixed Layout

The portable path reads version and agent identifier values at fixed offsets in the verified metadata. Any change to the signature format must update both the producer and this parser, with bounds validation retained before field access.

### Certificate Selection Is Explicitly Limited

The Windows branch inspects the first signer and first certificate returned from the provider chain. If future signing workflows use multiple signers or require a different chain policy, this selection behavior must be revisited.

### Revocation Checks Are Disabled In The Windows Path

The Windows configuration sets `fdwRevocationChecks` to `WTD_REVOKE_NONE`. Authenticity therefore depends on the platform signature result and the compiled-in certificate hash rather than a live revocation lookup.

### Version And Architecture Are Security-Relevant

A valid signature alone is insufficient. The architecture identifier and version checks prevent an otherwise trusted but incompatible executable from being accepted. Changes to `MESH_AGENTID`, `g_agentid`, or `MESH_AGENT_VERSION` should be tested against both verification branches.

## Testing Guidance

Tests and release validation should cover at least:

- A correctly signed executable with the current version.
- A correctly signed executable with a newer version in upgrade mode.
- A correctly signed executable with an older version.
- A correctly signed executable with the wrong architecture identifier.
- A file signed by an unknown certificate.
- A modified executable whose content digest no longer matches its metadata.
- A truncated file and malformed signature trailer.
- A malformed or incorrectly sized verified metadata block.
- A missing file and an unreadable file.
- Windows Trust state cleanup after both success and failure.
- Certificate-hash buffer sizing and comparison lengths on every supported platform.

The tests should exercise Windows and portable verification separately because the two paths use different signature formats and platform APIs.

## Operational Summary

Meshcore Signcheck is the agent's executable admission gate. It combines platform signature verification or Mesh signature parsing with certificate allowlisting, content-integrity verification, architecture validation, and version policy. Its fail-closed return value makes it suitable for update decisions, but the fixed signature format and compiled-in trust data require coordinated release management. The digest-size inconsistency visible in the current source is a high-priority maintenance item for security review.
