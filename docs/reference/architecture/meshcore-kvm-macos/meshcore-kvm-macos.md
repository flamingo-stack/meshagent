# Meshcore Kvm Macos

The Meshcore Kvm Macos module implements the macOS side of MeshAgent's remote keyboard, video, and mouse session. It captures the selected macOS display with CoreGraphics, divides the framebuffer into tiles, compresses changed tiles, forwards keyboard and pointer input, reports display topology, and exchanges control messages with the main agent over a Unix domain socket.

The module is implemented by the macOS KVM sources under `meshcore/KVM/MacOS/`. Its platform boundary is macOS-specific: CoreGraphics supplies display capture and geometry, IOKit supplies lock-key state, Carbon supplies keyboard definitions, and Security APIs authenticate the peer process.

## Responsibilities

Meshcore Kvm Macos has five closely related responsibilities:

- **Session lifecycle:** Creates and removes the listener socket, queue directory, and session signal file used to start and stop the LaunchAgent-managed `-kvm1` process.
- **Display management:** Enumerates online, non-mirrored displays, selects a display, tracks hot-plug changes, maps capture coordinates to global display coordinates, and encodes display metadata for the console.
- **Frame capture:** Calls `CGDisplayCreateImage`, obtains pixel data, divides it into tiles, compares tile CRCs, and sends changed compressed tiles.
- **Input translation:** Decodes protocol messages into keyboard, Unicode keyboard, mouse, wheel, pause, compression, refresh, and display-selection operations.
- **Connection security:** Obtains the connecting process PID and accepts the socket only when the peer has a valid code signature matching the current MeshAgent binary.

## Architecture Overview

The main agent owns the server socket. The KVM process is started by a macOS LaunchAgent and connects back to that socket. This is deliberately the reverse of the traditional child-process arrangement used by the Linux and Windows implementations.

```mermaid
flowchart LR
    Console["Remote Console"] -->|"KVM protocol messages"| Agent["MeshAgent Main Daemon"]
    Agent -->|"Creates listener"| Socket["Unix Domain Socket"]
    Agent -->|"Creates signal file"| Queue["LaunchAgent Queue Directory"]
    Queue -->|"QueueDirectories trigger"| Launch["macOS LaunchAgent"]
    Launch -->|"Starts -kvm1"| Kvm["Meshcore Kvm Macos"]
    Kvm -->|"Connects back"| Socket
    Kvm -->|"Code-signature verification"| Auth["mac_kvm_auth"]
    Kvm -->|"Captures display"| Graphics["CoreGraphics"]
    Kvm -->|"Sends tiles and events"| Agent
```

## Source Components

### Display State

`mac_display.h` defines the display-management data model:

- `mac_display_t` stores a display ID, its global point-space origin, and its point-space dimensions.
- `mac_display_list_t` stores up to `MAC_DISPLAY_MAX` displays. The list is ordered with the main display first and then by display ID.
- `mac_display_view_t` describes the active capture view. It keeps both point-space geometry and pixel-space capture dimensions, which is important for Retina scaling and pointer conversion.

The display API separates stable console-facing positions from CoreGraphics display IDs. `mac_display_refresh()` reports whether the topology changed. `mac_display_resolve()` applies a requested display selection, otherwise retaining the current display when possible and falling back to the main display. `mac_display_view()` obtains the current mode and capture dimensions. `mac_display_map_pointer()` converts coordinates received in capture pixels into global display coordinates.

Two encoders serialize display state into the KVM wire format:

- `mac_display_encode_list()` emits the display count, one-based display positions, and the selected display.
- `mac_display_encode_info()` emits each display's ID and signed 16-bit point-space position and size.

The implementation allocates message buffers based on the display count and queues the display-info message before the selected-display list, matching the ordering expected by the console and the Windows agent.

### Input Mapping

`mac_events.h` defines the cross-platform virtual-key values consumed by the KVM protocol. `keymap_t` associates a platform key code with a virtual-key value. The header also defines mouse button flags and the exported input actions:

- `MouseAction()` receives global coordinates, a button action, and an optional wheel delta.
- `KeyAction()` receives a virtual key and key-up or key-down state.
- `KeyActionUnicode()` receives a UTF-16 code unit and key state for Unicode input.

The key constants preserve Windows-compatible values so the console can send one protocol representation to multiple platform agents. The header name still contains Linux terminology, but the component includes Carbon and is used by the macOS implementation.

### KVM Runtime

`mac_kvm.c` owns the runtime state and protocol loop. Important state includes the active display ID, capture dimensions, tile dimensions, compression settings, pause and shutdown flags, the tile table, the current capture view, and pending display or refresh requests.

The runtime uses two threads:

1. The capture thread runs `kvm_server_mainloop()`. It refreshes display topology, services pending selection and refresh requests, captures images, extracts pixel data, and sends tiles.
2. The input thread runs `kvm_mainloopinput()`. It reads framed messages from the connected socket or standard input and dispatches them through `kvm_server_inputdata()`.

A mutex protects the current capture view because the capture and input paths use it concurrently. A second mutex serializes writes through `KVM_SEND()`, preventing a control reply from being interleaved with a tile packet.

### Authentication

`mac_kvm_auth.c` provides the socket peer check. `verify_peer_codesign()` obtains the peer PID through `LOCAL_PEERPID`, creates Security framework code references for the local and peer processes, checks that the peer signature is valid, and compares the code-directory hashes. A connection is accepted only when both hashes match.

The `xucred` component appears in a disabled audit-token alternative. That path is not active because the current implementation uses the peer PID and code-signature comparison.

### Tile State and Compression

`mac_tile.h` defines `tileInfo_t`, which stores a tile CRC and one of four flags:

- `TILE_TODO`: the tile needs CRC evaluation.
- `TILE_SENT`: the tile was encoded and sent.
- `TILE_MARKED_NOT_SENT`: the tile was evaluated but deferred.
- `TILE_DONT_SEND`: the tile is unchanged and does not need transmission.

The tile API supplies screen-buffer extraction, tile extraction, tile-table reset, screen-size adjustment, and compression configuration. The macOS tile implementation reuses the compression interface declared by the Linux KVM compression header, while the actual capture source is a `CGImageRef`.

## Session Lifecycle

### Session Creation

`kvm_create_session()` establishes the server side in an intentional order:

1. Build dynamic paths from the service ID. The preferred source is the supplied service ID, followed by the matching LaunchDaemon plist label, with `meshagent-agent` as the fallback.
2. Create and bind a Unix domain socket under `/tmp`.
3. Start listening with a backlog of two.
4. Create the service-specific queue directory under `/var/run`.
5. Create a non-empty `session-active` signal file in that directory.
6. Determine the console user and bootstrap the corresponding LaunchAgent when possible.

Creating the socket before the queue signal prevents the LaunchAgent from starting `-kvm1` before the daemon is ready to accept its connection.

### Connection Setup

`kvm_relay_setup()` calls session creation and then blocks in `accept()`. Once `-kvm1` connects, the daemon verifies the peer code signature. Failed verification closes the client and removes session resources. On success, the accepted descriptor is returned for use by the asynchronous socket layer.

The KVM process side enters `kvm_server_mainloop()`, creates its client socket, and retries the connection up to 30 times with a one-second delay. A successful connection starts the capture and input paths.

### Reconnection and Cleanup

A read failure on the KVM socket sets `g_resetipc`. The capture loop closes the old descriptor, resets the selected display and session defaults, creates a new socket, reconnects, and starts a new input thread. This is a socket reconnection, not a process restart.

`kvm_cleanup()` sets the shutdown flag and calls `kvm_cleanup_session()`. Cleanup closes and unlinks the listener, removes the signal file, and clears queue-directory contents while retaining the directory itself. An empty queue directory causes the QueueDirectories LaunchAgent condition to stop the KVM process.

```mermaid
sequenceDiagram
    participant Agent as "Main Daemon"
    participant Queue as "Queue Directory"
    participant Launch as "LaunchAgent"
    participant Kvm as "-kvm1 Process"
    participant Auth as "Code Signature Check"

    Agent->>Agent: Create and bind Unix socket
    Agent->>Queue: Create directory and session-active file
    Queue->>Launch: QueueDirectories condition becomes active
    Launch->>Kvm: Start KVM process
    Kvm->>Agent: Connect to Unix socket
    Agent->>Auth: Verify peer PID and code signature
    Auth-->>Agent: Accept or reject connection
    Agent-->>Kvm: Establish KVM session
    Agent->>Queue: Remove signal file during cleanup
    Queue->>Launch: Queue directory becomes empty
    Launch-->>Kvm: Stop KVM process
```

## Capture and Tile Flow

`kvm_init()` selects a valid display, publishes its capture view, establishes the initial screen dimensions, applies default session settings when needed, computes the tile grid, queues a screen-resolution message, resets tile state, and queues the initial keyboard-lock state.

The default capture settings are a 32 by 32 pixel tile, compression ratio 50, and a 100 millisecond frame timer. The console can change tile compression through `MNG_KVM_COMPRESSION`.

Each capture-loop iteration performs these operations:

1. Flush queued control messages.
2. Refresh display topology and process pending display, display-list, and refresh requests.
3. Capture the selected display using `CGDisplayCreateImage()`.
4. Detect a mode or capture-size mismatch. After repeated identical mismatches, adopt the observed capture dimensions until the display mode catches up.
5. Extract the image pixel buffer with `getScreenBuffer()`.
6. Walk the tile grid, skipping tiles already marked sent or not to be sent.
7. Encode and send changed tiles through the serialized `KVM_SEND()` path.
8. Release the CoreGraphics image.

A failed capture is retried. If the failure persists, the implementation distinguishes a denied Screen Recording permission from a display that never stabilized, logs the reason, and shuts down after the retry budget is exhausted.

```mermaid
flowchart TD
    Start["Capture Loop"] --> Refresh["Refresh Display Topology"]
    Refresh --> Requests["Apply Display and Refresh Requests"]
    Requests --> Capture["CGDisplayCreateImage"]
    Capture --> Valid{{"Image Valid?"}}
    Valid -->|"No"| Retry["Retry or Shut Down"]
    Valid -->|"Yes"| Pixels["Extract Pixel Buffer"]
    Pixels --> Tiles["Evaluate Tile CRCs"]
    Tiles --> Changed{{"Tile Needs Sending?"}}
    Changed -->|"No"| Next["Next Tile"]
    Changed -->|"Yes"| Encode["Compress and Send Tile"]
    Encode --> Next
    Next --> More{{"More Tiles?"}}
    More -->|"Yes"| Changed
    More -->|"No"| Start
```

## Protocol Handling

`kvm_server_inputdata()` expects a two-field header containing a network-order message type and message size. It rejects incomplete frames and frames whose declared size exceeds the received block. Supported operations include:

| Message | Effect |
| --- | --- |
| `MNG_KVM_KEY_UNICODE` | Dispatches a UTF-16 key action. |
| `MNG_KVM_KEY` | Dispatches a virtual-key action. |
| `MNG_KVM_MOUSE` | Maps capture-pixel coordinates to global coordinates and dispatches mouse or wheel input. |
| `MNG_KVM_COMPRESSION` | Changes tile compression and marks compression as fully configurable. |
| `MNG_KVM_REFRESH` | Requests a full resolution announcement and tile repaint. |
| `MNG_KVM_PAUSE` | Updates the remote pause state. |
| `MNG_KVM_GET_DISPLAYS` | Requests the current display list. |
| `MNG_KVM_SET_DISPLAY` | Requests a valid one-based display selection. |

Display selection and refresh are deferred to the capture thread. This preserves ownership of the tile table and ensures that display-list messages are sent before tiles from the new frame.

## Display Permissions and macOS Integration

Before initialization, the runtime checks Screen Recording permission with `CGPreflightScreenCaptureAccess()`. On macOS versions that support it, it requests access with `CGRequestScreenCaptureAccess()` when permission is absent. Without permission, CoreGraphics can return a null image or a black capture.

`kvm_check_permission()` additionally prompts for Accessibility permission through `AXIsProcessTrustedWithOptions()` and probes Full Disk Access using representative protected files. The Full Disk Access result is currently informational; it does not automatically open System Settings.

Keyboard lock state is read and written through IOKit HID services. `get_kbd_state()` reports Caps Lock and Num Lock bits, while `set_kbd_state()` updates those states and returns the resulting bit mask.

## Concurrency and Ownership

The module has several explicit ownership boundaries:

- `g_viewLock` protects the capture view shared by input mapping and capture updates.
- `KVM_SEND_LOCK` serializes every socket or standard-output write.
- `g_messageQ` queues resolution, keyboard-state, debug, and display-list messages until the capture loop can flush them in order.
- The capture thread owns tile traversal and tile ordering.
- The input thread owns socket reads and protocol-frame dispatch.
- CoreGraphics images are released after pixel extraction and tile transmission.
- Tile rows and the tile backing buffer are released when the capture loop exits.

These boundaries are especially important during display changes. A pending selection or refresh abandons the remainder of the current tile pass so that stale tiles cannot follow a new display-list response.

## Failure Handling

The module handles the following failure classes:

- **Socket setup failure:** Logs the failing system call, closes descriptors, removes partial socket state, and returns failure.
- **LaunchAgent connection failure:** Retries initial connection, then exits after 30 failed attempts.
- **Peer authentication failure:** Closes the untrusted descriptor and cleans up the session.
- **Display disappearance:** Refreshes the display list and eventually shuts down if no display becomes available.
- **Capture-size mismatch:** Re-reads display geometry and adopts a stable observed size after repeated mismatches.
- **Screen Recording denial:** Logs the permission state and terminates after repeated failed captures.
- **Socket disconnect:** Reinitializes session state and attempts a fresh Unix socket connection.

## Configuration and Derived Paths

The service ID controls the runtime paths. The resulting layout is:

```text
/tmp/<service-id>.sock
/var/run/<service-id>/
/var/run/<service-id>/session-active
```

The service ID is sanitized only where identifier compatibility is required: spaces become hyphens and characters outside letters, digits, hyphens, and underscores are removed. The socket and queue paths are constructed with bounded `PATH_MAX` buffers.

## Platform Dependencies

The source components use the following macOS and project interfaces:

- **CoreGraphics:** Display enumeration, display geometry, screen capture, and image dimensions.
- **CoreFoundation and CoreServices:** macOS framework support used by the runtime.
- **IOKit HID:** Caps Lock and Num Lock state management.
- **Carbon:** Keyboard-related platform definitions.
- **Security:** Code-signature acquisition, validation, and comparison.
- **SystemConfiguration:** Console-user discovery before LaunchAgent bootstrapping.
- **MicroStack ILib:** Queues, asynchronous sockets, memory ownership, logging, and protocol support.
- **MeshAgent KVM interfaces:** Message constants, tile compression, screen-buffer extraction, and tile encoding.

## Operational Summary

A successful Meshcore Kvm Macos session therefore follows this path: the main daemon creates a ready Unix socket, signals the LaunchAgent, authenticates the connecting `-kvm1` process, selects and captures a display, streams changed compressed tiles, and receives input over the same connection. Display changes and reconnects are handled by the capture loop so that topology announcements, resolution messages, and tile data remain ordered and consistent.