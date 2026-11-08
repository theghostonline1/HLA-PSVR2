#!/usr/bin/env bash
# Builds the Half-Life: Alyx tile (PPSA99198) into out/.
# Run ./deps.sh once first. Needs LLVM 18 (Homebrew llvm@18), mingw-w64, CMake, Ninja and Python 3.
#
#   ./build.sh            out/PPSA99198 is the app folder to copy to /data/homebrew
set -euo pipefail
cd "$(dirname "$0")"
P=$PWD
O=$P/out
ID=PPSA99198
mkdir -p "$O"
export LLVM_CONFIG=${LLVM_CONFIG:-/opt/homebrew/opt/llvm@18/bin/llvm-config}
# The Wine runtime: upstream.json's kit (Playden's build of prospero-win), fetched by deps.sh.
KIT_DIR=dl/$(python3 -c 'import json,os; print(os.path.basename(json.load(open("upstream.json"))["kit"]["url"])[:-4])')-runtime

wineopenxr/build_unix.sh wineopenxr/out-unix
wineopenxr/build_pe.sh wineopenxr/out-pe
opencomposite/build.sh
mkdir -p "$O/mods/game/bin/win64"
cp opencomposite/out/openvr_api.dll "$O/mods/game/bin/win64/"
vrtitle/build_title.sh "$O/hla-title" -DPW_VR_TITLE=1 "-DPW_TITLE_ID=\"$ID\"" '-DPW_TILE_PROFILE="hla"' \
    '-DPW_TILE_GAME_EXE="game/bin/win64/hlvr.exe"' '-DPW_TILE_GAME_DIR="pcvr/HLA"' \
    '-DPW_TILE_STEAM_APPID="546560"' '-DPW_TILE_STEAM_DIR="game/bin/win64"'
(cd refs/lapy-b48b7d7 && PS5_PAYLOAD_SDK=$P/refs/sdk/ps5-payload-sdk LAPY_KEEP_LEVEL=0 \
    make -s owned-helper TARGET_TITLE=$ID LOGGING_CLIENT=$P/prospero-win-src/native/ps5log)
python3 vrtitle/stage.py --title-id $ID --name "Half-Life: Alyx" --label "HL:A" \
    --icon hla/icon0.png --profile hla --eboot "$O/hla-title/eboot.bin" \
    --lapy refs/lapy-b48b7d7/build/owned_root_helper-$ID/lapy.elf --out "$O/stage-hla" \
    --tile-exe 'game\bin\win64\hlvr.exe' --mod hla/game/ --mod "$O/mods/" \
    --runtime "$KIT_DIR" \
    --steam dl/gbe/steam \
    --overrides 'd3d8,d3d9,d3d10core,d3d11,dxgi=n;openvr_api=n' \
    --args "$(tr '\n' ' ' < hla/launch-options.txt | sed 's/  */ /g; s/ $//')" \
    --extra-profile "$(cat hla/profile-extra.txt)"
rm -rf "$O/$ID"
mv "$O/stage-hla/app/$ID" "$O/$ID"
echo "built $O/$ID"
