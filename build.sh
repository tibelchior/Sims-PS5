#!/bin/bash
# The Sims (Legacy Collection) for the PS5, from sims-legacy-macos and your own Steam files.
#   ./build.sh toolchain once: PS5 SDK, RADV and signing tool into a Docker volume (1-2 h)
#   ./build.sh lift      recompile Sims.exe to C (on this Mac; needs the game folder)
#   ./build.sh title     cross-compile, link and sign: dist/PPSA99817
#   ./build.sh package   copy your game files and fonts into the title (copy that folder to /data/homebrew)
# Options: GAME_DIR (default ../../pc-source/Steam/The Sims Legacy Collection), BUILD_VOLUME, BUILD_IMAGE
# (an existing volume of the other ports' toolchain is used as it is; "toolchain" is not needed then).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
source "$HERE/tools/pins.env"
STEP=${1:-title}
GAME=${GAME_DIR:-$HERE/../../pc-source/Steam/The Sims Legacy Collection}
R=$HERE/upstream/recomp
die() { echo "error: $*" >&2; exit 1; }

sources() {
    [ -d "$HERE/upstream/.git" ] && return 0
    git clone -q "$SIMS_REPO" "$HERE/upstream"
    git -C "$HERE/upstream" -c advice.detachedHead=false checkout -q "$SIMS_COMMIT"
    git -C "$HERE/upstream" apply "$HERE/patches/sims-ps5.patch"
}

IMAGE=${BUILD_IMAGE:-gt4ps5-build} VOLUME=${BUILD_VOLUME:-gt4ps5-build-data}
container() {   # step
    docker run --rm -e VOL=/build -v "$VOLUME":/build -v "$HERE":/work "$IMAGE" bash "/work/tools/container/$1.sh"
}

case $STEP in
    toolchain)
        docker info > /dev/null 2>&1 || die "Docker is not running."
        docker image inspect "$IMAGE" > /dev/null 2>&1 || docker build -t "$IMAGE" "$HERE/docker"
        container toolchain ;;
    lift)
        sources
        [ -f "$GAME/Sims.exe" ] || die "no $GAME/Sims.exe"
        "$R/build_sims.sh" "$GAME/Sims.exe" ;;
    title)
        docker info > /dev/null 2>&1 || die "Docker is not running."
        sources
        mkdir -p "$HERE/dist" "$HERE/work"
        container compile
        container title ;;
    package)
        out=$HERE/dist/$TITLE_ID
        [ -f "$out/eboot.bin" ] || die "no title yet: run ./build.sh title first"
        [ -f "$R/work/sims/Sims.exe" ] || die "run ./build.sh lift first"
        mkdir -p "$out/game" "$out/fonts" "$out/data"
        # the game folder as it is, without the Windows programs: the title does the rest on its first start
        rsync -a --exclude crashpad_handler.exe --exclude steam_api.dll --exclude '*.vdf' "$GAME/" "$out/game/"
        chmod -R u+rwX,go+rX "$out/game"
        f=/System/Library/Fonts/Supplemental
        for p in "Comic Sans MS:comic" "Comic Sans MS Bold:comicbd" "Arial:arial" "Arial Bold:arialbd" \
                 "Times New Roman:times" "Times New Roman Bold:timesbd" "Courier New:cour" "Courier New Bold:courbd"; do
            cp "$f/${p%:*}.ttf" "$out/fonts/${p#*:}.ttf"
        done
        echo "done: copy $out to /data/homebrew/$TITLE_ID on the console ($(du -sh "$out" | cut -f1))" ;;
    *) die "unknown step '$STEP' (toolchain, lift, title, package)" ;;
esac
