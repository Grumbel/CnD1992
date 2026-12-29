<!--
SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
SPDX-License-Identifier: GPL-3.0-or-later
-->

# Car & Driver

Linux port of *Car & Driver* (Electronic Arts, 1992). It runs the original
program on an emulated 386 in real mode. DOS, the BIOS, expanded memory and the
PC hardware are host code and SDL3. The 3D view of the race is drawn with OpenGL 3.3
at the resolution of the window, and shows more to the sides in a wide one. The
instruments, map and menus stay the original's. `--original` turns this off.

`--vr` shows the race on a headset through OpenXR, see [docs/vr.md](docs/vr.md).

The game files are not part of this repository. Unpack them somewhere, and pass the
directory that contains `C&D.EXE`:

```sh
nix run . -- ../game/CarDrive
nix run . -- --help
```

The game directory is never changed. Settings, records and replays go to
`$XDG_STATE_HOME/carndriver`.

## The original for comparison

```sh
nix run .#carndriver-dosbox -- ../game/CarDrive
```

This runs the game in DOSBox-X. It writes into the directory it is given.

## Development

```sh
nix develop
cmake -G Ninja -S . -B build && cmake --build build && ctest --test-dir build
```

`tests/cpu_tests.cpp` compares the interpreter with
[Unicorn](https://www.unicorn-engine.org), one random instruction at a time. Only the
test uses it.

`--headless` runs without a window and as fast as possible, for testing:

```sh
build/carndriver --headless --run-ms 13000 --key 6000:Escape --screenshot 12000:race.png \
  --view 12000:opengl.png ../game/CarDrive
```

`--screenshot` writes what the game drew and `--view` what the window would show, so
the two can be compared. `--view` needs a display, for which Xvfb will do.

See [docs/findings.md](docs/findings.md) for how the game works.

## License

GPL-3.0-or-later. The game is not part of this project and belongs to its owners.
