#!/bin/sh
# Builds xrtest.exe (x86_64 PE) against Khronos' openxr_loader.dll.
set -e
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$here/out-test"
x86_64-w64-mingw32-gcc -O2 -s -Wall -std=gnu11 -DWIDL_C_INLINE_WRAPPERS \
    -I"$here/../../ps5xr/third_party/openxr/include" -o "$here/out-test/xrtest.exe" "$here/test/xrtest.c" \
    "$here/../dl/xrloader/x64/bin/openxr_loader.dll" -ld3d12 -ld3d11 -ldxgi -ldxguid -luuid -lm -static-libgcc
cp "$here/../dl/xrloader/x64/bin/openxr_loader.dll" "$here/out-test/"
