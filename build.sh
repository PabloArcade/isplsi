#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) DARKSOFT
# Build the decompiler for Linux, and for Windows when the mingw-w64 compiler is present.
# usage: ./build.sh [output directory]   default: ./build
# Program name and version are read from the lines "#define TOOL" and "#define VERSION" of src/isplsi.c.
set -e
cd "$(dirname "$0")"
[ -f LICENSE ] || { echo "build.sh: LICENSE is missing, not building" >&2; exit 1; }
out="${1:-build}"
name="$(sed -n 's/^#define TOOL "\([A-Za-z0-9_]*\)".*/\1/p' src/isplsi.c)"
version="$(sed -n 's/^#define VERSION "\([0-9.]*\)".*/\1/p' src/isplsi.c)"
[ -n "$name" ] && [ -n "$version" ] || { echo "build.sh: no program name or version in src/isplsi.c" >&2; exit 1; }
mkdir -p "$out"
${CC:-gcc} -std=c99 -O2 -Wall -Wextra -pedantic -o "$out/$name" src/isplsi.c
if command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
    x86_64-w64-mingw32-gcc -std=c99 -O2 -Wall -Wextra -static -Wl,--stack,67108864 -Wl,--no-insert-timestamp -s -o "$out/$name.exe" src/isplsi.c
fi
echo "built $name $version in $out"
