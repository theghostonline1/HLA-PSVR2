# Third-party notices

This project is GPL-3.0-or-later (see `LICENSE`). The tile it builds carries
these other projects. Their sources are linked here, and `deps.sh` fetches
the exact versions used.

## prospero-win

[prospero-win](https://github.com/mpereiraesaa/prospero-win) by mpereiraesaa,
GPL-3.0. The tile is prospero-win's released v0.2.0 package with a rebuilt
title (`eboot.bin`) from its v0.2.0 source plus
`vrtitle/patches/0001-prospero-win-vr-title.patch` (the PS VR2 title
switches, the per-game tile setup and the sandbox fix). The package keeps its
own `LICENSE`, `LICENSES/`, `THIRD_PARTY.md` and `SOURCES.txt`, which cover
what it ships: Wine (LGPL-2.1-or-later), Mesa and RADV (MIT), DXVK (zlib) and
the rest.

Its Wine runtime (`win/wine/lib` and `win/wine/share`) is replaced by the one
in [Playden](https://github.com/leolobato/playden-ps5)'s runtime kit 0.12, a
build of Playden's prospero-win fork
([leolobato/prospero-win](https://github.com/leolobato/prospero-win), commit
f729534) on Wine 490f6d5. It adds the memory fixes a game this size needs:
Windows memory queries that report the console's memory (patch 0603) and a
reserved address range as large as the kernel grants (patch 0982). Two of its
files are changed when the tile is built:

- `ntdll.prx`: a larger direct-memory run table, by
  `vrtitle/patch_ntdll_runs.py`
- `kernel32.dll`: `IsBadReadPtr` and `IsBadWritePtr` that never touch the
  memory, by `vrtitle/patch_kernel32.py`

## PC5 v1.0.0

[PC5](https://github.com/bornaradusin/PC5) by bornaradusin, LGPL-2.1. The
game's Wine prefix is PC5's template prefix, which brings
[DXVK](https://github.com/doitsujin/dxvk) 2.6.2-prospero2 (zlib) and
[VKD3D-Proton](https://github.com/HansKristian-Work/vkd3d-proton) 2.14.1
(LGPL-2.1-or-later).

## OpenComposite

[OpenComposite](https://gitlab.com/znixian/OpenOVR) by ZNix and its
contributors, GPL-3.0. The game's `openvr_api.dll` is built from commit
cff07db with `opencomposite/patches/0001-opencomposite-ps5.patch` (the mingw
build, the struct returns and `VRControlPanel` Half-Life: Alyx needs, the
logging fix, and `OCOVR/vpk_handles.cpp`, which keeps the game's archive files
within the console's open-file budget and has the system place V8's heap). It carries OpenVR's headers (BSD-3-Clause, Valve Corporation),
inih (BSD-3-Clause), debugbreak (BSD-2-Clause), the OpenXR loader
(Apache-2.0, The Khronos Group) with jsoncpp (public domain or MIT), GLM (MIT)
and Microsoft's `d3dx12.h` (MIT); their licence files are in its source.

## gbe_fork

[gbe_fork](https://github.com/Detanup01/gbe_fork), a fork of the Goldberg
Steam Emulator by Mr_Goldberg, LGPL-3.0. `pcvr/steam/steam_api64.dll` is the
regular 64-bit build from release
[release-2026_09_27](https://github.com/Detanup01/gbe_fork/releases/tag/release-2026_09_27)
(`emu-win-release-vs22.7z`, SHA-256
`70d9826a402d3a78b0c07e9f7ea7c6832468a1113013f31ea570fccaa5445ea9`),
unmodified, with its `LICENSE` beside it. The tile copies it into the game's `game/bin/win64`,
so it can be swapped for any other build.

## wineopenxr

The bridge (`wineopenxr/`) follows the design of Proton's
[wineopenxr](https://github.com/ValveSoftware/Proton/tree/proton_10.0/wineopenxr)
(LGPL-2.1-or-later): a Wine builtin with a Windows side and a Unix side. It
was written for this project, apart from `wineopenxr/include/dxvk-interop.h`
and `wineopenxr/include/vkd3d-proton-interop.h`, which are copied from
Proton (commit e91ca2b). Those are generated from Wine's and VKD3D-Proton's
IDL files and are LGPL-2.1-or-later.

## OpenXR

The OpenXR headers in `ps5xr/third_party/openxr/include` are Apache-2.0,
Copyright The Khronos Group Inc.

## Lapy

[PS5-Lapy-JB-Daemon](https://github.com/mpereiraesaa/PS5-Lapy-JB-Daemon), MIT
(Copyright (c) 2026 Arksama, Team PHU). `lapy.elf` is built from commit b48b7d7 with
`vrtitle/patches/0002-lapy-keep-level.patch`, for this tile's title ID.

## Build tools

The [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk) v0.42 (John
Törnblom, GPL-3.0-or-later) and
[ps5-native-app-boilerplate](https://github.com/mpereiraesaa/ps5-native-app-boilerplate)
(GPL-3.0, its module tool and link layout) build the title and the bridge. Nothing of
them is shipped apart from what they link in.
