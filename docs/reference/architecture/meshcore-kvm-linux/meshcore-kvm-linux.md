# Meshcore Kvm Linux

The Meshcore Kvm Linux module provides the Linux implementation of MeshAgent's remote keyboard, video, and mouse session. It connects to an X11 display, captures the desktop through the X shared-memory extension, divides frames into tiles, compresses changed tiles as JPEG data, and exchanges control and display data with a supervising process through POSIX pipes.

The module also injects remote keyboard and mouse input through XTest, tracks keyboard modifier state through XKB, observes cursor changes through XFixes, supports display selection, and isolates capture work in a child process that can be restarted by the parent.

## Scope and Responsibilities

The module is organized around four source files:

- `linux_kvm.c` coordinates the KVM session, process lifecycle, X11 loading, frame capture, input packets, cursor and keyboard notifications, and pipe transport.
- `linux_events.h` defines the dynamically loaded X11, XTest, and XKB entry points plus the key and mouse translation surface.
- `linux_compression.c` owns the JPEG destination buffer and encodes RGB scanlines into a bounded output buffer.
- `linux_tile.h` defines tile state and declares the screen-buffer, tile extraction, and compression operations used by the capture loop.

The module depends on the shared MicroStack facilities for memory management, process pipes, timers, asynchronous I/O, and parser utilities. It also relies on the platform's X11 libraries and the JPEG implementation assembled by the surrounding build.

## Architecture Overview

```mermaid
flowchart LR
    Controller["MeshAgent KVM Controller"] -->|"Commands through master pipe"| Master["Linux KVM Relay"]
    Master -->|"Fork and supervise"| Slave["KVM Capture Child"]
    Slave -->|"Load symbols dynamically"| X11["X11 and XTest Libraries"]
    Slave -->|"Capture root window"| XShm["XShm Image Capture"]
    XShm -->|"Desktop pixels"| Tiles["Tile Extraction and CRC State"]
    Tiles -->|"Changed RGB tiles"| JPEG["JPEG Compression"]
    JPEG -->|"Framed tile packets"| Output["Child-to-Master Pipe"]
    Output --> Controller
    X11 -->|"Keyboard and mouse injection"| Input["Remote Input Actions"]
    Controller -->|"Key and mouse packets"| Input
    X11 -->|"Cursor and modifier events"| Events["Cursor and Keyboard State"]
    Events --> Output
```

## Session Lifecycle

A session is created by `kvm_relay_setup()`, which rejects duplicate sessions and delegates process creation to `kvm_relay_restart()`. The relay creates two POSIX pipes:

- `master2slave` carries control packets from the parent to the capture child.
- `slave2master` carries screen tiles, resolution changes, cursor updates, keyboard state, and error packets back to the parent.

The child optionally changes identity with `setuid()`, configures crash-dump behavior, sets `XAUTHORITY` and `DISPLAY` from the supplied session values, and enters `kvm_server_mainloop()`. The parent registers an `ILibProcessPipe` read handler and broken-pipe handler so output is consumed asynchronously and unexpected child termination can be reported and scheduled for recovery.

```mermaid
sequenceDiagram
    participant Parent as "KVM Relay Parent"
    participant Child as "KVM Capture Child"
    participant X as "X Server"
    participant Client as "Remote Client"

    Parent->>Child: Create pipes and fork
    Child->>X: Open DISPLAY and initialize extensions
    X-->>Child: Screen, extension, and keyboard state
    Child->>Parent: Resolution and display metadata
    Parent->>Client: Forward session metadata
    Client->>Parent: Control or input packet
    Parent->>Child: Relay framed packet
    Child->>X: Apply input or capture frame
    X-->>Child: Pixels and X11 events
    Child->>Parent: Tile, cursor, or state packet
    Parent->>Client: Forward KVM output
```

## X11 Integration

### Dynamic Library Loading

`kvm_set_x11_locations()` records the configured library paths and supplies defaults for X11, XTest, Xext, XFixes, and XKB-related libraries. `kvm_init()` uses `dlopen()` and `dlsym()` to populate the function tables declared in `linux_events.h` and the extension tables declared in `linux_kvm.c`.

This design avoids making every X11 symbol a direct link-time dependency. The loaded tables include operations for opening displays, querying screens, reading keyboard mappings, changing mappings, selecting events, capturing images with XShm, synthesizing input with XTest, reading cursor images with XFixes, and tracking modifiers with XKB. A missing extension therefore affects the related feature rather than changing the structure of the KVM protocol.

### Display Initialization

`kvm_init()` opens the selected display, checks for XTest support, reads the screen width, height, and depth, and rejects displays with a depth below 15. It initializes a 32 by 32 pixel tile grid, a default compression setting, and the frame-rate timer. It then sends the initial resolution and display identifier to the parent and initializes tile state.

The current display can be changed at runtime. The input handler updates `CURRENT_DISPLAY_ID`, and `CheckDesktopSwitch()` recalculates dimensions and tile counts, sends new display metadata, and resets tile state. The main loop also detects changes in the active display's dimensions or depth and performs the same reset path.

## Screen Capture and Tile Processing

The capture loop opens an image display and uses XShm to create a shared-memory `XImage`. It attaches the shared segment, reads the root window with `XShmGetImage()`, and obtains a desktop buffer through `getScreenBuffer()`.

Each frame is traversed by tile row and column. `tileInfo_t` stores a CRC and a `TILE_FLAGS_ENUM` value for each tile. The flags distinguish work still needing a CRC, tiles already sent, tiles marked but not sent, and tiles known not to require transmission. `getTileAt()` extracts a tile and prepares its encoded output. The resulting packet is written to the child-to-parent pipe and the temporary buffer is released.

A refresh packet marks every tile as dirty by resetting CRC values and flags. This forces the next capture pass to regenerate the complete visible desktop. A display-size change also recreates the tile state because previous CRCs no longer describe the new frame geometry.

```mermaid
flowchart TD
    Start["Capture loop iteration"] --> Reset["Mark tile work and check display"]
    Reset --> Capture["Capture root window with XShm"]
    Capture --> Buffer["Build desktop pixel buffer"]
    Buffer --> Tile["Extract next 32 by 32 tile"]
    Tile --> Changed{{"Tile changed or required?"}}
    Changed -->|"No"| Next["Advance to next tile"]
    Changed -->|"Yes"| Encode["Compress tile and build packet"]
    Encode --> Send["Write packet to parent pipe"]
    Send --> Next
    Next --> More{{"More tiles?"}}
    More -->|"Yes"| Tile
    More -->|"No"| Sleep["Wait for frame-rate interval"]
    Sleep --> Start
```

The source exposes `set_tile_compression()` and the compression packet can update compression type, compression level, scaling factor, and frame interval. The implementation of the tile encoder is declared by `linux_tile.h`; the supplied core components show its state contract, while the JPEG buffer implementation is defined in `linux_compression.c`.

## JPEG Compression

`write_JPEG_buffer()` accepts an RGB sample buffer, image dimensions, and a quality value. It configures libjpeg for three input components and `JCS_RGB`, disables chroma subsampling by selecting 1 by 1 sampling factors for all components, and writes scanlines until the image is complete.

The module supplies libjpeg with a custom `jpeg_destination_mgr`. `init_destination()` allocates an initial output buffer, `empty_output_buffer()` grows it in `MAX_BUFFER` increments, and `term_destination()` trims the allocation to the number of bytes actually written. `MAX_TILE_SIZE` defaults to 65,500 bytes unless `JPEGMAXBUF` overrides it. If the encoded tile exceeds that limit, the destination is invalidated instead of returning an oversized tile.

JPEG errors are formatted into `jpegLastError`. When a default error callback is installed, `jpeg_error_handler()` forwards the message and terminates the failing path. The KVM server installs `kvm_server_jpegerror()`, which sends a framed `MNG_ERROR` message to the parent.

## Remote Input

`kvm_server_inputdata()` parses the two-field network-order packet header and dispatches supported commands:

- Unicode key packets call `KeyActionUnicode()` when the packet represents a key-down action.
- Virtual-key packets call `KeyAction()` for ordinary key transitions.
- Mouse packets carry coordinates, button flags, and optionally a wheel value and call `MouseAction()`.
- Compression packets update tile compression and optional scaling and frame-rate values.
- Refresh packets invalidate all tile state.
- Pause packets update the remote pause flag.
- Frame-rate packets update the capture interval within the accepted range.
- Display-list packets request the available X11 screens.
- Display-selection packets switch the active screen on the next loop pass.

`keymap_t` associates an X11 keysym with a Windows-compatible virtual-key value. The event implementation exposes mouse actions, ordinary key actions, Unicode key actions, and cleanup for temporary Unicode mappings. For a Unicode character, the Linux implementation formats an Xorg Unicode keysym, finds an unused keycode, installs a temporary mapping, injects the event, and can later remove the mapping.

## Cursor and Keyboard State

The capture child opens a separate cursor display and subscribes to XFixes cursor notifications. Cursor names such as `left_ptr`, `xterm`, `hand1`, `watch`, and resize cursors are translated into the module's `KVM_MouseCursors` values. If a cursor name is unavailable, `kvm_fetch_currentCursor()` hashes cursor alpha data and uses known desktop cursor signatures as a fallback.

The cursor image is composited into the captured desktop when remote mouse rendering is enabled or when the local pointer has moved. The module then sends a cursor-type packet and can temporarily report `KVM_MouseCursor_NONE` while the cursor pixels are rendered into the frame.

XKB state notifications are selected for the core keyboard. The module reports Num Lock, Scroll Lock, and Caps Lock as a compact bit field in `MNG_KVM_KEYSTATE` packets. The initial state is sent during `kvm_init()`, and later state changes are sent when the corresponding XKB event indicates a key release.

## Pipe Framing and Error Handling

The parent-side `kvm_relay_readSink()` recognizes normal packets using a two-byte type and two-byte size header. It also handles jumbo packets with a four-byte payload length. It invokes the registered write handler only after a complete packet is present, preserving incomplete data for a later read.

Errors use the same framed protocol. Display-open failures and JPEG failures are converted to `MNG_ERROR` messages. A broken child pipe schedules a delayed notification through the MicroStack lifetime manager and reports that the KVM child exited unexpectedly.

`kvm_relay_feeddata()` writes control data to the child pipe and calls `fsync()` after the write. `kvm_relay_reset()` sends a refresh packet. `kvm_cleanup()` sets the shutdown flag, terminates the child with `SIGTERM`, waits for it, and clears restart accounting.

## Timing, State, and Resource Cleanup

The main loop uses a nonblocking `select()` pass to inspect control input and cursor events, then sleeps according to `FRAME_RATE_TIMER`. The default interval is 100 milliseconds, and accepted runtime values are constrained to prevent an invalid or excessively aggressive capture schedule.

At shutdown, the child closes pipe descriptors, removes temporary Unicode mappings, closes event and cursor displays, frees tile rows and tile state, releases the desktop buffer, detaches and removes shared-memory segments, and closes the active image display. The parent waits for the child before declaring the session cleaned up.

## Operational Requirements

A working Linux KVM session requires:

- An accessible X11 server identified by `DISPLAY`.
- Credentials for that server, supplied through `XAUTHORITY` when required.
- X11, XTest, Xext, XFixes, and XKB libraries discoverable at the configured paths.
- XTest support for remote keyboard and mouse injection.
- XShm support for efficient screen capture.
- A display depth of at least 15 bits.
- Permission to create System V shared-memory segments and to use the configured child identity.

The module records diagnostic information in `/tmp/master` and, when slave logging is enabled, `/tmp/slave`. These paths and the contents of diagnostic messages should be treated as deployment-specific implementation details rather than a stable external interface.

## Core Data Structures

| Component | Responsibility |
| --- | --- |
| `x11_struct` | Function table for core Xlib operations, display access, pointer queries, keyboard mappings, and event processing. |
| `x11tst_struct` | Function table for XTest mouse and keyboard synthesis. |
| `xkb_struct` | Function table for XKB state queries, modifier locking, extension discovery, and event selection. |
| `x11ext_struct` | Function table for XShm image creation, attachment, capture, and detachment. |
| `xfixes_struct` | Function table for cursor-change subscription and cursor-image retrieval. |
| `kvm_keydata` | Delayed key event data containing delay, transition direction, and key data. |
| `tileInfo_t` | Per-tile CRC and transmission-state record. |
| `bitmapdata` and `bitmapdata2` | Packed pixel representations used by cursor compositing and rectangle operations. |
| `jpeg_compress_struct` | libjpeg compression context used while encoding RGB data. |
| `jpeg_destination_mgr` | libjpeg output callbacks backed by the module-managed JPEG buffer. |
| `XkbStateNotifyEvent` | Layout of the XKB state notification consumed by the event loop. |

## Extension and Maintenance Notes

The Linux implementation is intentionally separate from the macOS and Windows KVM modules because display capture, event injection, process isolation, and IPC primitives differ by operating system. Changes to packet types or shared KVM behavior should therefore be checked against the platform siblings before changing this module's wire behavior.

The most sensitive invariants are packet lengths, network byte order, tile dimensions, JPEG size limits, X11 display lifetime, and pipe ownership after `fork()`. Any change to these areas should be validated with a complete session that exercises initial capture, refresh, display switching, keyboard state changes, cursor updates, child restart, and cleanup.
