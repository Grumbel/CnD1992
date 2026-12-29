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

- Command line: `-a` AdLib, `-r` Roland, `-16` 16-color magazine.
- The magazine uses VESA mode 101h (640x480 with 256 colors) and calls the
  bank-switching function of the mode information directly, not through INT 10h.
- Driving uses the unchained 256-color mode with 320x400 pixels.
- With less than the memory it wants, it puts data into expanded memory, for which it
  looks for `EMMXXXX0` at the segment of INT 67h. It maps pages with functions 44h
  and 50h.
