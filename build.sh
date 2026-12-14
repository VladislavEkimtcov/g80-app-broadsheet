#!/usr/bin/env bash
# build.sh — Broadsheet C app (apps/broadsheet/).
#   apps/broadsheet/build.sh          target: apps/build/broadsheet/{app.json,bin/broadsheet,data/icon.png[,data/fonts/*.ttf]}
#   apps/broadsheet/build.sh host     host:   apps/build/host/broadsheet/{broadsheet,test_broadsheet}
set -euo pipefail
D="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APPS="$(dirname "$D")"
REPO="$(dirname "$APPS")"
# shellcheck source=../tools/toolchain.sh
source "$APPS/tools/toolchain.sh"
SDK="$APPS/sdk"
SRCS=(bs_app bs_model bs_json bs_store bs_jpeg bs_text bs_video)
TEST_SRCS=(test_broadsheet bs_model bs_json bs_store bs_jpeg bs_text bs_video)
what="${1:-target}"

copy_fonts() {
    local dst="$1"
    local src=""
    for cand in "$D/fonts" "$REPO/broadsheet/fonts" "$HOME/livingroom-tv/broadsheet-news-tv/assets/fonts"; do
        if [ -d "$cand" ] && ls "$cand"/*.ttf >/dev/null 2>&1; then
            src="$cand"
            break
        fi
    done
    if [ -n "$src" ]; then
        mkdir -p "$dst"
        cp -f "$src"/*.ttf "$dst/"
        [ -f "$src/OFL.txt" ] && cp -f "$src/OFL.txt" "$dst/"
    fi
}

build_target() {
    local out="$APPS/build/broadsheet" objs=() s
    [ -f "$APPS/build/sdk/libg80app.a" ] || "$SDK/build.sh" target
    mkdir -p "$out/obj" "$out/bin" "$out/data"
    for s in "${SRCS[@]}"; do
        xcc -c "$D/$s.c" -I"$D" $("$SDK/flags.sh" target-cflags) -o "$out/obj/$s.o"
        objs+=("$out/obj/$s.o")
    done
    # shellcheck disable=SC2046
    xlink "$out/bin/broadsheet.tmp" "${objs[@]}" "$("$SDK/flags.sh" target-lib)" -- $("$SDK/flags.sh" target-xlibs)
    mv -f "$out/bin/broadsheet.tmp" "$out/bin/broadsheet"
    rm -rf "$out/obj"
    cp "$D/app.json" "$out/app.json"
    python3 "$D/make_icon.py" "$out/data/icon.png"
    copy_fonts "$out/data/fonts"
    echo "NEEDED: $(elf_needed "$out/bin/broadsheet" | tr '\n' ' ')"
    echo "target: $out/bin/broadsheet ($(wc -c < "$out/bin/broadsheet") bytes)"
}

build_host() {
    local out="$APPS/build/host/broadsheet" srcs=() tsrcs=() s
    [ -f "$APPS/build/host/sdk/libg80app.a" ] || "$SDK/build.sh" host
    mkdir -p "$out/data"
    for s in "${SRCS[@]}"; do srcs+=("$D/$s.c"); done
    for s in "${TEST_SRCS[@]}"; do tsrcs+=("$D/$s.c"); done
    # shellcheck disable=SC2046
    hcc -I"$D" -o "$out/broadsheet" "${srcs[@]}" $("$SDK/flags.sh" host-cflags) $("$SDK/flags.sh" host-libs)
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
