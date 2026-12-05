# chiaki-ctl

A terminal-only fork of [chiaki-ng](https://github.com/chiaki-ng/chiaki-ng) that turns a controller on your computer (e.g. a DualShock 4) into a **DualSense for your PS5** over Remote Play. **No video is streamed**; game audio can play on the computer.

Everything else from chiaki-ng (Qt GUI, video decoding, mic, internet/PSN remote play, Android, Switch, Steam Deck) has been removed. What's left is LAN pairing, the Remote Play session protocol, and controller and audio forwarding.

## What it does

- **Pairing**: PSN sign-in (to get your account id), console discovery, PIN registration, wake from rest mode.
- **Controller**: buttons, analog triggers, sticks, touchpad (two fingers), gyro and accelerometer (motion controls), lightbar color from games, rumble. DualSense haptics are converted into DualShock 4 rumble.
- **Audio**: the console's game audio, decoded with Opus and played through the system output (optional).
- **Settings**: per-stick deadzones, outer deadzone, sensitivity, response curve, axis inversion, stick swap, trigger deadzone or digital triggers, full button remapping, a PS-button combo (for when macOS grabs the PS button), a quit combo, and rumble strength.

## Windows (recommended over WSL)

Run the **native Windows build**, not a WSL build. WSL can't see Bluetooth controllers at all; USB needs `usbipd` passthrough. Its audio also goes through WSLg's RDP bridge, which adds latency and can only reach the Windows default device. The native `.exe` reads the DualShock 4 directly over Bluetooth or USB and plays audio straight to your interface (e.g. a Focusrite) through WASAPI.

**Get it:** download the `chiaki-ctl-windows-x64` artifact from the repo's Actions tab (build workflow). It contains `chiaki-ctl.exe` plus its DLLs, so just unzip it anywhere.

**Or build it** in an [MSYS2](https://www.msys2.org/) **UCRT64** shell:

```bash
pacman -S --needed git mingw-w64-ucrt-x86_64-{toolchain,cmake,ninja,pkgconf,SDL2,opus,openssl,curl}
git clone --recurse-submodules -b controller-cli https://github.com/TrmnlLad/chiaki-ng chiaki-ctl
cd chiaki-ctl && ./scripts/build-windows-msys2.sh     # -> dist/chiaki-ctl/chiaki-ctl.exe
```

Windows notes:

- **Firewall:** the first time you run `discover` or `play`, allow chiaki-ctl on **Private networks**. Otherwise console replies are blocked.
- **Focusrite / audio interface:**
  - `chiaki-ctl audio-devices` lists the outputs. Set `device = Focusrite` (any part of the name) under `[audio]` in `config.ini`.
  - Console audio is 48 kHz stereo. If the interface runs at 44.1 kHz it is resampled automatically, but setting Focusrite Control to 48 kHz avoids that.
  - Playback uses WASAPI shared mode, so other apps keep working. Unplugging or sleeping the interface pauses audio, and it resumes when the interface comes back.
  - If you hear crackles on a busy PC, raise `prefill_ms` (e.g. 50) and `buffer_samples` (e.g. 960).
- **Controller:**
  - Pair the DS4 in Windows Bluetooth settings (hold PS + Share until the light bar flashes), or use USB.
  - Close **DS4Windows** and disable **HidHide**, which would hide the pad.
  - Steam can stay open.
- **Files:** `%APPDATA%\chiaki-ctl\config.ini` and `hosts.ini`.

## Build (macOS / Linux)

```bash
brew install cmake opus openssl@3 sdl2          # Linux: apt install cmake libsdl2-dev libopus-dev libssl-dev libcurl4-openssl-dev
git submodule update --init
cmake -S . -B build -DCMAKE_PREFIX_PATH="$(brew --prefix);$(brew --prefix openssl@3)"
cmake --build build -j
./build/cli/chiaki-ctl --help
```

The protobuf sources (`lib/protobuf/takion.pb.c/h`) are pre-generated, so no protoc is needed.

On macOS, if `xcode-select -p` points at a path with a space in it, prefix the cmake commands with `DEVELOPER_DIR=/Library/Developer/CommandLineTools`.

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
chiaki-ctl audio-devices         # list audio outputs; set [audio] device = Focusrite
chiaki-ctl controllers test      # live view of exactly what the console will receive
chiaki-ctl play --wake           # wake the console if needed, connect, go
chiaki-ctl play --no-audio       # controller only
```

End the session with Ctrl+C or with your `quit_combo`.

Only one Remote Play client can be connected to a console at a time.

## Files

`~/.config/chiaki-ctl/` on macOS and Linux, `%APPDATA%\chiaki-ctl\` on Windows (override with `CHIAKI_CTL_DIR`):

- `config.ini`: your settings. You edit it and the tool never rewrites it.
- `hosts.ini`: PSN account id and registered consoles with their keys (mode 0600). The tool manages this file.

## Example config

```ini
[audio]
device = Focusrite
prefill_ms = 30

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
