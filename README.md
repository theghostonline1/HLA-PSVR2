# HLA-PSVR2

[![Buy Me a Coffee](https://img.shields.io/badge/Buy_Me_a_Coffee-Support_this_project-8466FF?style=for-the-badge&logo=buymeacoffee&logoColor=white)](https://buymeacoffee.com/theghostonline) [![Ko-fi](https://img.shields.io/badge/Ko--fi-8466FF?style=for-the-badge&logo=kofi&logoColor=white)](https://ko-fi.com/theghostonline) [![Discord](https://img.shields.io/badge/Discord-%23hla--psvr2-8466FF?style=for-the-badge&logo=discord&logoColor=white)](https://discord.gg/kKfWqQwnYM)

Play the **PC version of Half-Life: Alyx** in **PlayStation VR2**, on a
jailbroken PS5, from its own tile on the home screen.

The PC game runs on the console through [prospero-win](https://github.com/mpereiraesaa/prospero-win)
(Wine and DXVK on the PS5's own GPU). Half-Life: Alyx speaks OpenVR;
[OpenComposite](https://gitlab.com/znixian/OpenOVR) turns that into OpenXR, and
it goes straight to the headset through the PS5's own VR system libraries. No
PC, no streaming.

> Homebrew. Not affiliated with or endorsed by Sony or Valve. You need your
> own copy of the game; nothing from it is included here.

## Status

Working on my console: the menus, loading into the chapters, head tracking,
the Sense controllers on the game's Oculus Touch layout, and the TV view.

- A locked 60 fps at the full PS VR2 panel resolution (1984x2048 per eye,
  the game's fidelity level 3) with 2x MSAA, in the opening of chapter 1 and
  on a later outdoor map (`a3_station_street`). The headset fills in to 120 Hz.
- About 35 to 45 seconds from the tile to playing.
- The TV shows what the headset shows. The sound plays in the headset only.
- Hold OPTIONS for a second to reset the view.

Known limits:

- Loading screens are black. On PC, SteamVR draws them; here nothing does, so
  the game starts as soon as a map has loaded instead of waiting for a
  trigger press.
- Adaptive triggers are off. There is an experimental gun trigger for the
  hand that holds a weapon (`trigger_effects = on` in `ps5xr.ini`); I haven't
  been able to test it yet.
- The newest Steam update of the game doesn't start yet (black screen). In
  Steam, pick the previous version under the game's Properties > Betas.
- Firmware 13.60 only (tested)

## Requirements

- A PS5 on firmware 13.60, jailbroken, with an ELF loader on port 9021
  (elfldr or Payload Manager) and ShadowMountPlus (or anything else that
  installs a homebrew app folder from `/data/homebrew`)
- PS VR2, connected and set up, and the PS VR2 Sense controllers
- The PC version of Half-Life: Alyx (the folder with `game/bin/win64/hlvr.exe`)
- About 70 GB free for the game (internal storage or a USB drive), plus 1 GB
  on the console for the tile

## Install

1. Copy your game folder (the one with the `game` folder in it) to
   `/data/pcvr/HLA` on the console, over FTP. A USB drive works too: put it
   in `pcvr/HLA` on the drive. One folder in between is fine, for example
   `pcvr/HLA/Half-Life Alyx/game/...`.
2. Download both zips from the release, `HLA-PSVR2-PPSA99198.zip` and
   `HLA-PSVR2-PPSA99198-prefix.zip`, and extract them to the same place. They
   fill one `PPSA99198` folder. Copy that folder to `/data/homebrew/`.
   ShadowMountPlus adds the **Half-Life: Alyx** tile.
3. Put the headset on and start the tile.

The first start sets things up: it copies the Windows prefix to
`/data/prospero-win` and puts OpenComposite's `openvr_api.dll` beside the
game. A Steam copy's `steam_api64.dll` needs the Steam client, which can't run
beside the game, so until the game has saved, the tile puts the Goldberg
Steam emulator (gbe_fork) in its place and keeps yours as
`steam_api64.dll.orig`. If the tile can't find the game, a notification says
where to put it.

The game keeps its settings in `/data/prospero-win/prefixes/hla` and its saves
in the game's own `game/hlvr/save` folder.

## Controls

The Sense controllers play the game's Oculus Touch layout:

- **Cross / Circle** (right) and **Square / Triangle** (left): the face
  buttons
- **Triggers, grips and sticks**: as on Touch
- **OPTIONS, short press**: the game's menu
- **OPTIONS, held for a second**: reset the view. Where you look becomes
  forward.

You can close the game from the PS button menu.

## Settings

`/data/prospero-win/ps5xr.ini` sets the headset side, for every PS5XR title:

- `eye_scale`: render size per eye as a share of the panel
- `mirror`: the headset view on the TV
- `trigger_effects`: the experimental gun trigger (off by default)
- `grip_pitch`, `aim_pitch`: the hand angle in degrees (32 points them where
  the controllers do)

Half-Life: Alyx runs at 60 frames a second whatever `refresh` says there; its
profile pins that. The game's own launch options, fidelity level and MSAA
included, are on the `arguments` line of the tile's profile,
`/data/homebrew/PPSA99198/pcvr/hla.profile` (the tile writes the working copy
from it at every start). A lower `vr_fidelity_level` (0 to 2) or `vr_msaa 0`
buys headroom if a scene ever drops below 60.

## Building

Builds on macOS (Apple Silicon is fine) with Homebrew's `llvm@18`,
`mingw-w64`, CMake, Ninja and Python 3:

    ./deps.sh
    ./build.sh

`deps.sh` fetches the pinned sources and packages into `refs/` and `dl/`:
prospero-win at the revision `upstream.json` names (Playden's fork of it:
upstream's releases plus the fixes Playden's kits carry), Playden's runtime
kit (Wine, DXVK, vkd3d-proton, Mesa and OpenAL Soft built from that revision,
0.20 now), PC5's template prefix, the PS5 payload SDK, Lapy, OpenComposite and
gbe_fork.
`build.sh` writes the app folder to `out/PPSA99198`.

- `ps5xr/runtime/src` is PS5XR, an OpenXR runtime on PS VR2: the headset,
  tracking, Sense controllers and Hmd2 frame pacing (`psvr2.c`), and the
  OpenXR API (`xr_*.c`).
- `wineopenxr/` is the bridge: `wineopenxr.dll` is the runtime the game's
  OpenXR loader finds, and `wineopenxr.prx` is its Unix side inside Wine, with
  PS5XR linked in.
- `opencomposite/` builds OpenComposite as the game's `openvr_api.dll`, with
  the fixes Half-Life: Alyx needs. One of them keeps the game's archive files
  within the console's budget of open files: the game keeps every one of its
  458 archive chunks open, and a PS5 title may only hold about 250 files.
  Another lets the system place the heap of the game's JavaScript engine (V8,
  for its menus): about one start in ten, the random address V8 picked could
  be reserved but not used, and the game closed while it started.
- `vrtitle/` builds the tile: the prospero-win title patch, the staging
  script, the runtime patches and the profile.

## Support

If you're enjoying Half-Life: Alyx in PS VR2, you can buy me a coffee.

<a href="https://buymeacoffee.com/theghostonline"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-violet.png" alt="Buy Me a Coffee" height="50"></a> <a href="https://ko-fi.com/theghostonline"><img src="https://raw.githubusercontent.com/theghostonline1/.github/main/assets/kofi-button.png" alt="Support on Ko-fi" height="50"></a>

Can't donate? A star or a bug report with your firmware and game version helps too.
Every release gets posted on Discord, and it's the quickest place to get help: [#hla-psvr2](https://discord.gg/kKfWqQwnYM).

## License

GPL-3.0-or-later. See `THIRD_PARTY_NOTICES.md` for everything the tile
carries and where its source is.
