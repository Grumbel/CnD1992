<!--
SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
SPDX-License-Identifier: GPL-3.0-or-later
-->

# Headsets

`carndriver --vr ../game/CarDrive` shows the race on a headset, through OpenXR. The
world surrounds the driver, each eye sees it from its own place, and the head can turn
and move up to half a metre. The game itself does not notice.

It needs the OpenXR loader at build time (CMake prints `OpenXR (--vr): ON`; the Nix
package and shell have it) and a running runtime that supports OpenGL, such as SteamVR,
Monado or WiVRn. Keyboard, joystick and gamepad work as before, and the window needs
the focus. It shows the middle of the left eye's picture. Nothing is recentered at the
start. **Ctrl+R** makes the place and direction of the head those of the seat.

## What is where

| Part | Place |
| --- | --- |
| World | around the game's camera, in its size: one unit is 1/8 m |
| Sky, clouds, panorama | infinitely far away |
| Trees and other flat pictures | upright in the world and facing the head |
| Dashboard (F1) | 0.8 m ahead, covering the same part of the view as in the original; its outer columns go on to the back at the sides, above a dark floor |
| Texts, map (without the dashboard) | 1.5 m ahead, moved closer to the middle |
| Magazine and other full-screen pictures | on a screen 2 m ahead |

The size of the unit: the camera covers 494 of its own units per second at 69 miles
per hour, so these are 1/16 m, and things on the ground only stay in place if a unit
of the engine's vertices is two of them. That makes the car 2 m wide and puts the
driver's eyes 1.3 m above the road.

## How the engine looks around

It leaves out what its camera does not see. So `SceneCapture` turns the camera's axes
with the head before the engine uses them (2E35:01EF), and widens the lens (2E35:037A)
to what both eyes see and 17 degrees more, for how far the head turns until the picture
is there. Then it turns the captured vertices back to the axes of the game's camera.

The headset has a thread of its own, which draws the newest scene as often as the
headset wants, for where the head will be then. The world moves as often as the game
computes a picture. That is 26 times per second at 20000 instructions per millisecond and
70 times at 60000, the most that the display it expects can show. `--vr` therefore
starts with 60000; `--cycles` changes it.

SteamVR only takes GLX contexts, so `--vr` prefers X11 (XWayland); `SDL_VIDEO_DRIVER`
overrides that. SteamVR also looks for libuuid, libGL, libEGL and the Vulkan loader by
name, which fails on NixOS. The port loads them first, from the search path that the
Nix package gives it.

## Without a headset

`--vr-head YAW,PITCH,ROLL[,MM[,FOV]]` holds the head still and shows both eyes side by
side. It works with `--headless` and `--view`:

```sh
build/carndriver --headless --run-ms 12100 --key 2500:Escape --key 8000:Up:4000 \
  --vr-head -90,0,0 --view 12000:left.png ../game/CarDrive
```

For the session itself, Monado has a simulated headset:

```sh
sleep 1000 | XRT_COMPOSITOR_NULL=1 monado-service &
XR_RUNTIME_JSON=.../share/openxr/1/openxr_monado.json build/carndriver --vr ../game/CarDrive
```

## Open

- Not yet tried on a real headset: sizes, distances and comfort.
- The game's camera moves in steps of 1/16 m.
- Controllers of the headset.
