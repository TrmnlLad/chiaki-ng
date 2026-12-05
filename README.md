# chiaki-ctl

A terminal-only fork of [chiaki-ng](https://github.com/chiaki-ng/chiaki-ng) that turns a controller on your computer (e.g. a DualShock 4) into a **DualSense for your PS5** over Remote Play. **No video is streamed**; game audio can play on the computer.

Everything else from chiaki-ng (Qt GUI, video decoding, mic, internet/PSN remote play, Android, Switch, Steam Deck) has been removed. What's left is LAN pairing, the Remote Play session protocol, and controller and audio forwarding.

## What it does

- **Pairing**: PSN sign-in (to get your account id), console discovery, PIN registration, wake from rest mode.
- **Controller**: buttons, analog triggers, sticks, touchpad (two fingers), gyro and accelerometer (motion controls), lightbar color from games, rumble. DualSense haptics are converted into DualShock 4 rumble.
- **Audio**: the console's game audio, decoded with Opus and played through the system output (optional).
- **Settings**: per-stick deadzones, outer deadzone, sensitivity, response curve, axis inversion, stick swap, trigger deadzone or digital triggers, full button remapping, a PS-button combo (for when macOS grabs the PS button), a quit combo, and rumble strength.

## Build (macOS)

```bash
brew install cmake opus openssl@3 sdl2
git submodule update --init
cmake -S . -B build -DCMAKE_PREFIX_PATH="$(brew --prefix);$(brew --prefix openssl@3)"
cmake --build build -j
./build/cli/chiaki-ctl --help
```

libcurl comes from macOS. The protobuf sources (`lib/protobuf/takion.pb.c/h`) are pre-generated, so no protoc is needed.

If `xcode-select -p` points at a path with a space in it, prefix the cmake commands with `DEVELOPER_DIR=/Library/Developer/CommandLineTools`.

## Setup (once)

```bash
chiaki-ctl login                 # sign in to PSN in the browser, paste the redirect URL back
chiaki-ctl discover              # find the console's IP
# PS5: Settings > System > Remote Play > Pair Device  -> shows an 8-digit code
chiaki-ctl register --host 192.168.0.21 --pin 12345678
chiaki-ctl config --init         # optional: write config.ini with every setting explained
```

## Play

```bash
chiaki-ctl controllers           # check the controller is seen (gyro/touchpad/rumble)
chiaki-ctl controllers test      # live view of exactly what the console will receive
chiaki-ctl play --wake           # wake the console if needed, connect, go
chiaki-ctl play --no-audio       # controller only
```

End the session with Ctrl+C or with your `quit_combo`.

Only one Remote Play client can be connected to a console at a time.

## Files

`~/.config/chiaki-ctl/` (override with `$CHIAKI_CTL_DIR`):

- `config.ini`: your settings. You edit it and the tool never rewrites it.
- `hosts.ini`: PSN account id and registered consoles with their keys (mode 0600). The tool manages this file.

## Example config

```ini
[controls]
deadzone_left = 0.12      # fixes stick drift
curve_right = 1.5         # finer aim near center
trigger_deadzone = 0.05
haptics_rumble = strong
ps_combo = l3+r3

[remap]
cross = circle
circle = cross
```

## License

AGPL-3.0, same as chiaki-ng. See `COPYING` and `LICENSES/`.
