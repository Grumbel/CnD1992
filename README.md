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

## Controls

Gamepads work without calibrating in the game. Non-gamepad joysticks still use the
legacy gameport (`201h`). `--joystick NAME` selects a device by name, or `none` to
disable it.

| Gamepad | Action |
| --- | --- |
| Left stick X | Steer (analog) |
| Right / left trigger | Gas / brake (analog) |
| Right / left bumper | Shift up / down (`A` / `Z`) |
| D-pad | Arrow keys (menu navigation) |
| A / B | Confirm or restart (`Enter`) / views menu or back (`Esc`) |
| X | Instant replay (`R`) |
| Y | Cycle views (`F3`, `F7`, `F8`, `F5`, `F1`) |
| Start / Back | Pause (`P`) / full screen toggle (`L`) |
| Left stick click | End offroad (`Q`) |

Key controls from the game's built-in help (`H` or `?`):

| Action | Keys |
| --- | --- |
| Steer, gas, brake | Arrow keys (`Shift`+arrows for full lock) |
| Shift up / down | `A` / `Z` (some events disable auto-shifting) |
| Brake (keyboard) / center wheel (mouse) / end replay | `Space` |
| End offroad | `Q` |
| Pause / restart event / views menu | `P` / `Enter` / `Esc` |
| Views | `F1`–`F12` (`F1`–`F3` driver, `F4` above, `F5` nearest, `F6` finish, `F7` chase, `F8` heli, `F9` external, `F10` blimp, `F11` split, `F12` drop) |
| Pan / center pan / zoom view | `Alt`+arrows / `Alt`+Pad `5` / `<` `>` |
| Raise / lower eye | `T` / `G` |
| Full screen view toggle | `L` |
| Zoom map | `Shift`+`<` `>` |
| Instant / full replay (fast / slow) | `R` / `Shift`+`R` (`F` / `S`) |
| Menus | `Shift`+`T` tracks, `Shift`+`C` cars, `Shift`+`V` views, `Shift`+`D` detail, `Shift`+`S` setup, `Shift`+`M` magazine, `Ctrl`+`L` laps |
| Quit | `Ctrl`+`Q` |

The game has no handbrake, clutch, horn or boost.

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
