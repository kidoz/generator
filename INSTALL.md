# Installation Guide

## Quick Install

```bash
# Install dependencies (Arch Linux)
sudo pacman -S meson ninja cmake gtk4 gtkmm-4.0 libadwaita sdl3

# Install dependencies (Debian/Ubuntu)
sudo apt-get install meson ninja-build cmake libgtk-4-dev libgtkmm-4.0-dev libadwaita-1-dev libsdl3-dev

# Configure
meson setup build -Dui-backend=gtk4

# Build
meson compile -C build

# Install system-wide (optional)
sudo meson install -C build
```

## Dependencies

### Required

- **Meson** >= 0.60.0
- **Ninja** build system
- **GCC** >= 13 or Clang >= 16 with C++23 support
- **SDL3** >= 3.0.0

### GTK4 Backend

- **GTK4** and **gtkmm** >= 4.10.0
- **libadwaita** >= 1.4.0

### NodalKit Backend

The bundled NodalKit subproject requires Meson 1.11 or newer. On Linux it
uses Wayland, Wayland protocols, libxkbcommon, FreeType, Fontconfig, HarfBuzz
and GIO. On macOS it uses Metal. Both platforms use SDL3.

### Console Backend (minimal)

Only requires SDL3.

### Optional

- **libjpeg** - JPEG screenshot support
- **CMake** builds libchdr when a suitable system library is absent.

See [build verification](docs/verification.md) for offline builds and test commands.

## Build Options

### UI Backends

| Option | Description |
|--------|-------------|
| `gtk4` | Modern GTK4/libadwaita interface (recommended on Linux) |
| `nodalkit` | NodalKit interface built from a Meson subproject; the macOS backend |
| `console` | Lightweight SDL3-only interface |

## Configuration Examples

### GTK4 (recommended)

```bash
meson setup build -Dui-backend=gtk4
meson compile -C build
```

### Console (lightweight)

```bash
meson setup build -Dui-backend=console
meson compile -C build
```

### Release build (optimized)

```bash
meson setup build --buildtype=release -Dui-backend=gtk4
meson compile -C build
```

### Debug build

```bash
meson setup build --buildtype=debug -Dui-backend=gtk4
meson compile -C build
```

## Reconfiguring

To change build options after initial configuration:

```bash
# Reconfigure without wiping
meson setup --reconfigure build -Dui-backend=console

# Or wipe and reconfigure
meson setup --wipe build -Dui-backend=console
```

## Using Justfile

For convenience, a `justfile` is provided:

```bash
# Install just command runner
sudo pacman -S just  # Arch
sudo apt-get install just  # Debian/Ubuntu

# Build and run
just run-gtk4 /path/to/rom.bin
just run-nodalkit /path/to/rom.bin
just run-console /path/to/rom.bin

# List all commands
just --list
```

## Uninstalling

```bash
sudo ninja -C build uninstall
```

## Troubleshooting

### "gtk4 not found"

Install GTK4 development files, or use a backend that does not need it:

```bash
meson setup build -Dui-backend=nodalkit
meson setup build -Dui-backend=console
```

GTK4 is not a practical dependency on macOS; use `-Dui-backend=nodalkit` there.

### Build warnings about optimizations

Build with release mode for optimal performance:

```bash
meson setup build --buildtype=release
```
