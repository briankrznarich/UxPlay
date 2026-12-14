# SPDX-License-Identifier: GPL-3.0-or-later
# Shared setup implementation; compatible with the macOS system Bash 3.2.
setup_fail() { printf 'Setup: %s\n' "$*" >&2; exit 1; }

setup_help() {
  cat <<'HELP'
Usage: ./setup-macos.sh [options]
       ./setup-ubuntu.sh [options]

Install build/runtime dependencies and build the FleetPost-enabled UxPlay
receiver with multi-device support and external Bonjour/Avahi (--bind-lan).
Run as your normal user; Ubuntu requests sudo for packages and Avahi.
No FleetPost credentials are required. The receiver is not started or installed
as a service. macOS uses Homebrew; Ubuntu 24.04 or newer uses apt.

  --yes            Accept dependency installation prompts (including Homebrew
                   bootstrap and enabling Avahi on Ubuntu).
  --skip-deps      Build using existing dependencies; no package/service changes.
  --build-dir DIR  Output directory (default: PROJECT/build/fp).
                   Relative paths are relative to the project, not the shell.
  --jobs N         Parallel compiler jobs (default: 4).
  --help           Show this help without changing anything.

Setup reconfigures CMake from a fresh cache, preserving downloaded dependencies.
Supply a separate --build-dir to preserve a customized build configuration.
HELP
}

setup_confirm() {
  local answer
  if [ "$setup_yes" = 1 ]; then return 0; fi
  [ -t 0 ] || setup_fail 'Confirmation requires a terminal (ssh -t remotely), or use --yes.'
  while true; do
    read -r -p "$1 [y/N] " answer || return 1
    case "$answer" in
      y|Y|yes|YES) return 0 ;;
      ''|n|N|no|NO) return 1 ;;
      *) printf 'Please answer yes or no.\n' ;;
    esac
  done
}

setup_arguments() {
  setup_yes=0
  setup_skip_deps=0
  setup_jobs=4
  setup_build_dir="$project_dir/build/fp"
  while [ "$#" -gt 0 ]; do
    case "$1" in
      --help|-h) setup_help; exit 0 ;;
      --yes) setup_yes=1; shift ;;
      --skip-deps) setup_skip_deps=1; shift ;;
      --jobs|--build-dir)
        [ "$#" -ge 2 ] && [ -n "$2" ] || setup_fail "$1 needs a value."
        case "$2" in -*) setup_fail "$1 needs a value, not another option." ;; esac
        if [ "$1" = --jobs ]; then
          case "$2" in *[!0-9]*|'') setup_fail '--jobs must be a positive integer.' ;; esac
          [ "$2" -gt 0 ] 2>/dev/null || setup_fail '--jobs must be a positive integer.'
          setup_jobs=$2
        else
          case "$2" in /*) setup_build_dir=$2 ;; *) setup_build_dir="$project_dir/$2" ;; esac
        fi
        shift 2 ;;
      *) setup_fail "Unknown option: $1 (see --help)." ;;
    esac
  done
  [ "$(id -u)" != 0 ] || setup_fail 'Run as your normal user, without sudo; setup requests sudo where needed.'
  mkdir -p -- "$setup_build_dir"
  setup_build_dir=$(CDPATH= cd -- "$setup_build_dir" && pwd -P)
  [ ! -f "$setup_build_dir/CMakeLists.txt" ] || setup_fail 'Choose a build directory, not a source directory.'
  if [ -f "$setup_build_dir/CMakeCache.txt" ]; then
    local old_source
    old_source=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$setup_build_dir/CMakeCache.txt")
    [ "$old_source" = "$project_dir" ] || setup_fail 'This build directory belongs to another source tree. Choose another --build-dir.'
  fi
}

setup_find_brew() {
  local candidate
  if ! command -v brew >/dev/null 2>&1; then
    for candidate in /opt/homebrew/bin/brew /usr/local/bin/brew; do
      if [ -x "$candidate" ]; then export PATH="$(dirname "$candidate"):$PATH"; break; fi
    done
  fi
}

setup_macos() {
  [ "$(uname -s)" = Darwin ] || setup_fail 'Use setup-ubuntu.sh on Ubuntu.'
  if ! xcode-select -p >/dev/null 2>&1 || ! xcrun --find clang++ >/dev/null 2>&1; then
    if [ "$setup_skip_deps" = 0 ] && setup_confirm 'Install Apple Command Line Tools (opens the Apple installer)?'; then
      xcode-select --install
    fi
    setup_fail 'Finish installing Xcode Command Line Tools (xcode-select --install), then rerun setup. Over SSH, this may require access to the Mac desktop.'
  fi
  setup_find_brew
  if ! command -v brew >/dev/null 2>&1; then
    [ "$setup_skip_deps" = 0 ] || setup_fail 'Homebrew is required; install it or rerun without --skip-deps.'
    setup_confirm 'Download and run the official Homebrew installer from github.com/Homebrew/install?' || setup_fail 'Homebrew installation declined.'
    setup_brew_installer=$(mktemp "${TMPDIR:-/tmp/}uxplay-homebrew.XXXXXXXX")
    trap 'rm -f -- "$setup_brew_installer"' EXIT
    curl --fail --show-error --location --proto '=https' --tlsv1.2 \
      https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh -o "$setup_brew_installer"
    if [ "$setup_yes" = 1 ]; then NONINTERACTIVE=1 /bin/bash "$setup_brew_installer"; else /bin/bash "$setup_brew_installer"; fi
    rm -f -- "$setup_brew_installer"
    trap - EXIT
    setup_find_brew
  fi
  command -v brew >/dev/null || setup_fail 'Homebrew is not on PATH. Add it and rerun setup.'
  if [ "$setup_skip_deps" = 0 ]; then
    local package
    local missing=()
    for package in cmake pkgconf git openssl@3 libplist glib gstreamer; do
      if ! brew list --versions "$package" >/dev/null 2>&1; then missing+=("$package"); fi
    done
    if [ "${#missing[@]}" -gt 0 ]; then
      printf 'Missing Homebrew packages: %s\n' "${missing[*]}"
      setup_confirm 'Install these packages and their dependencies with brew?' || setup_fail 'Package installation declined.'
      brew install "${missing[@]}"
    fi
  fi
  local brew_prefix openssl_prefix
  brew_prefix=$(brew --prefix)
  openssl_prefix=$(brew --prefix openssl@3)
  export PATH="$brew_prefix/bin:$brew_prefix/sbin:$PATH"
  setup_pkg_config=$(command -v pkg-config) || setup_fail 'pkg-config is missing; install Homebrew pkgconf.'
  # Keep libcrypto/SSL, GLib and GStreamer on one dependency stack, even on Macs
  # with the official GStreamer framework or a second OpenSSL version installed.
  export PKG_CONFIG_PATH="$openssl_prefix/lib/pkgconfig:$brew_prefix/lib/pkgconfig:$brew_prefix/share/pkgconfig"
  setup_cmake_args+=("-DUXPLAY_PKG_CONFIG_PATH=$PKG_CONFIG_PATH"
    "-DCMAKE_PREFIX_PATH=$openssl_prefix;$brew_prefix"
    "-DOPENSSL_ROOT_DIR=$openssl_prefix" "-DNO_X11_DEPS=ON")
  setup_gst_inspect="$brew_prefix/bin/gst-inspect-1.0"
}

setup_require_ubuntu() {
  [ "$(uname -s)" = Linux ] && [ -r /etc/os-release ] || setup_fail 'Ubuntu 24.04 or newer is required.'
  local ID VERSION_ID
  source /etc/os-release
  [ "${ID:-}" = ubuntu ] && dpkg --compare-versions "${VERSION_ID:-0}" ge 24.04 || setup_fail 'Ubuntu 24.04 or newer is required.'
}

setup_ubuntu() {
  setup_require_ubuntu
  if [ "$setup_skip_deps" = 0 ]; then
    command -v sudo >/dev/null || setup_fail 'Install sudo and give this account sudo access, then rerun.'
    setup_confirm 'Enable Ubuntu Universe, install build/media packages, and enable the Avahi discovery service?' || setup_fail 'Package installation declined.'
    sudo apt-get update
    sudo apt-get install -y --no-install-recommends software-properties-common
    sudo add-apt-repository --yes universe
    sudo apt-get update
    sudo apt-get install -y --no-install-recommends \
      build-essential cmake pkg-config git ca-certificates \
      libssl-dev libplist-dev libglib2.0-dev libdbus-1-dev libx11-dev \
      libavahi-compat-libdnssd-dev avahi-daemon avahi-utils \
      libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
      gstreamer1.0-tools gstreamer1.0-plugins-base gstreamer1.0-plugins-good \
      gstreamer1.0-plugins-bad gstreamer1.0-libav gstreamer1.0-gl \
      gstreamer1.0-x gstreamer1.0-alsa gstreamer1.0-pulseaudio
    if command -v systemctl >/dev/null && [ -d /run/systemd/system ]; then
      sudo systemctl enable --now avahi-daemon.service
    else
      printf 'Avahi must be running for discovery. Start avahi-daemon using this host\047s service manager before running UxPlay.\n'
    fi
  fi
  setup_pkg_config=$(command -v pkg-config) || setup_fail 'pkg-config is missing; rerun without --skip-deps.'
  setup_gst_inspect=$(command -v gst-inspect-1.0) || setup_fail 'gst-inspect-1.0 is missing; rerun without --skip-deps.'
  setup_cmake_args+=("-DNO_X11_DEPS=OFF")
}

setup_build() {
  local program plugin
  for program in cmake make git; do command -v "$program" >/dev/null || setup_fail "$program is missing; rerun without --skip-deps."; done
  "$setup_pkg_config" --print-errors --exists 'openssl >= 1.1.1' libplist-2.0 \
    'gio-2.0 >= 2.52' gstreamer-1.0 gstreamer-sdp-1.0 gstreamer-video-1.0 gstreamer-app-1.0
  printf 'Checking GStreamer runtime plugins...\n'
  for plugin in h264parse avdec_h264 avdec_aac avdec_alac decodebin videoconvert \
      audioconvert audioresample appsrc appsink jpegenc fakesink autovideosink autoaudiosink; do
    "$setup_gst_inspect" "$plugin" >/dev/null || setup_fail "Missing GStreamer element $plugin. Repair the GStreamer installation, then rerun setup."
  done
  cmake --fresh -S "$project_dir" -B "$setup_build_dir" -G 'Unix Makefiles' \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo -DENABLE_FLEETPOST=ON -DENABLE_MULTIDEVICE=ON \
    -DUSE_DNS_SD=ON -DUSE_MDNS=OFF "-DPKG_CONFIG_EXECUTABLE=$setup_pkg_config" \
    "${setup_cmake_args[@]}"
  cmake --build "$setup_build_dir" --target uxplay --parallel "$setup_jobs"
  [ -x "$setup_build_dir/uxplay" ] || setup_fail 'The build did not produce an executable uxplay.'
  printf '\nBuilt: %s/uxplay\n' "$setup_build_dir"
  printf 'Inspect the wired LAN without starting a receiver:\n  %q --bind-lan --print-network\n' "$setup_build_dir/uxplay"
  printf 'Start with your downloaded FleetPost credentials:\n  %q --bind-lan -multi 40 --fleetpost-config /absolute/path/provider.json\n' "$setup_build_dir/uxplay"
  printf 'Without credentials, omit --fleetpost-config and its path. Use -vs fakesink -as 0 for no local video/audio output.\n'
  printf 'No receiver was started. Rerun setup after pulling updates; --skip-deps skips package and service changes.\n'
}

setup_main() {
  local platform=$1
  shift
  setup_cmake_args=()
  setup_arguments "$@"
  case "$platform" in macos) setup_macos ;; ubuntu) setup_ubuntu ;; *) setup_fail "Unsupported platform: $platform" ;; esac
  setup_build
}
