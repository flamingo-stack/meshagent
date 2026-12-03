# Meshcore Macos

## Purpose

The Meshcore Macos module contains the macOS-specific installation, service-inspection, and privacy-permission building blocks used by MeshAgent. It is a native C interface layer: callers receive fixed-size records and status enums, while implementation code uses macOS CoreFoundation, filesystem metadata, Accessibility, and ScreenCapture APIs.

The module does not define the remote-control transport or the general agent protocol. Instead, it supplies platform facts and user choices that higher-level MeshAgent code can use when installing, upgrading, validating, or operating a macOS agent.

## Architecture Overview

```mermaid
flowchart LR
    Caller["MeshAgent macOS caller"] --> Install["Installation Assistant"]
    Caller --> Plist["LaunchDaemon plist utilities"]
    Caller --> Tcc["TCC permission detection"]
    Install --> Result["InstallResult"]
    Plist --> Info["MeshPlistInfo"]
    Tcc --> Permissions["TCC_AllPermissions"]
    Plist --> CoreFoundation["CoreFoundation plist parser"]
    Plist --> Filesystem["Filesystem metadata"]
    Tcc --> AppleSecurity["macOS privacy APIs"]
```

## Module Components

| Component | Responsibility | Detailed documentation |
| --- | --- | --- |
| `InstallResult` | Carries the installation mode, selected paths, update setting, and cancellation state returned by the modal installation assistant. | [Installation Assistant](meshcore-macos/installation_assistant/installation_assistant.md) |
| `MeshPlistInfo` | Represents parsed LaunchDaemon metadata, including the label, MeshAgent program path, update flag, and plist modification time. | [Plist Utilities](meshcore-macos/plist_utilities/plist_utilities.md) |
| `stat` | Supplies the file modification metadata used to populate `MeshPlistInfo.modTime`. | [Plist Utilities](meshcore-macos/plist_utilities/plist_utilities.md) |
| `TCC_AllPermissions` | Aggregates Full Disk Access, Accessibility, and Screen Recording status values. | [TCC Detection](meshcore-macos/tcc_detection/tcc_detection.md) |

## Detailed Component Guides

- [Installation Assistant](meshcore-macos/installation_assistant/installation_assistant.md) covers user-driven upgrade and new-installation choices.
- [Plist Utilities](meshcore-macos/plist_utilities/plist_utilities.md) covers secure LaunchDaemon parsing and service metadata extraction.
- [TCC Detection](meshcore-macos/tcc_detection/tcc_detection.md) covers macOS privacy-permission status checks.

## Operational Flow

A typical macOS setup or health-check flow combines the three component groups. The installer first collects user intent and paths. Service inspection then parses candidate LaunchDaemon files without invoking a shell. Finally, privacy checks report whether the process has the permissions needed for protected operations such as filesystem access, input control, or screen capture.

```mermaid
flowchart TD
    Start["Start macOS setup or health check"] --> Assistant["Collect installation choice and paths"]
    Assistant --> Decision{{"Cancelled?"}}
    Decision -->|"Yes"| Stop["Stop without installation"]
    Decision -->|"No"| Inspect["Inspect LaunchDaemon plist"]
    Inspect --> Parse["Extract label, program path, and update flag"]
    Parse --> Permissions["Check required TCC permissions"]
    Permissions --> Report["Return platform status to caller"]
```

## Data Contracts

### InstallResult

`InstallResult` is a value record returned by `show_install_assistant_window()`:

- `mode` distinguishes an upgrade from a new installation.
- `installPath` stores the selected installation directory for a new installation.
- `mshFilePath` stores the selected `.msh` file for a new installation.
- `enableDisableUpdate` records whether automatic updates are enabled or disabled.
- `cancelled` distinguishes an explicit cancellation from an Install or Upgrade action.

The path buffers are fixed at 1024 bytes. Callers should treat the cancellation flag as authoritative before consuming path values.

### MeshPlistInfo

`MeshPlistInfo` is filled by `mesh_parse_launchdaemon_plist()`. It preserves the inspected plist path, copies the `Label`, identifies a MeshAgent-containing argument as the program path, records whether `--disableUpdate=1` is present, and records the plist modification time when `stat()` succeeds.

The parser returns success only when it finds a MeshAgent-related argument. A syntactically valid plist that does not identify MeshAgent is therefore not considered a MeshAgent service description.

### TCC_AllPermissions

`TCC_AllPermissions` groups three `TCC_PermissionStatus` values:

- `fda` for Full Disk Access.
- `accessibility` for Accessibility.
- `screen_recording` for Screen & System Audio Recording.

Each field can report a user grant, an MDM grant, denial, an undetermined state, or an error according to the enum contract. The current header documents the individual checks as user-grant or denied checks; callers should preserve the full enum values when aggregating or displaying status.

## Safety and Resource Handling

The plist implementation uses CoreFoundation objects and validates the expected dictionary, array, and string types before reading values. It closes and releases streams, URLs, property lists, dictionaries, and temporary strings along its normal cleanup paths. The public string-extraction helpers return heap-allocated strings, so their callers own and must free those results.

The plist parser copies external strings into bounded fields and initializes the output record before filling it. Callers should still pass valid, writable output storage and should handle a zero return value as a failed or non-MeshAgent parse.

TCC checks are observational. They report the calling process's current authorization state; they do not request permission or modify macOS privacy databases. Installation and permission remediation therefore remain responsibilities of the caller or the operating environment.

## Platform Dependencies

The module is specific to macOS because it depends on CoreFoundation plist APIs, the macOS filesystem and process environment, Accessibility authorization, and ScreenCapture authorization. The KVM implementations for Linux, macOS, and Windows are separate platform areas and are not part of this module's documented component set.

## Maintenance Notes

When extending this module, preserve the C-compatible public interfaces and fixed-size record semantics unless all callers can be migrated together. New plist fields should be type-checked before conversion, and new permission checks should be represented explicitly in the status contract. Changes that affect installation paths, LaunchDaemon identification, or privacy requirements should be reviewed together because they change the setup and health-check flow described above.
