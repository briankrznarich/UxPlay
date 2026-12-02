# Build and run the FleetPost client

Run from the UxPlay repository, using the existing UxPlay build dependencies.

## Build

```sh
git switch fp
cmake -S . -B build/fp -DENABLE_FLEETPOST=ON
cmake --build build/fp -j6
```

## Run

Download credentials from FleetPost's **Devices → Providers and sites** first.

```sh
./build/fp/uxplay -multi 4 \
  --fleetpost-config "$HOME/Downloads/Brian-s-Laptop.json" \
  -n "ControlFloor AirPlay" -nh -vsync no
```

Use **`build/fp/uxplay`** and **`--fleetpost-config`** (two hyphens).
Then select **ControlFloor AirPlay** in the phone's Screen Mirroring menu.
Stop UxPlay with Ctrl-C. Rebuild with the build commands above after updating `fp`.

The `Using gst_macos_main wrapper…` line is a normal macOS startup message;
it appears before command-line parsing and does not indicate a successful
FleetPost connection. Connection messages follow when a phone connects.

See [FleetPost client details](docs/FLEETPOST.md) for site assignment, identity
files and protocol behavior.
