#!/bin/sh
# Use the native LLVM driver; the Android NDK compiler lacks Hexagon targets.
# The V75 CDSP loader needs separate, 4 KiB-aligned PT_LOAD file pages.
# Setting max-page-size alone still leaves multiple segments on page zero.
src=$(dirname "$0")
exec "${HEXAGON_CLANG:-clang}" --target=hexagon -mcpu=hexagonv75 -mhvx -mhvx-length=128B \
    -O3 -fPIC -ffreestanding -fvisibility=hidden -nostdlib -fuse-ld=lld -shared \
    -Wl,-soname,libprism_skel.so,--hash-style=sysv \
    -Wl,-z,max-page-size=4096,-z,separate-loadable-segments -o "${1:?output}" "$src/flow.c"
