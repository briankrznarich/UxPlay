# FleetPost client dependencies

- IXWebSocket, commit `2efe037c9cc96fd536774f17bdb5215161ee5087`: BSD 3-Clause, Machine Zone, Inc. The complete license is in its fetched `LICENSE.txt`.
- nlohmann/json 3.11.3: MIT, Niels Lohmann. The fetched single-header file carries its SPDX attribution.
- GStreamer and OpenSSL use the same installed platform libraries as the receiver/network build. Their distribution licenses apply.

Media capture/encoding and PCM helpers were adapted from the customer-owned
ControlFloor branch of this UxPlay fork under GPL-3.0-or-later. No web server,
Shortcuts orchestration or HID control code is included in this module.
