# Goliath

A compatibility client for [BlissOS](https://github.com/Lowena-Cove/BlissOS) that also runs
stand-alone. It identifies an app, picks a compatibility layer, gives it its own prefix
(the Proton model) and launches it.

## Build

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

Needs a C99 compiler and CMake. SDL2 builds the libretro frontend; Python 3 with Tk runs the GUI.
`cmake --install build` installs `goliath`, `goliath-retro`, the GUI and `defaults.ini`.

## Use

```sh
goliath doctor                      # what is installed
goliath identify setup.exe
goliath run setup.exe -- /silent
goliath core install snes && goliath run game.sfc
goliath app add game.exe "My Game"  # menu entry: launches like a native app
goliath app associate               # open foreign files with a double click (Linux/BSD)
goliath gui
```

## What runs where

| App | Linux | Windows | macOS | BSD | BlissOS |
|---|---|---|---|---|---|
| Windows | Wine / Proton | native | Wine | Wine | no |
| Linux | native (qemu-user for other CPUs) | WSL | VM | linuxulator | no |
| BSD | VM | VM | VM | native | no |
| Android | Android Translation Layer | WSL | VM (not automated) | VM (not automated) | no |
| macOS | Darling | WSL | native | no | no |
| iOS | touchHLE | touchHLE / ipaSim | touchHLE | no | no |
| Console ROMs | goliath-retro / RetroArch | same | same | same | no |
| `.bat`, shell scripts | wine / sh | wine / WSL | wine / sh | wine / sh | BlissOS shell |

Limits set by the underlying projects: ATL and Darling run only part of their platforms' apps,
touchHLE runs early 32-bit iPhone OS apps, ipaSim only simple apps. Goliath does not include
them; install each yourself or with `goliath backend install`. The `build` recipes for source
installs follow upstream documentation and have not been run by Goliath's tests. BlissOS runs i386 Linux and
FreeBSD ELF programs with its own loader; it has no layer for Windows, Android or Apple
binaries.

## Customising

Nothing is compiled in. Routes, backends, console cores, file extensions, VM images, key
bindings and the core download site all live in [`data/defaults.ini`](data/defaults.ini).
Override any key in `/etc/goliath/goliath.ini` or your own file (`goliath config` prints it).

Use a fork or an alternative by pasting its URL (git, release archive or local folder):

```sh
goliath backend add mywine windows https://github.com/you/wine.git
goliath backend set mywine 'build+=./configure --enable-win64 --prefix="$GOL_ROOT"' \
    'build+=make -j"$GOL_JOBS" && make install'
goliath backend install mywine      # asks first: this runs code from that source
goliath backend use windows mywine
```

The GUI's "Compatibility layers" tab does the same. Per app: `goliath pin app.exe proton-ge`.

## Layout

- `core/`, `include/`: freestanding C99 core (no libc), shared with the BlissOS kernel
- `app/`: the CLI; `retro/`: libretro frontend; `gui/`: desktop client
- `modules/`: submodules of the upstream layers, for building them yourself
  (`git submodule update --init modules/<name>`; not needed to build Goliath)
- `third_party/libretro.h`: MIT, from libretro-common
