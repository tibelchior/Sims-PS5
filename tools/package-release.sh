#!/bin/bash
# Packs the built title into dist/Sims-PS5-v<version>.zip: the title and free fonts, none of the game's files.
#   tools/package-release.sh 1.0.0        (after ./build.sh title)
# Needs Docker: the Mesa and payload SDK licence texts come from the toolchain in the build volume.
set -euo pipefail
HERE=$(cd "$(dirname "$0")/.." && pwd)
source "$HERE/tools/pins.env"
VERSION=${1:?usage: tools/package-release.sh <version>}
SRC=$HERE/dist/$TITLE_ID
[ -f "$SRC/eboot.bin" ] || { echo "error: no title: run ./build.sh title first" >&2; exit 1; }
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
T=$STAGE/$TITLE_ID
mkdir -p "$T/game" "$T/fonts" "$T/licenses"
cp "$SRC/eboot.bin" "$T/"
cp -R "$SRC/sce_sys" "$SRC/sce_module" "$T/"
# Liberation fonts under the names the title looks for. Comic Sans has no file here: the title then uses arial.ttf.
F=$HERE/third_party/fonts
for p in Sans-Regular:arial Sans-Bold:arialbd Serif-Regular:times Serif-Bold:timesbd Mono-Regular:cour Mono-Bold:courbd; do
    if [ -f "$F/Liberation${p%:*}.ttf" ]; then cp "$F/Liberation${p%:*}.ttf" "$T/fonts/${p#*:}.ttf"; fi
done
[ -f "$T/fonts/arial.ttf" ] || { echo "error: no third_party/fonts/LiberationSans-Regular.ttf" >&2; exit 1; }
cat > "$T/game/PUT_THE_GAME_FILES_HERE.txt" <<'TXT'
Copy the CONTENTS of your Steam "The Sims Legacy Collection" folder into this folder, unchanged
(Sims.exe, gimex.dll, GameData, UserData, ExpansionPack, ... directly in here).

Optional, for the game's original lettering: copy comic.ttf and comicbd.ttf from C:\Windows\Fonts on your own PC
into the title's fonts folder. arial, times and cour (with their bd files) can be replaced the same way.
TXT
L=$T/licenses
cp "$HERE/LICENSE" "$HERE/LICENSING.md" "$HERE/NOTICE.md" "$L/"
cp "$HERE/upstream/LICENSE" "$L/sims-legacy-macos-MIT.txt"
cp "$F/LICENSE-Liberation" "$L/"
docker run --rm -v "${BUILD_VOLUME:-gt4ps5-build-data}":/build:ro -v "$L":/out "${BUILD_IMAGE:-gt4ps5-build}" sh -c 'set -e
    cp /build/PS5_Vulkan/.deps/work/radv-src/licenses/MIT /out/Mesa-MIT.txt
    cp /build/PS5_Vulkan/.deps/work/radv-src/docs/license.rst /out/Mesa-license.rst
    cp /build/PS5_PayloadSDK/LICENSE /out/PS5_PayloadSDK-GPL-3.0.txt'
find "$STAGE" -name .DS_Store -delete
bad=$(cd "$T" && find . -type f \( -iname '*.exe' -o -iname '*.dll' -o -iname '*.iff' -o -iname '*.far' -o -iname '*.log' -o -path './data/*' \))
[ -z "$bad" ] || { echo "error: files that must not ship:" >&2; echo "$bad" >&2; exit 1; }
OUT=$HERE/dist/Sims-PS5-v$VERSION.zip
rm -f "$OUT"
(cd "$STAGE" && zip -qr "$OUT" "$TITLE_ID")
echo "wrote $OUT ($(du -h "$OUT" | cut -f1))"
unzip -l "$OUT" | tail -n +4
