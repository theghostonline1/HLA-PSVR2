#!/usr/bin/env bash
# Fetches what the build needs into refs/ and dl/ (pinned versions), and
# applies this project's patches to prospero-win and Lapy.
#
#   ./deps.sh
#
# Needs git, curl, unzip and Python 3.
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p refs dl

clone() { # url commit-or-tag dir
    { [ -e "$3/.git" ] || [ -n "$(ls -A "$3" 2>/dev/null)" ]; } && return   # cloned, or put there already
    git clone --quiet "$1" "$3"
    git -C "$3" checkout --quiet "$2"
}
fetch() { # url file
    [ -f "$2" ] || curl -fL --retry 3 -o "$2" "$1"
}

# prospero-win (GPL-3.0) at upstream.json's revision: Playden's fork, upstream's releases plus the fixes
# its kits carry. prospero-win/ is the clone; prospero-win-src/ a clean checkout of the locked revision
# (wineopenxr's headers, the helper's logging client). build_title.sh patches its own fresh worktree.
lock() { python3 -c 'import json,sys; print(json.load(open("upstream.json"))[sys.argv[1]][sys.argv[2]])' "$1" "$2"; }
PW_REPO=$(lock prospero_win repo); PW_REV=$(lock prospero_win revision)
[ -e prospero-win/.git ] || git clone --quiet "$PW_REPO" prospero-win
git -C prospero-win cat-file -e "$PW_REV^{commit}" 2>/dev/null || git -C prospero-win fetch --quiet "$PW_REPO" "$PW_REV"
if [ -e prospero-win-src/.git ]; then
    git -C prospero-win-src checkout --quiet --detach "$PW_REV"
else
    git -C prospero-win worktree add --quiet --detach "$PWD/prospero-win-src" "$PW_REV"
fi
# The runtime kit Playden packaged from that revision: Wine, DXVK, Mesa, OpenAL Soft (fetch_kit_runtime.py).
KIT_URL=$(lock kit url); KIT_DIR=dl/$(basename "$KIT_URL" .zip)-runtime
grep -qs "$(lock kit runtime_revision)" "$KIT_DIR/REVISION" || python3 vrtitle/fetch_kit_runtime.py "$KIT_URL" "$KIT_DIR"
# prospero-win v0.2.0's released package: the title app's layout stage.py starts from (its Wine is replaced).
fetch https://github.com/mpereiraesaa/prospero-win/releases/download/v0.2.0/prospero-win-v0.2.0.zip dl/prospero-win-v0.2.0.zip
[ -d dl/pw020/PPSA99995 ] || { mkdir -p dl/pw020; unzip -q dl/prospero-win-v0.2.0.zip -d dl/pw020; }

# PC5 v1.0.0 (LGPL-2.1): its template prefix (DXVK 2.6.2-prospero2, VKD3D-Proton 2.14.1).
fetch https://github.com/bornaradusin/PC5/releases/download/v1.0.0/PPSA11018.zip dl/PPSA11018.zip
[ -d dl/pc5/PPSA11018 ] || { mkdir -p dl/pc5; unzip -q dl/PPSA11018.zip -d dl/pc5; }

# Build tools: the PS5 payload SDK v0.42 and ps5-native-app-boilerplate (module tool, link layout).
fetch https://github.com/ps5-payload-dev/sdk/releases/download/v0.42/ps5-payload-sdk.zip dl/ps5-payload-sdk.zip
[ -d refs/sdk/ps5-payload-sdk ] || { mkdir -p refs/sdk; unzip -q dl/ps5-payload-sdk.zip -d refs/sdk; }
clone https://github.com/mpereiraesaa/ps5-native-app-boilerplate.git 9c0b994 refs/boilerplate-9c0b994
clone https://github.com/mpereiraesaa/ps5-native-app-boilerplate.git 3059751 refs/boilerplate-3059751
for b in refs/boilerplate-9c0b994 refs/boilerplate-3059751; do
    n=$b/tooling/native
    [ -x "$b/build/host/ps5-native-tool" ] || { mkdir -p "$b/build/host"; clang++ -std=c++20 -O2 \
        "$n/native_app_builder.cpp" "$n/self_container.cpp" "$n/elf_object.cpp" "$n/sce_module_writer.cpp" \
        -lz -o "$b/build/host/ps5-native-tool"; }
done

# Lapy (MIT): the /data helper, one per title, with its keep-level switch.
if [ ! -d refs/lapy-b48b7d7 ]; then
    clone https://github.com/mpereiraesaa/PS5-Lapy-JB-Daemon.git b48b7d7 refs/lapy-b48b7d7
    git -C refs/lapy-b48b7d7 apply "$PWD/vrtitle/patches/0002-lapy-keep-level.patch"
fi

# Vulkan headers.
[ -d refs/Vulkan-Headers ] || git clone --quiet --depth 1 --branch v1.4.354 \
    https://github.com/KhronosGroup/Vulkan-Headers.git refs/Vulkan-Headers

# OpenComposite (GPL-3.0) at cff07db: OpenVR on OpenXR, built as the game's openvr_api.dll, with this
# project's patch (mingw build, Half-Life: Alyx's struct returns and VRControlPanel, see the patch).
if [ ! -d refs/OpenComposite ]; then
    clone https://gitlab.com/znixian/OpenOVR.git cff07db75c4823afe93ed7027b03d5f7bc86f164 refs/OpenComposite
    git -C refs/OpenComposite submodule update --init --quiet libs/glm libs/openxr-sdk
    git -C refs/OpenComposite apply "$PWD/opencomposite/patches/0001-opencomposite-ps5.patch"
fi


# gbe_fork (LGPL-3.0), the Goldberg Steam emulator: its regular 64-bit steam_api64.dll, unmodified.
G=https://github.com/Detanup01/gbe_fork
fetch $G/releases/download/release-2026_09_27/emu-win-release-vs22.7z dl/gbe-emu-win-release-vs22.7z
if [ ! -f dl/gbe/steam/steam_api64.dll ]; then
    mkdir -p dl/gbe/steam
    tar -xOf dl/gbe-emu-win-release-vs22.7z release/regular/x64/steam_api64.dll > dl/gbe/steam/steam_api64.dll
    echo "70d9826a402d3a78b0c07e9f7ea7c6832468a1113013f31ea570fccaa5445ea9  dl/gbe/steam/steam_api64.dll" | shasum -a 256 -c -
    curl -fL --retry 3 -o dl/gbe/steam/LICENSE https://raw.githubusercontent.com/Detanup01/gbe_fork/release-2026_09_27/LICENSE
fi

echo "deps ready"
