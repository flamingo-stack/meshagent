# Plist Utilities

## Purpose

The Plist Utilities component reads macOS LaunchDaemon property-list files and extracts the fields MeshAgent needs to recognize and inspect a service installation. It uses CoreFoundation property-list APIs rather than shell commands, avoiding shell interpretation while parsing untrusted or externally supplied paths.

## Core Data Contract

`MeshPlistInfo` contains:

- `plistPath`: the inspected plist path, up to 1023 characters plus a terminator.
- `label`: the plist `Label` value, up to 255 characters plus a terminator.
- `programPath`: the first `ProgramArguments` value containing the substring `meshagent`.
- `hasDisableUpdate`: whether an exact `--disableUpdate=1` argument occurs.
- `modTime`: the plist modification time obtained from filesystem metadata.

The related `stat` component supplies the native file-status record used to obtain `st_mtime`; it is an implementation dependency rather than a separate public parser operation.

## Parsing Pipeline

```mermaid
flowchart LR
    Path["LaunchDaemon plist path"] --> Url["Create CoreFoundation file URL"]
    Url --> Stream["Open read stream"]
    Stream --> PropertyList["Parse immutable property list"]
    PropertyList --> Dictionary{{"Dictionary?"}}
    Dictionary -->|"No"| Failure["Return parse failure"]
    Dictionary -->|"Yes"| Fields["Read Label and ProgramArguments"]
    Fields --> MeshPath["Find MeshAgent argument"]
    Fields --> Update["Find disableUpdate argument"]
    MeshPath --> Metadata["Read modification time"]
    Update --> Metadata
    Metadata --> Result["Fill MeshPlistInfo"]
```

## Public Operations

### `mesh_parse_launchdaemon_plist`

This operation validates its path and output pointer, clears the output record, copies the path, loads the plist, extracts the label, scans `ProgramArguments`, and obtains the modification time. It returns `1` only if a MeshAgent-containing argument is found. Missing or malformed property lists, wrong CoreFoundation types, and paths without a MeshAgent argument produce `0`.

The `--disableUpdate=1` check is exact. Other update-related arguments are not treated as equivalent by this interface.

### `mesh_plist_get_label`

This helper loads the plist, reads the `Label` key when it is a string, converts it to a newly allocated UTF-8 C string, and returns it. The caller owns the returned allocation and must release it with `free()`.

### `mesh_plist_get_program_path`

This helper reads the first element of `ProgramArguments`, converts it to a newly allocated C string, and returns it. It does not apply the broader MeshAgent substring search used by `mesh_parse_launchdaemon_plist()`.

### `mesh_plist_has_argument`

This helper compares each string in `ProgramArguments` with the supplied argument using CoreFoundation string comparison. It returns `1` for an exact match and `0` for a missing argument or any loading/type failure.

## Resource and Error Handling

The internal loader creates a URL and read stream, parses an immutable property list, verifies that the root object is a dictionary, and releases CoreFoundation objects during cleanup. String conversion allocates enough UTF-8 storage for the source string and frees that storage if conversion fails.

Because the public records use bounded arrays, long values are truncated by the copy operations. Consumers should rely on the returned status and validate the resulting strings before using them for service operations.
