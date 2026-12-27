# Shared by the steps that run inside the Prospero build container (image gt4ps5-build, volume gt4ps5-build-data).
set -euo pipefail
source /work/tools/pins.env
VOL=${VOL:-/build}
VK=$VOL/PS5_Vulkan
OUT=${OUT:-$VOL/game-sims}
export LLVM_CONFIG=/usr/bin/llvm-config
export PS5_OUT=$OUT PS5_SDK_DIR=$VK/.deps/native/ps5-payload-sdk
mkdir -p "$OUT"
clone_at() {  # url dir commit
    [ -d "$2/.git" ] || git clone -q "$1" "$2"
    git -C "$2" cat-file -e "$3^{commit}" 2>/dev/null || git -C "$2" fetch -q origin
    git -C "$2" checkout -q --detach "$3"
}
log() { printf '\n== %s\n' "$*"; }
install_crt() {
    [ "$(uname -m)" = x86_64 ] && return 0
    local lib=$VOL/crt-x86/libclang_rt.builtins-x86_64.a d
    [ -f "$lib" ] || { echo "missing $lib: run ./build.sh toolchain first" >&2; exit 1; }
    d=$(clang --print-resource-dir)/lib/linux
    mkdir -p "$d" && cp "$lib" "$d/"
}
