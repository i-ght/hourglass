#!/usr/bin/env bash
set -euo pipefail
shopt -s nullglob
cd "$(dirname "$0")"

pkgs="sdl3 wayland-client"
pkg-config --exists $pkgs wayland-protocols wayland-scanner || {
    echo "missing packages: sudo apt install libsdl3-dev libwayland-dev wayland-protocols" >&2
    exit 1
}

# Wayland protocols ship as XML; generate C from it.
gen=$(mktemp -d)
trap 'rm -rf "$gen"' EXIT
scanner=$(pkg-config --variable=wayland_scanner wayland-scanner)
xml=$(pkg-config --variable=pkgdatadir wayland-protocols)/staging/ext-idle-notify/ext-idle-notify-v1.xml
"$scanner" client-header "$xml" "$gen/ext-idle-notify-v1.h"
"$scanner" private-code "$xml" "$gen/ext-idle-notify-v1.c"

mkdir -p bin
${CC:-cc} -std=gnu11 -O2 -g -Wall -Wextra ${CFLAGS:-} -Isrc -I"$gen" $(pkg-config --cflags $pkgs) \
    src/*.c src/savers/*.c "$gen"/*.c -o bin/hourglass $(pkg-config --libs $pkgs) -lm
echo "built bin/hourglass"
