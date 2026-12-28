# Generator - Sega Genesis, Master System, Sega CD, and 32X Emulator

Generator is a Sega Genesis (Mega Drive) emulator with Master System, Sega CD,
Sega 32X, and Sega CD 32X support, featuring modern UI options, high-quality
upscaling, and accurate emulation.

![Generator GTK4](docs/screenshots/generator-gtk4.png)

## Quick Start

### Build with Meson

```bash
# Install dependencies (Arch Linux)
sudo pacman -S meson ninja cmake gtk4 gtkmm-4.0 libadwaita sdl3

# Install dependencies (Debian/Ubuntu)
sudo apt-get install meson ninja-build cmake libgtk-4-dev libgtkmm-4.0-dev libadwaita-1-dev libsdl3-dev

# Configure and build
meson setup build -Dui-backend=gtk4
meson compile -C build

# Run
./build/src/app/generator-gtk4 [rom-file.bin]
```

### NodalKit UI (macOS, or Linux without GTK)

[NodalKit](https://github.com/kidoz/nodalkit) is a C++23 GUI toolkit pulled in
as a Meson subproject (`subprojects/nodalkit.wrap`). Use Meson 1.11 or newer.
On Linux, install the [Wayland and font dependencies](INSTALL.md#nodalkit-backend)
alongside SDL3. On macOS this backend renders through Metal.

```bash
# macOS
brew install meson ninja cmake sdl3

# Linux
sudo pacman -S meson ninja cmake sdl3                     # Arch
sudo apt-get install meson ninja-build cmake libsdl3-dev  # Debian/Ubuntu

meson setup build -Dui-backend=nodalkit
meson compile -C build

./build/src/app/generator-nodalkit [rom-file.bin]
```

### Console UI (no GTK required)

```bash
# Minimal dependencies
sudo pacman -S meson ninja cmake sdl3  # Arch
sudo apt-get install meson ninja-build cmake libsdl3-dev  # Debian/Ubuntu

# Build console version
meson setup build -Dui-backend=console
meson compile -C build

# Run
./build/src/app/generator-console [rom-file.bin]
```

A `generator-headless` binary is built alongside any UI backend and is used
by the test/regression harness.

## Build Options

### UI Backends

- `gtk4` - Modern GTK4/libadwaita interface (recommended on Linux, default)
- `nodalkit` - NodalKit interface, built from a Meson subproject; the macOS backend
- `console` - SDL3-based lightweight interface

### Other Options

- `netplay` - Build Kaillera netplay and the GTK Netplay window (default `true`)
- `audio-rate` - Audio sample rate: `44100`, `48000`, or `96000` (default `48000`)
- `debug-32x-optimizations` - Selective optimization for 32X debug builds (default `false`)

### Z80 Emulator

Single C++23 backend: [kidoz/z80f](https://github.com/kidoz/z80f), pulled in
automatically as a Meson subproject (`subprojects/z80f.wrap`) and wired
through `src/z80/z80.cpp`. No build option to choose;
nothing to install.

### Build Examples

```bash
# GTK4 (recommended on Linux)
meson setup build -Dui-backend=gtk4

# NodalKit (macOS, or Linux without GTK)
meson setup build -Dui-backend=nodalkit

# Console (lightweight)
meson setup build -Dui-backend=console

# Release build (optimized)
meson setup build --buildtype=release -Dui-backend=gtk4
```

## Dependencies

### Required

- **Meson** >= 0.60.0
- **Ninja** build system
- **GCC** >= 13 or Clang >= 16 (C++23 support required)
- **SDL3** >= 3.0.0

### GTK4 Backend (recommended)

- GTK4 and gtkmm >= 4.10.0
- libadwaita >= 1.4.0

### Optional

- **CMake** - builds the bundled libchdr subproject when no system libchdr is installed
- **libchdr** >= 0.3.0 - system library for CHD disc loading
- **libjpeg** - for JPEG screenshot support

## Usage

```bash
# Run with ROM
./build/src/app/generator-gtk4 ~/roms/sonic.bin

# Run console version
./build/src/app/generator-console ~/roms/sonic.bin
```

### Keyboard Shortcuts (GTK4)

- `Ctrl+O` - Open ROM
- `Ctrl+L` - Load State
- `Ctrl+S` - Save State
- `Space` - Pause/Resume
- `Ctrl+,` - Preferences
- `Ctrl+Q` - Quit

To remap the emulated pads, open **Preferences → Input**. Choose **Settings
for** to switch between Master System and the shared Genesis / 32X / Sega CD
layout, then use **Configure** to select one player's keyboard or gamepad. The
Master System layout shows Button 1, Button 2, and player 1's console Pause;
the Genesis-family layout covers all twelve pad lines. Click a binding and
press its replacement; an already-used binding is refused (keyboard keys
cannot be shared between players, while each gamepad has its own map).
**Reset these bindings** restores the visible bindings for the selected player
and device. Gamepads use SDL's standard layout and can be connected or removed
while Generator runs; the first connected pad drives Player 1.

## Supported ROM Formats

- `.bin` - Raw binary ROM dumps
- `.smd` - Interleaved SMD format (auto-detected)
- `.gen` - Genesis ROM files
- `.md` / `.rom` - Raw ROM images using alternate extensions
- `.sms` - Sega Master System cartridge images
- `.32x` - Sega 32X cartridge images (requires master and slave SH-2 boot ROMs)
- `.cue` / `.chd` - Sega CD disc images (requires a 128 KiB Sega CD BIOS)

Sega CD CHD loading uses [libchdr](https://github.com/rtissera/libchdr), a
BSD-licensed reader for MAME's Compressed Hunks of Data format. Meson uses a
system libchdr 0.3.0 or newer when available, or builds the pinned 0.3.0
subproject with CMake. An offline build needs that dependency available locally.

The disc reader supports CHD CD images with CHTR/CHT2 track metadata and
`MODE1_RAW`, `MODE2_RAW`, and `AUDIO` tracks. It decodes sectors on demand,
caches one hunk, skips the file's four-frame track padding, preserves stored
and virtual pregaps and postgaps, and converts CD audio to the mixer's byte
order. These layout rules follow [MAME's CD implementation](https://github.com/mamedev/mame/blob/master/src/lib/util/cdrom.cpp).
Cooked tracks, legacy binary CHCD metadata, GD-ROMs, and images requiring a
parent CHD are rejected with an error. Disc identity hashes file content and
layout rather than its path; CUE/BIN conversion or CHD recompression may change
the identity.

In GTK4, open **Preferences → Firmware → Sega CD**, browse for a 128 KiB BIOS
file, and select the region matching that BIOS (Japan, North America, or
Europe). You can also type a path and click the apply button. Settings are
saved in the GTK4 configuration file and apply the next time you open a disc.
The Open dialog lists both `.cue` and `.chd` disc images.

For 32X games, open **Preferences → Firmware → Sega 32X** and select both the
master and slave SH-2 BIOS files. Paths are saved between sessions and used
the next time you open a 32X game. Only these two boot ROMs are used by the
current core; a separate 68000 BIOS is not required. The Open dialog includes
`.32x` files.

For faster 32X debugging, enable selective optimization in a debug build.
This keeps debug symbols and compiles the SH-2 and 32X code at `-O2` and the
68000 at `-Og`. The UI and remaining core stay at `-O0`. The 68000 setting
also affects Genesis and Sega CD games. Some optimized variables may be
unavailable in the debugger.

```bash
meson configure build -Ddebug-32x-optimizations=true
meson compile -C build
```

Set `-Ddebug-32x-optimizations=false` and rebuild to restore the default.
The option only applies to `--buildtype=debug`.

To optimize the whole application while keeping debug symbols, use a
separate build directory. This also optimizes the UI.

```bash
meson setup build-debug-opt --buildtype=debugoptimized -Dui-backend=gtk4 -Db_lto=true -Db_staticpic=false
meson compile -C build-debug-opt
```

For faster 32X playback on Linux, enable link-time optimization in a GTK4
release build.

```bash
meson setup build-32x --buildtype=release -Dui-backend=gtk4 -Db_lto=true -Db_staticpic=false
meson compile -C build-32x
./build-32x/src/app/generator-gtk4 'roms/Mortal Kombat II (Japan, USA) (En).32x'
```

Sega CD loading through the core API accepts the same BIOS and region:

```cpp
generator::MediaLoadOptions options;
options.sega_cd_firmware = generator::SegaCdFirmware{
    "/path/to/bios.bin", generator::SegaCdRegion::NorthAmerica};
auto result = core.load_media("/path/to/game.chd", options);
```

The NodalKit and console frontends do not expose BIOS selection; the headless
runner accepts 32X boot ROM options. Save states support Genesis, Master
System, Sega CD, and 32X systems, including Sega CD 32X, with per-ROM slots.
Sega CD 32X disc loading is available through the core API by setting
`MediaLoadOptions::attach_32x` and supplying the Sega CD BIOS plus both SH-2
boot ROMs.

## Battery saves and verification

Battery RAM is stored under the per-ROM directory in
`$XDG_DATA_HOME/generator/states` (default `~/.local/share/generator/states`).
A failed write leaves the cartridge loaded so the caller can retry
`EmulatorCore::unload_rom()` after fixing storage. Check its
`std::expected<void, StateError>` result before closing the core.
If an existing battery file cannot be read or has the wrong size, loading
stops. Back up the file before repairing it or moving it aside.

On shutdown, the interactive frontends offer a retry if the final battery
write fails. If the dialog cannot open, the error goes to stderr and the
process exits with a failure status. Headless runs also report write failures.

Genesis states include cartridge SRAM when present. Restoring a checkpoint
rewinds SRAM in memory. A later guest write or explicit `save_sram()` persists
it. Older states without the `CSRM` chunk leave current SRAM untouched. A
checkpoint made before the first frame preserves pending power-on for both
Genesis and Master System. Running states keep the existing v3 board layout.

See [verification](docs/verification.md) for cross-compiler comparisons,
sanitizer coverage and release inventories. See [SECURITY.md](SECURITY.md)
for private reporting guidance.

During a GTK netplay match, a failed input exchange freezes emulation.
Open Netplay and disconnect or reconnect to resume.

Run `just test-sanitize` for AddressSanitizer and UndefinedBehaviorSanitizer
coverage, including both UI workers. Run `just test-32x-builds` to compare
two debug builds with selective optimization off and on. Both recipes
require locally available dependencies. The comparison uses a synthetic
startup program and checks per-frame video, final image, audio and state.
Matching output alone cannot establish commercial game compatibility.

`scripts/record_32x_baseline.py` retains a hash manifest by default.
Use `--compare-binary` to run a second build, `--keep-artifacts` to keep
frames, audio and saves, or `--diagnostics` for logs, paths and build details.
`--include-patch` captures the combined tracked changes against HEAD, including
binary changes. Review optional files for private information before sharing.

## Features

- **Multiple Sega systems** - Genesis/Mega Drive, Master System, Sega CD, Sega 32X, and Sega CD 32X
- **Cycle-accurate core** - 68000, Z80, and dual SH-2 interpreters, dot-clock VDP, and crystal-exact scheduling
- **YM3438 + SN76489** - Accurate FM and PSG sound, with Sega CD CD-DA and 32X PWM audio
- **Save States** - Per-ROM save slots for every supported system
- **Battery Saves** - Battery-backed cartridge SRAM persistence
- **Netplay** - Kaillera online multiplayer with a GTK4 Netplay window
- **Input Remapping** - Keyboard and gamepad remapping in GTK4 **Preferences → Input**
- **xBRZ Upscaling** - High-quality pixel art upscaling (2x, 3x, 4x)
- **Scale2x/3x/4x** - Fast EPX-based upscaling algorithms
- **Multiple UI backends** - GTK4/libadwaita, NodalKit, and console frontends
- **Pure C++23** - No C translation units remain

## Architecture

### CPU Emulation

- **68000**: C++23 core in `src/m68k/`, integrated with the machine bus and
  master-clock scheduler
- **Z80**: [z80f](https://github.com/kidoz/z80f) (C++23) via Meson subproject,
  integrated through `src/z80/z80.cpp` for Genesis, Sega CD, and Master System
- **SH-2**: C++23 interpreter in `src/sh2/` with cache, FRT, DIVU, INTC, DMAC,
  and bus state controller, used by the Sega 32X subsystem in `src/x32/`

### Supported Systems

- **Genesis / Mega Drive**: 68000, Z80, dot-clock VDP, YM3438, and SN76489
- **Master System**: Z80, Mode 4 VDP, SN76489 PSG, cartridge mappers, and battery SRAM
- **Sega CD**: sub-68000, gate array, CDC/CDD, PCM, CD-DA, 1M/2M Word RAM, and CUE/BIN or CHD loading
- **Sega 32X**: dual SH-2 cores, 32X VDP, PWM audio, shared SDRAM, and DREQ bridge
- **Sega CD 32X**: combined Genesis, Sega CD, and 32X machine; disc loading through the core API

### Project Structure

```
generator/
├── include/generator/   # Public headers (EmulatorCore and the UI seam)
├── src/
│   ├── core/            # EmulatorCore, Machine, media and state helpers
│   ├── m68k/            # 68000 interpreter
│   ├── sh2/             # SH-2 interpreter and on-chip peripherals
│   ├── bus/             # 68000 address decode, ROM mirror, SRAM window
│   ├── z80/             # Z80 chip and its bus (z80f subproject)
│   ├── sms/             # Master System machine, VDP, bus, cartridge
│   ├── segacd/          # Sega CD devices, media, audio, and states
│   ├── x32/             # Sega 32X subsystem (SH-2s, VDP, PWM)
│   ├── vdp/             # VDP ports, raster timing, planes and sprites
│   ├── audio/           # YM3438 and SN76489
│   ├── video/           # Scanline presentation helpers
│   ├── platform/        # SDL3 audio output
│   ├── persist/         # AVI writer
│   ├── network/         # Kaillera library (built only with -Dnetplay=true)
│   ├── ui/              # gtkmm, nodalkit, console, headless
│   ├── xbrz/            # xBRZ upscaler
│   ├── data/            # Fonts, icons, and desktop entry
│   ├── util/            # Logging
│   └── app/             # Process entry point
└── meson.build
```

## Using Justfile

For convenience, a `justfile` is provided:

```bash
# Install just command runner
sudo pacman -S just  # Arch
sudo apt-get install just  # Debian/Ubuntu

# Build and run
just run-gtk4 /path/to/rom.bin
just run-console /path/to/rom.bin

# List all commands
just --list
```

## Authors

Aleksandr Pavlov <ckidoz@gmail.com>

See [AUTHORS.md](AUTHORS.md) for full attribution.

## License

Generator is licensed under the GPL-2.0-or-later license. See [LICENSE](LICENSE).
