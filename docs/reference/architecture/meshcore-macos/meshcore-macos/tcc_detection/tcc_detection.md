# TCC Detection

## Purpose

The TCC Detection component reports whether the calling MeshAgent process has the macOS privacy permissions commonly required for administration and remote-support features. TCC is macOS Transparency, Consent, and Control; this component observes authorization state and does not grant permissions.

## Status Model

`TCC_PermissionStatus` defines these states:

- `TCC_PERMISSION_DENIED`: permission is explicitly unavailable.
- `TCC_PERMISSION_GRANTED_USER`: permission was granted by a user in System Settings.
- `TCC_PERMISSION_GRANTED_MDM`: permission was granted through device management policy.
- `TCC_PERMISSION_NOT_DETERMINED`: macOS has not determined the permission.
- `TCC_PERMISSION_ERROR`: the check could not determine a reliable state.

`TCC_AllPermissions` groups three statuses: `fda` for Full Disk Access, `accessibility` for Accessibility, and `screen_recording` for Screen & System Audio Recording.

## Checks

```mermaid
flowchart TD
    Start["Check all permissions"] --> Fda["Check Full Disk Access"]
    Start --> Accessibility["Check Accessibility"]
    Start --> Recording["Check Screen Recording"]
    Fda --> Aggregate["Build TCC_AllPermissions"]
    Accessibility --> Aggregate
    Recording --> Aggregate
    Aggregate --> Caller["Return status snapshot"]
```

### Full Disk Access

`check_fda_permission()` attempts to open the TCC database as a practical test of Full Disk Access for the calling process. A successful open is reported as `TCC_PERMISSION_GRANTED_USER`; failure is reported as denied according to the header contract.

### Accessibility

`check_accessibility_permission()` uses `AXIsProcessTrusted()` to determine whether the process is trusted for Accessibility operations. It returns a granted or denied status according to the result.

### Screen Recording

`check_screen_recording_permission()` uses `CGPreflightScreenCaptureAccess()` to check whether screen capture is authorized. It reports the current preflight result and does not initiate a permission request.

### Aggregate Check

`check_all_permissions()` invokes the three checks and returns one `TCC_AllPermissions` value. This is the preferred interface for a readiness screen or a single health-check response because it preserves the status of each capability independently.

## Operational Boundaries

Permission status is process-specific and can change outside MeshAgent when a user or MDM policy changes System Settings. Callers should re-check before starting a feature that depends on a protected capability and should distinguish denied, not-determined, and error states when presenting remediation guidance.

The component does not document a route for opening System Settings, changing TCC databases, or installing MDM profiles. Such actions remain outside this detection interface.
