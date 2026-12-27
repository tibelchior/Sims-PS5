# The Sims (2000) on PS5

A homebrew title for The Sims Legacy Collection, built on
[sims-legacy-macos](https://github.com/Joshspeakman/sims-legacy-macos) (static recompilation of the Steam `Sims.exe`).
You need your own Steam copy. This repository holds no game files.

**Status: plays on a PS5.** The first-start setup, playing and the controls below have been confirmed on one console.

## Build

Needs a Mac with Docker, Python 3 and the Xcode command line tools, and your Steam copy of the game. The build looks for
it in `../../pc-source/Steam/The Sims Legacy Collection`; set `GAME_DIR` if it is elsewhere.

    ./build.sh toolchain  # once, 1-2 hours: PS5 payload SDK, RADV and signing tool into a Docker volume
    ./build.sh lift       # recompile your Sims.exe to C (once, on the Mac)
    ./build.sh title      # cross-compile, link, sign
    ./build.sh package    # add your game files and fonts

The `toolchain` step is taken from the Unreal Gold PS5 port and has not been run from this repository yet.

Copy `dist/PPSA99817` to `/data/homebrew/PPSA99817` on the console. The game files can also be copied by hand: put the
contents of your `The Sims Legacy Collection` folder, unchanged, into the title's `game` folder.

On its first start the title removes the Steam wrapper from `Sims.exe` (into `data`, your files are not changed) and
copies the neighbourhoods into `data/drive_c`, with a percentage on the screen. The game then sets up the expansion
packs on its own loading screens. Delete the `data` folder to start over (this deletes your saves).

The package contains your game and Windows fonts copied from your Mac, and `eboot.bin` holds code recompiled from
`Sims.exe`: it is for your own console.

## Walls

The game remembers the wall view. If you cannot see into the rooms, pick another with the small wall buttons in the
bottom-left panel (or L3).

## Release

`tools/package-release.sh 1.0.0` packs the built title and the free Liberation fonts into `dist/Sims-PS5-v1.0.0.zip`,
without any game files. Players add their own game folder; see `game/PUT_THE_GAME_FILES_HERE.txt` in the zip.

## Controls

| Controller | Game |
|---|---|
| Left stick | mouse pointer |
| Cross | click: select, open the action bubble (hold to drag) |
| Square | next Sim of the family |
| Right stick | move the camera (hold; push further to go faster) |
| Swipe on the touchpad | move the camera (the lot follows your finger) |
| L2 / R2 | zoom out / in |
| L1 / R1 | turn the view |
| Triangle | Live, Buy, Build (F1, F2, F3) |
| Circle | Esc |
| D-pad up / down | floor |
| D-pad left / right | game speed |
| Options | options (F4) |
| L3 | walls |
| R3 | pause |
| L3 + R3 | FPS / performance panel |
| Touchpad click | on-screen keyboard |

## Settings and logs

`data/settings.txt` in the title folder: `height=720`, `1080` (default), `1440` or `2160`, and any `NAME=value` the
runtime reads. The log is `data/sims.log` (previous run `sims.prev.log`), or under `/data/sims` if the title folder
cannot be written. Saves are in `data/game` and `data/drive_c`.

## Licences

See [LICENSING.md](LICENSING.md) and [NOTICE.md](NOTICE.md).
