# Initial UxPlay setup

Run the matching script from this checkout, as the normal account that will run
UxPlay. Use `ssh -t user@host` when setting up a remote machine interactively.

```sh
./setup-macos.sh       # Homebrew + Xcode Command Line Tools
./setup-ubuntu.sh      # Ubuntu 24.04 or newer
```

Both scripts install build and runtime dependencies, check the essential
GStreamer plugins, and build **`build/fp/uxplay`** with FleetPost, multi-device
support and external Bonjour/Avahi enabled. `--bind-lan` is supported by this
build. Internet access is needed for packages and CMake's pinned IXWebSocket and
JSON downloads. No FleetPost credentials are needed to build. The scripts do not
start UxPlay, install a receiver startup service, or change network/firewall settings.

## macOS

The script offers to install missing Apple Command Line Tools and Homebrew, then
uses `brew install` for missing formulae: **cmake, pkgconf, git, openssl@3,
libplist, glib and gstreamer**. Homebrew installs their transitive dependencies.
It uses the combined [Homebrew GStreamer formula](https://formulae.brew.sh/formula/gstreamer),
including the decoder/plugin packages previously provided as separate formulae.
Existing packages are reused; the script does not run a general `brew upgrade`.
If an installed package is too old or broken, upgrade/reinstall that package and
rerun setup.

If Apple tools are missing, finish Apple's installer and rerun the script; this
may require desktop access when connected over SSH. Homebrew follows its own
[current macOS support requirements](https://docs.brew.sh/Installation).
Homebrew is located on PATH or in its standard Apple Silicon/Intel locations.

The build explicitly selects Homebrew's OpenSSL 3, GLib and GStreamer, even when
the official GStreamer framework is also installed. It does not modify your shell
startup files or the other GStreamer installation. Bonjour comes with macOS.

## Ubuntu

The script asks before using sudo to enable Universe and install the compiler,
CMake, Git, pkg-config, TLS certificates, OpenSSL, libplist, GLib, D-Bus, X11,
Avahi and GStreamer development packages. Runtime packages include GStreamer
base/good/bad plugins, libav, GL, X11, ALSA and PulseAudio support and inspection
tools. Software H.264 and AAC/ALAC decoders are checked, so a separate GPU driver
is not required for initial startup.

External DNS-SD uses
[Avahi's Bonjour compatibility library](https://packages.ubuntu.com/noble/libavahi-compat-libdnssd-dev).
Package installation may start Avahi; setup also enables/starts `avahi-daemon`
on systemd hosts after the installation prompt is accepted. Its existing
configuration is preserved. On other init systems, setup prints a reminder to
start Avahi manually. This is the discovery service; UxPlay itself is not started.

## Options and rebuilding

```sh
./setup-macos.sh --yes                     # Accept installation prompts
./setup-ubuntu.sh --yes --jobs 4
./setup-macos.sh --skip-deps               # Rebuild; no package/service changes
./setup-ubuntu.sh --build-dir build/lab --jobs 2
```

Build paths may be absolute; relative paths are resolved against the checkout.
Setup uses a fresh CMake cache so stale framework paths or disabled FleetPost
settings cannot silently carry over. Downloaded dependencies remain in the build
directory. Use a separate `--build-dir` to preserve a customized CMake setup.
The scripts reject a cache belonging to a different source tree. For a normal
incremental build after setup, use `cmake --build build/fp --parallel 4`.

`--yes` also approves Homebrew bootstrap and Ubuntu Avahi setup. It cannot finish
Apple's interactive Command Line Tools installer or supply a sudo password.
`--skip-deps` still checks the available build tools and runtime plugins.

## First run

Inspect the wired address without starting AirPlay or contacting FleetPost:

```sh
./build/fp/uxplay --bind-lan --print-network
```

Start a receiver with up to 40 active peers:

```sh
./build/fp/uxplay --bind-lan -multi 40 -vs fakesink -as 0
```

`-vs fakesink -as 0` suppresses local video/audio output; omit those options if
you want local playback. To connect FleetPost, download the provider JSON and add
`--fleetpost-config /absolute/path/provider.json`. Keep it outside version control
in a private writable location: UxPlay writes its installation/session files next
to it. See [FleetPost setup](docs/FLEETPOST.md) and
[LAN binding](MULTIDEVICE.md#ipv4-on-a-selected-interface).

No phone LAN is required during setup/build. At runtime, `--bind-lan` selects one
active private Ethernet IPv4, including a DHCP address. An absent/ambiguous LAN
produces an explanation; use `-bind IP|IFACE` for an explicit choice. Restart
UxPlay after an address change. If a firewall filters the phone LAN, allow mDNS
and AirPlay's control/media traffic from that subnet; media ports are dynamic.

Installer regression checks (mock package managers; no system changes):

```sh
python3 -B -m unittest discover -s scripts/tests
```
