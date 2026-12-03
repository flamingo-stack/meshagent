# Installation Assistant

## Purpose

The Installation Assistant exposes the macOS installation choice as a C-compatible modal UI contract. It lets a user choose between upgrading an existing MeshAgent installation and creating a new installation from a selected destination and `.msh` file.

## Core Data Contract

The public `InstallResult` structure contains:

- `mode`: an `InstallMode` value, either `INSTALL_MODE_UPGRADE` or `INSTALL_MODE_NEW`.
- `installPath`: a 1024-byte buffer for the selected installation directory.
- `mshFilePath`: a 1024-byte buffer for the selected `.msh` package or source file.
- `enableDisableUpdate`: `1` to enable the selected update behavior and `0` to disable it.
- `cancelled`: `1` when the user cancels, otherwise `0` when the user selects Install or Upgrade.

The structure is returned by value, so the caller receives a complete snapshot of the dialog result.

## Interaction Flow

```mermaid
flowchart TD
    Open["Open installation assistant"] --> Choice{{"Upgrade or new installation?"}}
    Choice -->|"Upgrade"| Existing["Select existing MeshAgent location"]
    Choice -->|"New"| NewPath["Select install folder and msh file"]
    Existing --> Updates["Choose update setting"]
    NewPath --> Updates
    Updates --> Action{{"User cancels?"}}
    Action -->|"Yes"| Cancel["Return cancelled result"]
    Action -->|"No"| Install["Return install or upgrade result"]
```

## API Behavior

`show_install_assistant_window()` displays the modal assistant and returns `InstallResult`. The caller should inspect `cancelled` before acting on either path. On a completed action, `mode` determines whether the caller should execute upgrade logic or new-install logic.

The header documents the UI behavior but does not specify persistence, file copying, service registration, or permission remediation. Those operations belong to the caller that consumes the result.

## Integration Considerations

The interface is wrapped in `extern "C"` when compiled as C++, allowing C and C++ installation code to call it without C++ name mangling. The fixed-size buffers make the result easy to pass across a native boundary, but implementations and callers should ensure selected paths are safely copied and null terminated.
