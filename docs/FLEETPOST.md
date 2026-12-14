# FleetPost media client (`fp`)

This branch starts from the multidevice receiver, merged with upstream through
`dcbeb07` (2026-12-02 checkout). The `controlfloor` branch is unchanged.

## Build and connect

For a new host, `./setup-macos.sh` or `./setup-ubuntu.sh` installs dependencies and
builds `build/fp/uxplay`. Credentials are optional at this stage. See
[initial host setup](../SETUP.md) for unattended options and prerequisites.

Or configure/build manually when dependencies are already installed:

```sh
cmake -S . -B build/fp -DENABLE_FLEETPOST=ON
cmake --build build/fp -j6
./build/fp/uxplay -multi 16 --fleetpost-config /absolute/path/studio.json
```

For wired phones with Wi-Fi used for Internet/management, add `--bind-lan`:

```sh
./build/fp/uxplay --bind-lan -multi 40 --fleetpost-config /absolute/path/studio.json
```

It selects the current private Ethernet IPv4 address (DHCP is fine) for AirPlay
listeners, media ports and Bonjour. FleetPost's outbound connection keeps normal
OS routing. Use `--bind-lan --print-network` to inspect the choice without starting
the receiver or contacting FleetPost. Linux builds need external Avahi DNS-SD
(`-DUSE_DNS_SD=1`); macOS uses Bonjour by default. See
[LAN binding](../MULTIDEVICE.md#ipv4-on-a-selected-interface) for ambiguity,
config-file overrides and restart behavior after an address change.

Keep your normal local video/audio sink options. In FleetPost, open **Devices →
Providers and sites**, create a site and download provider credentials. The same
file can be used by the HID controller and UxPlay, including on several machines:

```json
{"protocol":"fp1","server":"https://fleet.example","username":"studio","password":"...","name":"Studio Mac"}
```

The site assignment stays on FleetPost. On first device connection the installation
inherits the credential account's default site; change its site or label in the
console. UxPlay reports its current hostname, a phone's LAN peer IP and AirPlay
`deviceID` as `airplayDeviceId`. It does not choose a serial-number/device identity.
A manually launched receiver works too: FleetPost mode enables the multidevice
supervisor with a one-device limit unless `-multi N` is supplied, so every worker
knows the phone's peer address.

An installation UUID is created in `CONFIG.uxplay-instance.json`. Override its
location with `--fleetpost-state /private/path/uxplay-instance.json`; preserve that
file when renaming/replacing credentials. Copy only the credential download to
another installation, not this generated identity. The adjacent `.session` file
caches a private login cookie shared by receiver workers; `.session.lock` prevents
simultaneous login bursts. These files are mode 0600. The containing directory must
be writable. TLS verification is on; `--fleetpost-insecure` allows explicitly
unverified development certificates.

## Photo presentation experiment

Use `-no-photos` to stop advertising AirPlay photo streaming, slideshows and
photo caching (feature bits 1, 5 and 13). Mirroring, audio, pairing, codec and
video/HLS settings remain unchanged. Both Bonjour and `/info` use this same
feature mask. This tests whether Photos will retain the phone UI instead of
switching to a separate media presentation; it is not a guaranteed iOS override.

For local startup, add `no-photos` on its own line in `~/.uxplayrc` (or the file
selected by `-rc`/`UXPLAYRC`). Restart UxPlay and disconnect/reconnect AirPlay on
the phone; refreshing FleetPost alone does not renegotiate AirPlay capabilities.
Remove the option to restore the previous behavior, or pass `-no-photos no` to
override an enabled configuration-file setting. Supervisor workers inherit the
command-line options and read the same startup configuration.

## Responsibility and protocol

UxPlay is an outbound media provider on `/provider/fp`. It has no HTTP web server,
Shortcuts handler, keyboard relay, OCR or device-manager channel. AirPlay's own
protocol listener remains part of the receiver. Local video and audio work without
FleetPost credentials, and continue through FleetPost disconnections.

`ProviderHello` advertises `role:media`, an installation key and an attachment key.
`ProviderAttached` supplies the resolved server target. `ProviderReconnect` closes
only the FleetPost connection; the AirPlay connection, decoder and window remain
running. Frame source generation changes for a new AirPlay source/geometry, not a
cloud reconnect. Commands are never replayed after reconnect. A terminal
`ProviderRejected` is visible in stderr and waits for a new AirPlay attachment or
process restart after configuration is corrected.

Supported commands include JPEG screenshot, video start/stop, quality, FPS and
bandwidth settings, ACK/window flow control, media diagnostics, interface
orientation, and PCM audio start/stop/configuration. Start/stop changes only cloud
retransmission. The local decoder always continues receiving AirPlay. Lock/Home
or other HID orchestration belongs to the input provider.

Capture uses a leaky one-frame GStreamer branch, bounded JPEG/WebSocket queues and
bounded PCM age/bytes. No video is encoded for the cloud without demand. The latest
decoded image remains available for screenshots even when the phone is static.

## Responsive video

JPEG production wakes on a new decoded frame, configuration/activity change or
transport capacity. A monotonic due-date schedule accounts for encoding time and
keeps only the newest candidate. A final unsent candidate is reconsidered at its
due date even if AirPlay stops delivering frames. The desktop branch is also
leaky, so a slow local renderer cannot fill a queue ahead of cloud capture.

`setVideoStreamConfiguration` accepts `idleFramesPerSecond` (receiver default 0,
meaning no idle cap), `burstDuration` (default 3 seconds), and
`suppressMinorChanges` (boolean, default false). Numeric sentinel behavior remains
0 = unchanged, -1 = unlimited/disabled, -2 = default. The FleetPost workspace
sets idle FPS to 1 and idle time to 3 seconds by default; idle time 0 in the UI
sends `burstDuration: -1` for continuous video. Active FPS and secondary-device
budgets remain ceilings during bursts and audio.

`{"action":"burstFor","args":{"seconds":3}}` extends interaction activity
using the receiver's monotonic clock. Seconds must be finite and between 0 and
60. It does not reset transport, encoder state, or ACK history. Tagged requests
receive a reply. Starting video requests an initial configured burst. Successfully
sent nonzero PCM keeps the active rate with a 150–400 ms release cushion;
undelivered audio, exact digital silence, silence reports and stopped audio do
not continually extend activity. This is silence detection, not a perceptual
noise gate.

With minor-motion suppression enabled, the encoder samples a 64 × 64 luma grid
(four samples per cell) from the CPU frame it already needs. Common linear 8-bit
YUV and RGB formats are supported; other formats bypass the detector. At most
1% of cells changing by at least 8 luma levels is treated as minor motion and
sent at most at idle FPS. Compare against the last **sent** frame, so accumulated
changes are not lost. Screenshots, interaction and audible audio take priority.
This heuristic can defer small important changes or color-only changes; it is
off by default. It does not independently trigger full-rate video from idle.

JPEG encoding remains GStreamer's software `jpegenc`. Suppression skips JPEG
encoding and transmission, but still uses the existing raw-frame map/copy. It
adds no extra decoded frames or GPU downloads. Inter-frame H.264/H.265 decoding
continues to preserve references even at idle; lowering JPEG FPS does not make
that incoming decoder run at 1 FPS. Decoder selection remains under `-vd`; e.g.
`-vd "avdec_h264 max-threads=1"` is unchanged by this work.

Flow control uses an adaptive byte window sized for frame size, desired rate and
observed ACK round-trip time, rather than a two-frame limit. Sustained RTT growth
reduces production, healthy feedback restores it, and missing ACKs permit bounded
recovery probes. The regular window is 128 KiB–4 MiB, with up to 12 MiB for
bounded recovery/large frames; flight records expire. TCP/WebSocket backpressure
and configured byte-rate caps still apply. The browser ACKs complete receipt,
before JPEG decode/render. The server relays one designated viewer's feedback;
per-viewer network adaptation is not implemented.

`getVideoTransportDebug` reports the byte window/in-flight bytes, ACK/baseline RTT,
pacing slowdown, target FPS, latest encode time/frame age and suppressed frame
count. Video headers include capture-to-encode, encode and encode-to-send times;
these are receiver-local measurements, not phone-to-browser latency.

## Development checks

`--fleetpost-test-source` emits synthetic JPEG/PCM without an AirPlay advertisement
or local window. `--fleetpost-test-peer IP` and `--fleetpost-test-device ID` select
its announcement. FleetPost's `TestSplitRealClients` integration uses this source
and the real HID executable in simulation mode to check routing, identification,
cloud-only reconnect, and cookie recovery. Real AirPlay/Bluetooth acceptance is
separate. `-DENABLE_FLEETPOST=OFF` builds the plain receiver.

Build regression tests with `-DBUILD_FLEETPOST_TESTS=ON`, then run
`ctest --test-dir build/fp --output-on-failure`. They cover deadline pacing,
150 ms feedback, congestion/recovery, silence, sampled changes and the actual
encoder worker retaining a final quiet-source frame. The server's optional
`TestResponsiveMedia` uses `FP_UXPLAY_BINARY=/absolute/path/to/uxplay` for a real
synthetic JPEG/PCM socket test with 150 ms delayed ACKs. Neither test sends input
to physical devices.
