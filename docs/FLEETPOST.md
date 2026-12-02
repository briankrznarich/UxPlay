# FleetPost media client (`fp`)

This branch starts from the multidevice receiver, merged with upstream through
`dcbeb07` (2026-12-02 checkout). The `controlfloor` branch is unchanged.

## Build and connect

```sh
cmake -S . -B build/fp -DENABLE_FLEETPOST=ON
cmake --build build/fp -j6
./build/fp/uxplay -multi 16 --fleetpost-config /absolute/path/studio.json
```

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

## Development checks

`--fleetpost-test-source` emits synthetic JPEG/PCM without an AirPlay advertisement
or local window. `--fleetpost-test-peer IP` and `--fleetpost-test-device ID` select
its announcement. FleetPost's `TestSplitRealClients` integration uses this source
and the real HID executable in simulation mode to check routing, identification,
cloud-only reconnect, and cookie recovery. Real AirPlay/Bluetooth acceptance is
separate. `-DENABLE_FLEETPOST=OFF` builds the plain receiver.
