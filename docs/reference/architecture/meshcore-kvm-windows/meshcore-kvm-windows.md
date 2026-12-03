# Meshcore Kvm Windows

## Overview

The Meshcore Kvm Windows module implements the Windows endpoint for MeshAgent remote keyboard, video, and mouse functionality. It captures the Windows desktop, divides the image into change-tracked tiles, compresses changed regions for transport, reports cursor and keyboard-state changes, and applies remote keyboard, mouse, display, touch, pause, refresh, and input-lock commands.

The implementation is compiled only when `_LINKVM` is defined. Its Windows-specific responsibilities are concentrated in three source files:

- `meshcore/KVM/Windows/kvm.c` coordinates the KVM session, display selection, protocol parsing, desktop polling, process relaying, and lifecycle management.
- `meshcore/KVM/Windows/input.c` translates Windows input and cursor events into KVM packets and injects remote input through Win32 APIs.
- `meshcore/KVM/Windows/tile.h` defines tile change state and the image-capture/compression interface implemented by the Windows tile layer.

The module is an endpoint implementation rather than a standalone network service. It receives protocol blocks from a caller through `kvm_relay_feeddata`, and it emits protocol blocks through an `ILibKVM_WriteHandler` callback.

## Architecture Overview

```mermaid
flowchart LR
    Controller["MeshAgent KVM Controller"] -->|"Commands and session setup"| Session["Windows KVM Session"]
    Session --> Protocol["kvm_server_inputdata"]
    Protocol --> Input["Win32 Input Injection"]
    Protocol --> Display["Display and Desktop State"]
    Display --> Capture["GDI Plus Desktop Capture"]
    Capture --> Tiles["Changed Tile Detection"]
    Tiles --> JPEG["Tile Compression"]
    JPEG --> Output["ILibKVM Write Handler"]
    Input --> Pending["Pending Event Queue"]
    Pending --> Output
    Session -->|"Optional Windows service mode"| Child["KVM Child Process"]
    Child -->|"Pipes and framed packets"| Session
```

## Runtime Modes

### Console Mode

When `kvm_relay_setup` receives no process-pipe manager, it starts `kvm_server_mainloop` directly on a worker thread. In this mode the current process captures the desktop and handles input locally. The setup path sets `kvmConsoleMode` and passes the write callback into the main loop.

### Windows Service Relay Mode

When a process-pipe manager is supplied and `_WINSERVICE` is enabled, the module starts a child KVM process with `kvm_relay_restart`. The parent relays input to the child over standard input and forwards framed output from standard output. This arrangement allows the capture process to run in the appropriate interactive user or Winlogon context.

The relay alternates spawn modes between a specified user, the current user, and Winlogon according to `gProcessSpawnType` and `gProcessTSID`. A child exit can trigger up to four restarts while the session remains active.

## Session Lifecycle

```mermaid
stateDiagram-v2
    [*] --> Unconfigured
    Unconfigured --> Starting: "kvm_relay_setup"
    Starting --> Running: "Create thread or spawn child"
    Running --> Paused: "Pause command or incomplete write"
    Paused --> Running: "Resume command or pipe resume"
    Running --> Restarting: "Child exits"
    Restarting --> Running: "Restart succeeds"
    Running --> Stopping: "kvm_cleanup or capture failure"
    Paused --> Stopping: "kvm_cleanup"
    Restarting --> Stopping: "Restart limit reached"
    Stopping --> Unconfigured: "Free tiles and stop hooks"
```

The normal direct-mode sequence is:

1. `kvm_relay_setup` allocates callback parameters and starts `kvm_server_mainloop`.
2. `kvm_server_mainloop_ex` creates the pending event queue, initializes cursor tracking, initializes GDI Plus, and establishes the initial scaled resolution.
3. The module sends the screen dimensions and display list.
4. Each polling iteration checks the desktop context and monitor configuration, drains cursor and lock-state events, captures the desktop, and emits changed tiles.
5. `kvm_cleanup` sets `g_shutdown`, stops a child process when present, and allows the loop to release tile memory, hooks, the event queue, and GDI Plus resources.

## Display And Resolution Management

The module maintains both the physical monitor geometry and the scaled stream geometry. Important state includes:

- `SCREEN_COUNT`, `SCREEN_SEL`, and `SCREEN_SEL_TARGET` for monitor enumeration and selection.
- `SCREEN_X`, `SCREEN_Y`, `SCREEN_WIDTH`, and `SCREEN_HEIGHT` for the selected display or virtual desktop.
- `VSCREEN_X`, `VSCREEN_Y`, `VSCREEN_WIDTH`, and `VSCREEN_HEIGHT` for the complete Windows virtual screen.
- `SCALING_FACTOR` and `SCALING_FACTOR_NEW`, where `1024` represents 100 percent.
- `SCALED_WIDTH` and `SCALED_HEIGHT` for the dimensions sent to the remote viewer.

`CheckDesktopSwitch` detects desktop changes, monitor-count changes, selected-display changes, and resolution changes. A desktop-name change sets `g_shutdown`, preventing capture from continuing in an invalid desktop context.

`kvm_default_display` selects the primary display when multiple monitors exist. With one monitor, display selection `0` represents the complete available display. `kvm_send_display_list` emits both the monitor geometry list and the set of selectable displays.

The resolution update path in `kvm_server_SetResolution` performs the following operations:

1. Frees the existing `tileInfo` matrix.
2. Applies `SCALING_FACTOR_NEW` to `SCALING_FACTOR`.
3. Calculates scaled dimensions.
4. Calculates tile-column and tile-row counts, rounding up partial tiles.
5. Sends an `MNG_KVM_SCREEN` packet.
6. Allocates and initializes every tile record with an invalidated CRC and a cleared flag.

## Desktop Capture And Tile Streaming

The `tileInfo_t` structure contains the per-tile CRC and a `TILE_FLAGS_ENUM` value. The flags describe whether a tile needs inspection, has already been sent, was evaluated but not sent, or should be omitted.

The main loop uses the following capture pipeline:

```mermaid
flowchart TD
    Poll["Poll Windows desktop"] --> Context["Check desktop and monitors"]
    Context --> Reset["Mark all tiles as TILE_TODO"]
    Reset --> Cursor["Drain cursor and key-state events"]
    Cursor --> Snapshot["Capture desktop bitmap"]
    Snapshot --> Tile["Read one tile"]
    Tile --> CRC{{"Tile changed?"}}
    CRC -->|"No"| Skip["Mark or keep tile unsent"]
    CRC -->|"Yes"| Encode["Compress tile"]
    Encode --> Send["Write encoded tile"]
    Send --> Status{{"Write complete?"}}
    Status -->|"Incomplete"| Pause["Pause capture"]
    Status -->|"Error"| Stop["Stop session"]
    Status -->|"Complete"| Next["Process next tile"]
    Skip --> Next
    Next --> More{{"More tiles?"}}
    More -->|"Yes"| Tile
    More -->|"No"| Delay["Wait for frame interval"]
    Delay --> Poll
```

The tile interface in `tile.h` supplies the platform implementation for `initialize_gdiplus`, `teardown_gdiplus`, `get_desktop_buffer`, `get_tile_at`, `get_bmp_info`, and `set_tile_compression`. The Windows KVM loop does not encode image pixels itself; it asks the tile layer for an encoded buffer and forwards that buffer to the session callback.

If a write returns `ILibTransport_DoneState_INCOMPLETE`, the loop sets `g_pause` and waits before continuing. An error sets `g_shutdown`. The frame interval is controlled by `FRAME_RATE_TIMER`, and the compression and scaling settings are updated by incoming KVM commands.

## Remote Input Handling

`kvm_server_inputdata` consumes one length-prefixed command at a time. Every command begins with a two-field network-order header:

| Field | Size | Meaning |
| --- | ---: | --- |
| Type | 2 bytes | `MNG_KVM_*` command identifier |
| Size | 2 bytes | Total command size, including the header |

The parser returns zero when the supplied buffer does not contain a complete command. Otherwise it returns the command size, allowing `kvm_relay_feeddata` or the service input loop to process multiple commands from one buffer.

Supported command families include:

- `MNG_KVM_INPUT_LOCK`: queries or changes `BlockInput` state and returns the current lock state.
- `MNG_KVM_KEY`: injects a virtual-key event through `KeyAction`.
- `MNG_KVM_KEY_UNICODE`: injects Unicode keyboard input through `KeyActionUnicode`.
- `MNG_KVM_MOUSE`: converts scaled coordinates into absolute virtual-desktop coordinates and calls `MouseAction`.
- `MNG_KVM_COMPRESSION`: changes tile compression, scaling, and frame timing within bounded ranges.
- `MNG_KVM_REFRESH`: sends current screen metadata and invalidates all tile CRCs.
- `MNG_KVM_PAUSE` and `MNG_KVM_FRAME_RATE_TIMER`: control capture pacing.
- `MNG_KVM_INIT_TOUCH` and `MNG_KVM_TOUCH`: initialize and inject Windows touch contacts.
- `MNG_KVM_GET_DISPLAYS` and `MNG_KVM_SET_DISPLAY`: enumerate or select monitors.

## Keyboard And Mouse Injection

`MouseAction` builds a Win32 `INPUT` record with absolute, virtual-desktop, and movement flags. Wheel data is added when present. Double-click indication `0x88` is ignored because Windows receives the constituent button transitions instead.

`KeyAction` brings the foreground window forward, maps the virtual key to a scan code, and uses `SendInput`. The `up` value distinguishes ordinary key-up, extended key-up, and extended key-down events. Supplying a scan code is specifically retained for RDP client compatibility.

`KeyActionUnicode` uses `KEYEVENTF_UNICODE` with the Unicode value in `wScan`. It supports a matching key-up operation when requested.

## Cursor And Lock-State Reporting

`KVM_InitMouseCursors` computes CRC-like hashes for standard Windows cursors, maps the active cursor to the KVM cursor enum, and queues initial cursor and Caps Lock, Num Lock, and Scroll Lock state packets.

A hidden message-pump window installs:

- A low-level keyboard hook for lock-key release events.
- A WinEvent hook for cursor location, visibility, and name changes.

Cursor images are rendered to a compatible bitmap by `KVM_GetCursorHash`, read with `GetDIBits`, and hashed using `util_crc`. `KVM_CursorHashToMSG` maps those hashes to protocol cursor values, with a dedicated fallback for column-resize behavior.

Cursor events are posted to the KVM thread through APCs and `gPendingPackets`. The main capture loop coalesces mouse movement and forwards cursor changes. When the cursor is represented separately by the remote viewer, the loop temporarily sends `KVM_MouseCursor_NONE` while reporting movement and restores the actual cursor when movement stops.

`KVM_StopMessagePump` posts `WM_QUIT`, waits for the worker, and closes thread handles. `KVM_UnInitMouseCursors` removes the WinEvent hook before stopping the pump.

## Touch Injection

Touch support is loaded dynamically from `User32.dll` so the module can run on systems where the touch APIs are unavailable. `TouchInit` resolves `InitializeTouchInjection` and `InjectTouchInput`, initializes up to `MAX_TOUCH_COUNT` contacts, and returns a state code rather than requiring the APIs at link time.

`MakeTouchObject` creates a `POINTER_TOUCH_INFO` record with:

- `PT_TOUCH` as the pointer type.
- A caller-supplied contact identifier and pointer flags.
- A four-pixel contact rectangle centered on the supplied point.
- Contact-area, orientation, and pressure masks.
- A fixed orientation of 90 degrees and pressure of 32000.

`TouchAction1` injects one contact. `TouchAction2` parses a compact nine-byte record format, limits a batch to 16 contacts, scales coordinates to the 65535 Windows input range, and injects the batch. A failed injection causes the command handler to emit a reset-style touch response.

`TouchUnInit` releases the dynamically loaded library and clears the function pointers during session shutdown.

## Service Relay And Framing

In service mode, `kvm_relay_feeddata` writes input to the child process, except that `MNG_CTRLALTDEL` starts a dedicated thread for `kvm_ctrlaltdel`. The latter dynamically loads `sas.dll`, resolves `SendSAS`, enables the required `SoftwareSASGeneration` policy, and requests the secure attention sequence where supported.

Child output is parsed by `kvm_relay_StdOutHandler`:

- Ordinary packets use the two 16-bit header fields and are forwarded only when the complete packet is buffered.
- `MNG_JUMBO` packets use an eight-byte framing header and a 32-bit payload length.
- Incomplete packets remain buffered by returning zero consumed bytes.

Child diagnostic output is framed as `KVMDebugLog`, a packed record containing a length, log module, log flags, and flexible log data. `kvm_relay_StdErrHandler` validates the frame length before forwarding its message through the Microstack logger.

## Dependencies And Boundaries

The module uses the following surrounding interfaces visible in the supplied source:

- `microstack/ILibParsers.h` for queues, memory helpers, uptime, and chain access.
- `microstack/ILibAsyncSocket.h` for transport completion states.
- `microstack/ILibProcessPipe.h` for service-mode child processes and pipe callbacks.
- `microstack/ILibRemoteLogging.h` for KVM and diagnostic logging.
- `microstack/ILibCrypto.h` for cursor hashing support through `util_crc`.
- `meshcore/meshdefines.h` for KVM command identifiers and shared definitions.
- Windows User32, GDI, monitor, desktop, hook, registry, and touch APIs for platform integration.

The module tree also contains JPEG, zlib, Microstack, and WebRTC components that can participate in the larger MeshAgent runtime. The supplied Windows KVM source delegates image encoding and transport delivery to its tile and callback interfaces, so this document does not assign an unverified direct dependency to any particular sibling module.

## Concurrency And Resource Ownership

The implementation uses several Windows threads and asynchronous mechanisms:

- The KVM capture thread owns the main polling loop and tile matrix.
- The cursor message-pump thread owns the hidden window and Windows hooks.
- APC callbacks enqueue event buffers for the capture thread.
- Service mode adds a child process and pipe callback threads.

Event buffers are allocated before enqueueing and freed after the capture loop consumes them. The tile matrix is freed before resolution changes and again during final shutdown. The cursor hook and message-pump handles are closed during normal teardown. Callers should invoke cleanup only after no further write callbacks can use the session context.

## Operational Considerations

- The module requires an interactive Windows desktop for meaningful capture and input injection. Service mode exists to reach the correct interactive context.
- Monitor selection and coordinate conversion depend on the virtual-screen metrics exposed by Windows. Display changes can trigger a new screen packet and tile allocation.
- Scaling values are bounded when received from the protocol, but callers should still provide valid command sizes because the parser intentionally rejects incomplete or malformed fixed-size commands.
- Touch injection is optional and depends on runtime API availability. A return status of `2` from initialization indicates that the APIs could not be loaded or initialized.
- Capture stops when GDI Plus initialization fails, desktop capture fails, the desktop identity changes, a write reports an error, or shutdown is requested.
- Debug logging is compiled only when `KVMDEBUGENABLED` is defined. Service diagnostics may additionally be forwarded through the packed `KVMDebugLog` format.

## Source Component Index

| Source | Core component | Responsibility |
| --- | --- | --- |
| `meshcore/KVM/Windows/input.c` | `POINTER_INFO`, `tagPOINTER_INFO` | Windows pointer metadata compatibility definitions. |
| `meshcore/KVM/Windows/input.c` | `POINTER_TOUCH_INFO`, `tagPOINTER_TOUCH_INFO` | Contact geometry, orientation, pressure, and touch injection payload. |
| `meshcore/KVM/Windows/kvm.c` | `KVMDebugLog` | Packed child-process diagnostic frame. |
| `meshcore/KVM/Windows/kvm.c` | `kvm_data_handler` | Buffered KVM callback state for streamed data handling. |
| `meshcore/KVM/Windows/kvm.c` | `tileInfo_t` | Per-tile CRC and send-state record used by the capture loop. |
| `meshcore/KVM/Windows/tile.h` | `tileInfo_t` | Public tile state and Windows capture/compression function declarations. |

## Summary

Meshcore Kvm Windows combines Windows desktop capture, tile-level change detection, cursor telemetry, remote input injection, monitor management, optional touch support, and service-aware process relaying. `kvm.c` owns protocol and lifecycle coordination, `input.c` owns Win32 input and cursor integration, and `tile.h` defines the boundary to the image-capture implementation. Together they provide the platform-specific KVM behavior used by MeshAgent on Windows.