#!/usr/bin/env bash
# build.sh — Broadsheet C app.
#   ./build.sh               target: build/broadsheet/{app.json,bin/broadsheet,data/icon.png,data/fonts/*.ttf}
#   ./build.sh host          host:   build/host/broadsheet/{broadsheet,test_broadsheet}
set -euo pipefail
D="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
G80_PLATFORM="${G80_PLATFORM:-$D/../g80-platform}"
G80_SAFETY="${G80_SAFETY:-$D/../g80-safety}"
# shellcheck source=../g80-platform/tools/toolchain.sh
source "$G80_PLATFORM/tools/toolchain.sh"
SDK="$G80_PLATFORM/sdk/c"
SRCS=(bs_app bs_model bs_json bs_store bs_jpeg bs_text bs_video)
TEST_SRCS=(test_broadsheet bs_model bs_json bs_store bs_jpeg bs_text bs_video)
what="${1:-target}"

copy_fonts() {
    local dst="$1"
    local src="$D/fonts"
    if [ ! -d "$src" ] || ! ls "$src"/*.ttf >/dev/null 2>&1; then
        echo "build.sh: missing Newsreader fonts in $src" >&2
        exit 1
    fi
    mkdir -p "$dst"
    cp -f "$src"/*.ttf "$dst/"
    [ -f "$src/OFL.txt" ] && cp -f "$src/OFL.txt" "$dst/"
}

build_target() {
    local out="$D/build/broadsheet" objs=() s
    [ -f "$G80_PLATFORM/build/sdk/libg80app.a" ] || "$G80_PLATFORM/build.sh"
    [ -f "$G80_SAFETY/build/target/libg80safety.a" ] || "$G80_SAFETY/build.sh" target
    mkdir -p "$out/obj" "$out/bin" "$out/data"
    for s in "${SRCS[@]}"; do
        xcc -c "$D/$s.c" -I"$D" $("$SDK/flags.sh" target-cflags) $("$G80_SAFETY/flags.sh" target-cflags) -o "$out/obj/$s.o"
        objs+=("$out/obj/$s.o")
    done
    # shellcheck disable=SC2046
    xlink "$out/bin/broadsheet.tmp" "${objs[@]}" "$("$G80_SAFETY/flags.sh" target-lib)" "$("$SDK/flags.sh" target-lib)" -- $("$SDK/flags.sh" target-xlibs)
    mv -f "$out/bin/broadsheet.tmp" "$out/bin/broadsheet"
    rm -rf "$out/obj"
    cp "$D/app.json" "$out/app.json"
    python3 "$D/make_icon.py" "$out/data/icon.png"
    copy_fonts "$out/data/fonts"
    echo "NEEDED: $(elf_needed "$out/bin/broadsheet" | tr '\n' ' ')"
    echo "target: $out/bin/broadsheet ($(wc -c < "$out/bin/broadsheet") bytes)"
}

build_host() {
    local out="$D/build/host/broadsheet" srcs=() tsrcs=() s
    [ -f "$G80_PLATFORM/build/host/sdk/libg80app.a" ] || "$G80_PLATFORM/build.sh"
    [ -f "$G80_SAFETY/build/host/libg80safety.a" ] || "$G80_SAFETY/build.sh" host
    mkdir -p "$out/data"
    for s in "${SRCS[@]}"; do srcs+=("$D/$s.c"); done
    for s in "${TEST_SRCS[@]}"; do tsrcs+=("$D/$s.c"); done
    # shellcheck disable=SC2046
    hcc -I"$D" -o "$out/broadsheet" "${srcs[@]}" "$("$G80_SAFETY/flags.sh" host-lib)" \
        $("$G80_SAFETY/flags.sh" host-cflags) $("$SDK/flags.sh" host-cflags) $("$SDK/flags.sh" host-libs)
    # shellcheck disable=SC2046
    hcc -I"$D" -o "$out/test_broadsheet" "${tsrcs[@]}" $("$SDK/flags.sh" host-cflags) $("$SDK/flags.sh" host-libs)
    copy_fonts "$out/data/fonts"
    echo "host: $out/{broadsheet,test_broadsheet}"
}

case "$what" in
    target) build_target ;;
    host) build_host ;;
    all) build_host; build_target ;;
    *) echo "usage: build.sh [target|host|all]" >&2; exit 2 ;;
esac
