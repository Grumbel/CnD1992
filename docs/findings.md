<!--
SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
SPDX-License-Identifier: GPL-3.0-or-later
-->

# How Car & Driver works

`C&D.EXE` (196645 bytes) is a packed real-mode program, written in 286 assembly
language. Addresses here are segment:offset relative to the unpacked image, which DOS
loads 16 paragraphs behind the PSP.

| What | Where |
| --- | --- |
| Entry after unpacking | 0000:05F0 |
| Data segment, also the stack | 77AB |
| Keyboard handler (INT 9) | 0000:B38E |
| Timer handler (INT 8), 256 Hz (divisor 1235h) | 0000:B59D |
| Expanded memory (INT 67h) | 0000:B6FC to B854 |
| Detection of SVGA cards | 0000:B857 to BBD3 |
| Main loop of the race | 0000:016C |
| Panorama on the horizon | 0000:8AF7 |
| 3D engine, one picture | 2E35:0022 to 01EE, data segment 12B5 |
| Rasterizer | 6D06, data segment 5D61 |

- Command line: `-a` AdLib, `-r` Roland, `-16` 16-color magazine.
- The magazine uses VESA mode 101h (640x480 with 256 colors) and calls the
  bank-switching function of the mode information directly, not through INT 10h.
- Driving uses the unchained 256-color mode with 320x400 pixels.
- With less than the memory it wants, it puts data into expanded memory, for which it
  looks for `EMMXXXX0` at the segment of INT 67h. It maps pages with functions 44h
  and 50h.

## The 3D engine

It interprets display lists. The low byte of a word is the operation, an offset into
the table of handlers at 12B5:1F60, and its operands follow. For each picture it draws
the ground and sky, a gradient above the horizon, the panorama, clouds, the terrain,
and then the objects, sorted from back to front. There is no depth buffer.

Coordinates for the eye have x to the right, y up and z forward. They are 16 bits wide
and scaled so that the edges of the view are at |x| = z and |y| = z: the factors for x,
y and z are at 12B5:1F44, as fractions of 32768. An object's coordinates are shifted
left by the byte at 12B5:0000 to use all 16 bits, and count in units of 2^n with n
at 12B5:2120. Points of the world (operations 20 and 5A) have a shift of their own.
The object's vertices are at 12B5:00B8, 8 bytes each: x, y, z, a byte of flags for the
edges they are beyond, a byte with the shade.

| Drawing | Handler in 2E35 |
| --- | --- |
| Polygon, clipped if necessary (7E, 74, 76) | 1F8E |
| Polygon known to be in sight (E4, DA, DC) | 435E |
| Thick line, as a polygon (9C, 80) | 1FC6, 43C5 |
| Line (96, 72, FC, D8) | 1990, 485C |
| Point (08), disc (3A) | 1941, 18C3 |
| Sprite that turns with the picture (A4), on four vertices (36) | 6C75, or 6C86 without clipping |
| Upright sprite (BE; A4 on tracks that have no turning ones) | 3D0A, 3E83 |
| Color from the table of materials (BC, 5C) | 28CA |
| Polygons are convex (44), of any shape (40), shaded (AC) | 2A77, 2A8C, 2A4E |

A material is an entry in a table at 5D61:0DEC, with the palette color in the high
byte. Material C8, the shadow, covers every other pixel. Shaded polygons interpolate
palette colors from the material's on. Sprites are palette pictures of up to 256
columns without gaps, in which color 255 is transparent.

The panorama has 35 pictures, listed at 77AB:AEF2, clockwise from the z axis. The game
sets them next to each other along a straight line.

## OpenGL

`SceneCapture` watches these handlers and keeps the vertices as they are before
clipping, without the factors for the edges of the view. `GlView` draws them in the same
order. While the engine is at work, `Vga` marks what is written to graphics memory; all
pixels without the mark cover the scene. The game changes pages at 6D06:0DA9, and then
the scene it has just drawn is the one on display.

For a window wider than 4:3, `SceneCapture` lowers the factor for x once the engine has
computed it (2E35:037A). The engine then keeps what lies further to the sides.

The camera's position (12B5:1EEA, 1EEE, 1EF2; 32 bits each) counts in 1/16 m, the
vertices in 1/8 m. The matrix at 12B5:0084 has the world's x, y and z axes as the eye
sees them, in rows; at 2E35:01EF it is complete, and everything that depends on the
direction of the view is computed after that.

## Analog input

The game's gameport routine (`0000:B1D1`) reads up to four axes from port `201h`.
During live driving (skipped during replay when `77AB:3850` is non-zero), the physics
reads:

| Variable | Meaning |
| --- | --- |
| `77AB:8BD8` | Steering; high byte is signed `-127..127` (left negative) |
| `77AB:8BDC` | Keyboard throttle ramp (`0..7FFFh`) |
| `77AB:8BDE` | Gas/brake input (`-7FFFh..7FFFh`, brake negative) |
| `77AB:8BE7` | Start-line brake flag, cleared once throttle is applied with non-zero `8BDC` |
| `77AB:18CC` | Steering mode (`3` = joystick absolute, no keyboard auto-center) |

At `0000:E373` the game ramps `8BDC` from `8BDE`, and at `0000:E3C0` it combines the
two into the effective gas/brake value at `77AB:8BDA` (negative bypasses the ramp).
`AnalogInput` writes gamepad steering and `gas - brake` at `0000:E373` and clears
`8BDC` at `0000:E3C0` while a stick or trigger is active, so steady partial throttle
does not ramp up to full. When the gamepad rests at zero, keyboard input is left alone.
