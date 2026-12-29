#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

# Run Car & Driver (1992) in DOSBox-X, as the reference for the port.
# Game files stay outside the Nix store.

set -euo pipefail

name=carndriver-dosbox

usage() {
  cat <<END
Run Car & Driver in DOSBox-X.

Usage: ${name} [DIR] [OPTIONS]

  DIR             Game directory containing C&D.EXE.
                  Default: \$CARNDRIVER_DIR, or ../game/CarDrive.
  --args TEXT     Command line of C&D.EXE (default "-a", AdLib sound).
  --setup         Run SETUP.EXE instead.
  --cycles SPEC   DOSBox-X speed. A number uses fixed cycles (default 20000).
                  max and auto are passed through.
  -h, --help      Show this help and exit.

The game writes its settings and records into DIR.
END
}

die() {
  printf '%s: %s\n' "$name" "$1" >&2
  exit "${2:-1}"
}

dir=${CARNDRIVER_DIR:-../game/CarDrive}
args=-a
cycles=20000
setup=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    -h|--help) usage; exit 0 ;;
    --args) [[ $# -ge 2 ]] || die "missing value for --args" 2; args=$2; shift 2 ;;
    --cycles) [[ $# -ge 2 ]] || die "missing value for --cycles" 2; cycles=$2; shift 2 ;;
    --setup) setup=1; shift ;;
    -*) die "unknown option '$1'. Try '${name} --help'." 2 ;;
    *) dir=$1; shift ;;
  esac
done

case "$cycles" in
  max|auto) ;;
  *[!0-9]*|""|0) die "cycles must be a positive number, max, or auto." 2 ;;
  *) cycles="fixed $cycles" ;;
esac

[[ -d "$dir" ]] || die "game directory not found: $dir"
dir=$(realpath -- "$dir")
[[ "$dir" != *\"* ]] || die "paths must not contain double quotes"
[[ -n "$(find "$dir" -maxdepth 1 -type f -iname 'c&d.exe' -print -quit)" ]] ||
  die "expected C&D.EXE in $dir"

command="c&d $args"
[[ "$setup" -eq 0 ]] || command=setup

exec dosbox-x -defaultconf -fastlaunch \
  -set "dosbox machine=svga_s3" \
  -set "dosbox memsize=8" \
  -set "cpu core=normal" \
  -set "cpu cputype=486" \
  -set "cpu cycles=${cycles}" \
  -set "sblaster sbtype=sbpro1" \
  -set "sblaster oplmode=opl2" \
  -c "mount c \"${dir}\"" \
  -c "c:" \
  -c "$command"
