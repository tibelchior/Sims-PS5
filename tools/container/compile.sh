#!/bin/bash
# Cross-compiles the lifted game (upstream/recomp/work/sims/*.c), the runtime and the console glue into libraries.
source "$(dirname "$0")/common.sh"
install_crt
SDK=$PS5_SDK_DIR
RADV=$VK/.deps/native/radv-release
R=/work/upstream/recomp
GEN=$R/work/sims
[ -f "$GEN/fntab.c" ] || { echo "no lifted code: run ./build.sh lift first" >&2; exit 2; }
mkdir -p "$OUT/obj/game" "$OUT/obj/rt" "$OUT/obj/glue" "$OUT/logs" "$OUT/gen"
CC="$SDK/bin/prospero-clang"
export CC OUT GEN R

log "lifted game"
# only what changed: the objects are kept in the volume
cat > "$OUT/gen/cc-game.sh" <<'EOS'
src=$1; o=$OUT/obj/game/$(basename "${src%.c}").o
[ "$o" -nt "$src" ] && [ "$o" -nt "$R/runtime/rt.h" ] && exit 0
"$CC" -c -O2 -fPIC -fno-omit-frame-pointer -gline-tables-only -ffp-contract=off -fno-strict-aliasing -w -I "$R/runtime" -I "$GEN" -o "$o" "$src"
EOS
printf '%s\0' "$GEN"/lift_*.c "$GEN"/*_lift_*.c "$GEN/fntab.c" | xargs -0 -n 1 -P "$(nproc)" bash "$OUT/gen/cc-game.sh"
rm -f "$OUT/libsimsgame.a"
"$SDK/bin/llvm-ar" rcs "$OUT/libsimsgame.a" "$OUT"/obj/game/*.o
echo "$(ls "$OUT/obj/game" | wc -l) objects"

log "runtime"
rm -f "$OUT"/obj/rt/*.o
srcs=("$R/runtime/rt.c")
for f in "$R"/runtime/win32/*.c; do
    case ${f##*/} in crash.c | host_audio.c) ;; *) srcs+=("$f") ;; esac
done
python3 "$R/tools/gen_imptab.py" "$OUT/gen/imptab.c" "$R"/runtime/win32/*.c
srcs+=("$OUT/gen/imptab.c" /work/ps5/runtime/guestmem.c /work/ps5/runtime/crash_ps5.c /work/ps5/runtime/audio_ps5.c /work/ps5/runtime/sndfile_ps5.c)
INC=(-I "$R/runtime" -I "$R/runtime/win32" -I "$R/third_party/mojoshader" -I "$R/third_party/minimp3" -I "$R/third_party/vulkan/include"
     -I /work/ps5/runtime -I /work/third_party/stb -I "$VK/.deps/native/zlib/zlib-1.3.2")
fail=0
for f in "${srcs[@]}"; do
    opt=-O1; [ "${f##*/}" = native.c ] && opt=-O3
    "$CC" -c $opt -g -fPIC -fno-omit-frame-pointer -D_GNU_SOURCE -D__BSD_VISIBLE=1 -DSIMS_EDITION -DSIMS_PS5 -DMAP_NORESERVE=0 -I /work/ps5/runtime/shim -ffp-contract=off -fno-strict-aliasing \
        -Wall -Wno-unused-function "${INC[@]}" -o "$OUT/obj/rt/$(basename "${f%.c}").o" "$f" > "$OUT/logs/rt-$(basename "${f%.c}").log" 2>&1 ||
        { echo "--- ${f##*/}"; grep -m8 error "$OUT/logs/rt-$(basename "${f%.c}").log"; fail=1; }
done
MOJO=(-DSUPPORT_PROFILE_D3D=0 -DSUPPORT_PROFILE_BYTECODE=0 -DSUPPORT_PROFILE_HLSL=0 -DSUPPORT_PROFILE_ARB1=0 -DSUPPORT_PROFILE_ARB1_NV=0
    -DSUPPORT_PROFILE_SPIRV=0 -DSUPPORT_PROFILE_GLSPIRV=0 -DSUPPORT_PROFILE_GLSLES=0 -DSUPPORT_PROFILE_GLSLES3=0 -DSUPPORT_PROFILE_METAL=0
    -DMOJOSHADER_FLIP_RENDERTARGET -DMOJOSHADER_DEPTH_CLIPPING -I "$R/third_party/mojoshader")
for f in "$R"/third_party/mojoshader/mojoshader.c "$R"/third_party/mojoshader/mojoshader_common.c "$R"/third_party/mojoshader/profiles/*.c; do
    "$CC" -c -O2 -fPIC -w "${MOJO[@]}" -o "$OUT/obj/rt/mojo_$(basename "${f%.c}").o" "$f" || fail=1
done
log "driver: two screen buffers"
# The Sims builds two framebuffers whatever the swapchain holds, and the console's driver never makes fewer than three
# images. This title links its own copy of the driver with that one file rebuilt; the shared toolchain is not changed.
python3 - "$VK/.deps/work/radv-build-ps5-release" "$OUT/gen" "$RADV/lib/libvulkan_radeon.ps5.a" "$OUT/libvulkan_radeon.sims.a" <<'EOS'
import json, pathlib, shlex, shutil, subprocess, sys
build, gen, lib, out = map(pathlib.Path, sys.argv[1:])
e = next(e for e in json.loads((build / "compile_commands.json").read_text()) if e["file"].endswith("/wsi_common_videoout.c"))
source = (build / e["file"]).read_text()
old = "MAX2(pCreateInfo->minImageCount, 3)"
assert source.count(old) == 1, "the driver's swapchain code changed"
copy = gen / "wsi_common_videoout.c"
copy.write_text(source.replace(old, "MAX2(pCreateInfo->minImageCount, 2)"))
obj = gen / "wsi_common_videoout.c.o"       # the archive member it replaces
cmd = shlex.split(e["command"])
assert cmd[-1] == e["file"]
cmd[-1] = str(copy)
cmd[cmd.index("-o") + 1] = str(obj)
for flag in ("-MF", "-MQ"):
    if flag in cmd: cmd[cmd.index(flag) + 1] = str(obj) + (".d" if flag == "-MF" else "")
subprocess.run(cmd, cwd=build, check=True)
shutil.copy(lib, out)
subprocess.run(["%s/bin/llvm-ar" % __import__("os").environ["PS5_SDK_DIR"], "rs", str(out), str(obj)], check=True)
EOS
log "glue"
for s in main overlay setup_files setup_screen iostats; do
    "$CC" -c -O2 -g -fno-omit-frame-pointer -D__BSD_VISIBLE=1 -DSIMS_BUILD="\"$(date +%Y-%m-%d_%H:%M)\"" -Wall -I"$RADV/include" -I/work/ps5/glue \
        -o "$OUT/obj/glue/$s.o" "/work/ps5/glue/$s.c" > "$OUT/logs/glue-$s.log" 2>&1 || { echo "--- $s"; grep -m12 error "$OUT/logs/glue-$s.log"; fail=1; }
done
[ $fail = 0 ] || { echo "compile failed (logs in $OUT/logs)"; exit 1; }
echo ok
