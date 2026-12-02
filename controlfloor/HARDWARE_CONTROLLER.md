# Hardware-controller input and IP pairing

The default input service is now `http://127.0.0.1:7392`, provided by
`hardward_hid_controller/usb-controller`. It can address both Bluetooth and USB
controllers. `--controlfloor-mouse-url URL` overrides the endpoint; existing
iphone-use services remain supported when explicitly selected (normally port 7390).

## Run and test

1. Rebuild and restart the hardware controller with your usual Bluetooth/USB
   options. The current integration requires keyboard API v2, so the old running process
   must be restarted, even if its executable has already been rebuilt.
2. Use the controller dashboard at `http://localhost:7392` to bind the phone IP
   and complete its mouse calibration. Its device must show **Ready**.
3. Keep Mouse 3 assigned to **ControlFloorLAN**. The shortcut still calls UxPlay's
   port 9876, not the controller's port 7392. Controller Safari pairing is a
   separate setup step for now; UxPlay does not launch that page.
4. Rebuild and restart UxPlay with your existing `--controlfloor-lan`, `-multi`,
   credential and LAN-binding arguments. Add this explicit override if desired:

   ```sh
   --controlfloor-mouse-url http://127.0.0.1:7392
   ```

   Remove any old override to port 7390. Keep `-vsync no`.
5. Manually start Screen Mirroring to UxPlay. This may be done **before or after**
   the controller becomes bound/ready. The keyboard table shows the controller's
   current IP, even while it is calibrating or UxPlay auto-connect is paused.
6. With auto-connect enabled, UxPlay matches the AirPlay peer IP, queues
   `prefs-general-about`, and sends `/clickMouseButton` with `button: 3`. The shortcut opens About and
   reports completion. The existing OCR gate reads name/model/iOS/serial, then
   UxPlay sends the controller’s Home recipe and admits `airplay-[serial]` to ControlFloor.
7. Test taps/drags/text from the viewer against the controller's new calibration.
   Actual pointer placement and function-key behavior still require phone testing.

No keyboard token is typed or OCRed in this flow. The internal worker token still
protects session messages from stale callbacks; it is not a device identifier.
UxPlay does **not** run its calibration page or a mirroring replay for this service.
An unbound controller remains idle in UxPlay. An unsolicited shortcut request
without queued work returns `ping`, not the old `initiate-pairing` prompt.

The existing IPv4 requirement still applies: controller Safari pairing, AirPlay,
and UxPlay shortcut callbacks must see the same source phone IP. See
[LAN interface binding](LAN_PAIRING.md#restrict-airplay-and-shortcuts-to-the-same-lan).

## Phones without the LAN shortcut

After the matched controller sends Mouse 3 successfully, UxPlay waits ten seconds
for `/shortcuts/next` to fetch its queued About command. If no fetch arrives,
it admits the connection as **`unconfigured-[IPv4]`**, for example
`unconfigured-192.168.1.7`. The worker also requires a decoded frame from the
current AirPlay connection. No About OCR, Home press, or invented serial/model
is needed. Video, audio and supported hardware input remain available;
shortcut-backed commands return an explanatory error.

This is a temporary address-based identity. An IP change or lost controller
binding revokes it. It is never written as a discovered serial number. After
installing/binding ControlFloorLAN to Mouse 3, choose **Resume device identification**
or reconnect/reboot the phone; the next successful About scan registers
`airplay-[serial]` instead. The old temporary device record may remain in the
external server's database as offline history; UxPlay does not delete it.

A fetched command that fails or never reports completion remains a shortcut
error/timeout, not evidence that the app is unconfigured. Input submission
failures also remain errors. Ten seconds without a fetch is a practical heuristic:
a blocked permission dialog or network problem can look like a missing shortcut.
The dashboard labels this state **Unconfigured** and shows its ephemeral ID.

No human pairing code is used. An internal random connection token remains only
to reject delayed worker messages after reconnects; it is unrelated to device
identity or keyboard/IP discovery.

## Lifecycle and dashboard

The coordinator polls `/devices` about once a second, reads `devices[].id` (not
`bluetoothHost`), and uses `online`, `bound`, `ip`, `calibrated`, `ready` and `calibrating`.
Both `calibrated` and `ready` must be true before startup. Pairing stage and
failure details remain visible while waiting.
It never derives a live binding from UxPlay's remembered SQLite IP. Duplicate
online IP claims are rejected for all claimants. A lost controller, unavailable
inventory, changed/cleared binding or lost readiness revokes the worker's server
admission. An AirPlay reconnect is re-identified using the current controller IP.
A same-IP conflict cannot silently select whichever controller appeared first.

Auto-connect starts enabled for newly discovered controller IDs. Pausing/resetting
UxPlay leaves the controller's own IP binding intact and leaves AirPlay running.
Resume enables re-identification. **Resume device identification** does a manual
attempt; **Run Shortcut** triggers the phone shortcut once. **Use connected AirPlay** also waits for a manually connected stream,
never invokes capture/replay. Calibration actions are hidden and rejected for
controller-managed entries. Calibrate using the controller dashboard instead.
Stored labels/preferences are separate from the old Bluetooth UUID entries.

## Input API boundary

- Discovery: `GET /devices` with `provider: "usb-controller"`, `apiVersion: 2`,
  and `devices`. IDs must be unique within this service instance across transports.
- Per-controller polling: `GET /deviceStatus?device=ID`; this avoids fetching the
  entire fleet's calibration diagnostics once per keyboard per second.
- Address every mutation with `device: ID`, never a caller-supplied phone target.
- Keyboard: `/keyboard/text`, `/keyboard/press`, `/keyboard/shortcut`, and
  device-specific `/keyboard/capabilities?device=ID`. UxPlay translates the existing
  ControlFloor `typeText`/`tapText`, `typeSpecialKey`, `pressKeyChord`,
  `executeKeyboardShortcut`, and catalog requests. Entire text is checked before
  submission. Legacy function spellings such as `GoHome` and `AudioVolumeUp`
  translate to `Home` and `VolumeUp`. Named recipes can contain sequences;
  their device-specific `supported` flag is authoritative. Home, Control Center
  and App Switcher use supported controller recipes before any mouse fallback.
- Shortcut trigger: `POST /clickMouseButton {device,button:3}`. UxPlay owns the
  chosen shortcut button, fixed to Mouse 3 for now. It does not call `/runShortcut`.
  This is a serialized coordinate-free click. Success confirms input submission;
  the phone's HTTP callback confirms execution. The dashboard action retains
  the friendly name **Run Shortcut**.
- Pointer: `/mouseDown`, `/mouseMove`, `/mouseUp`, with portrait logical screen
  coordinates. These routes still require the controller's validated profile.
  The controller confirms completion without iphone-use's nested `mouse` state;
  UxPlay explicitly tracks successful button-down/up transitions.
- Geometry: ready snapshots expose `logicalWidth`/`logicalHeight` from the active
  calibrated profile, not Safari's viewport. For older service builds UxPlay can
  use saved candidate dimensions only if all candidates agree.
- Local access uses loopback HTTP and the controller's existing authorization
  policy. UxPlay does not currently send a remote-controller bearer token.

## Known differences and useful follow-ups

The controller has no capture/replay API, no normal hover motion, no landscape
positioning, and a 256-point path limit. Its v2 API supports Fn and standalone
function keys according to device-specific capabilities; these must not be
inferred from the old descriptor-only capability flags. Removed v1 keyboard
routes are never sent to the hardware controller. The retained legacy iphone-use
adapter is isolated from this path and is not required for current operation.

For larger fleets, a compact inventory projection would avoid transferring the
full calibration reports in every global poll. A controller binding/attachment
revision, accepted as an optional precondition on input commands, would also let
UxPlay reject stale commands across a reconnect that happens entirely between
polls. Neither requires adding orchestration logic to the input driver.

## Regression tests

```sh
cmake --build build/controlfloor -j 8
build/test-venv/bin/python controlfloor/tests/hardware_controller.py \
  build/controlfloor/controlfloor/controlfloor_pairing_harness
```

The test uses two simulated phone peers, a mock controller and the real
coordinator/input adapters. It covers both arrival orders, calibration readiness,
About/report/OCR admission, geometry, pointer/text/key routing, pause, conflicting
IPs, revocation and rediscovery. No real phone receives input.

## Local video-window input (not implemented)

A local window can forward input through the same matched controller and worker
IPC; it does not need a ControlFloor round trip. The current renderer only handles
fullscreen-related keys in its X11-specific navigation-message handler. A new
bridge should consume supported sink navigation events, map clicks/drags from
video coordinates to the controller's portrait logical coordinates (accounting
for scaling, cropping and letterboxing), and translate text/modifier/key events
through keyboard API v2. Window focus loss must release held inputs.

Event availability depends on the video sink; verify the macOS sink's mouse/key
events before choosing between a GStreamer navigation hook and an owned/native
window. Window callbacks must enqueue input, never block rendering on HTTP.
