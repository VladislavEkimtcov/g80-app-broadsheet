#!/usr/bin/env bash
# test.sh — Host tests + target build check for g80-app-broadsheet. Exit 0 = all pass.
set -euo pipefail
D="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
B="$D/build/host/broadsheet"
if [ -n "${G80_FW_DIR:-}" ]; then
    export G80_FONT_DIR="${G80_FONT_DIR:-$G80_FW_DIR/rootfs/usr/share/fonts}"
fi

fail() { echo "FAIL: $*" >&2; exit 1; }

echo "== build host"
"$D/build.sh" host

echo "== unit & spec tests (ASan/UBSan)"
if [ -n "${BS_REAL_BUNDLE:-}" ] && [ -d "$BS_REAL_BUNDLE" ]; then
    BS_REAL_BUNDLE="$BS_REAL_BUNDLE" "$B/test_broadsheet"
else
    env -u BS_REAL_BUNDLE "$B/test_broadsheet"
fi

echo "== headless rendering & interaction tests"
T="$B/screens"
rm -rf "$T"
mkdir -p "$T/bundle/articles" "$T/bundle/images" "$T/save" "$T/log" "$T/run" "$T/empty_run" "$T/empty_save"

python3 - "$T/bundle" <<'PY'
import json, os, sys
from PIL import Image, ImageDraw

root = sys.argv[1]

# Create 3 real test JPEGs (hero + 2 thumbnails)
im1 = Image.new('RGB', (800, 450), (220, 220, 230))
d1 = ImageDraw.Draw(im1)
d1.rectangle([40, 40, 760, 410], fill=(200, 195, 190))
im1.save(os.path.join(root, 'images', 'hero.jpg'), format='JPEG', quality=85)

im2 = Image.new('RGB', (480, 300), (40, 90, 140))
im2.save(os.path.join(root, 'images', 'thumb1.jpg'), format='JPEG', quality=85)

im3 = Image.new('RGB', (480, 300), (140, 60, 40))
im3.save(os.path.join(root, 'images', 'thumb2.jpg'), format='JPEG', quality=85)

front = {
    'sections': [
        {
            'id': 'top',
            'title': 'Top Stories',
            'articles': [
                {
                    'id': 's1', 'title': 'Lead Broadsheet Headline in C99',
                    'excerpt': 'Fast native Cairo rendering on Genesis G80 DIS.',
                    'channel': {'name': 'NPR'},
                    'published_at': '2026-12-03T12:00:00Z',
                    'colors': {'accent': '#C4262C'},
                    'local_image': 'images/hero.jpg',
                    'local_thumb': 'images/hero.jpg',
                    'has_video': True,
                },
                {
                    'id': 's2', 'title': 'Second Story With Thumbnail',
                    'excerpt': 'Concise summary text.',
                    'channel': {'name': 'AP'},
                    'published_at': '2026-12-03T11:00:00Z',
                    'local_thumb': 'images/thumb1.jpg',
                },
                {
                    'id': 's3', 'title': 'Third Story Brief Without Photo',
                    'excerpt': 'Brief layout card.',
                    'channel': {'name': 'Reuters'},
                    'published_at': '2026-12-03T10:00:00Z',
                },
                {
                    'id': 's4', 'title': 'Fourth Story Showcase Tile',
                    'channel': {'name': 'BBC'},
                    'published_at': '2026-12-03T09:00:00Z',
                    'local_thumb': 'images/thumb2.jpg',
                },
            ],
        },
        {
            'id': 'tech',
            'title': 'Tech',
            'articles': [
                {
                    'id': 's5', 'title': 'Technology Lead Story',
                    'excerpt': 'Hardware acceleration and fast JSON parsing.',
                    'channel': {'name': 'Ars Technica'},
                    'published_at': '2026-12-03T08:00:00Z',
                    'local_image': 'images/thumb1.jpg',
                },
            ],
        },
    ],
}
with open(os.path.join(root, 'front.json'), 'w') as f:
    json.dump(front, f)
with open(os.path.join(root, 'manifest.json'), 'w') as f:
    json.dump({'synced_at': '2026-12-03T12:30:00Z', 'section_count': 2, 'article_count': 5, 'image_count': 3, 'video_count': 0}, f)
with open(os.path.join(root, 'articles', 's1.json'), 'w') as f:
    json.dump({
        'id': 's1', 'title': 'Lead Broadsheet Headline in C99', 'completeness': 'full',
        'body': {
            'word_count': 690,
            'byline': 'By Staff Reporter',
            'subtitle': 'Native rendering delivers 60fps scrolling on the G80 head unit.',
            'blocks': [
                {'type': 'paragraph', 'text': 'First paragraph of the lead article. ' * 8},
                {'type': 'heading', 'level': 2, 'text': 'Section Subheading'},
                {'type': 'quote', 'text': 'A crisp serif quote with an accent bar on the left.'},
                {'type': 'image', 'local_path': 'images/thumb1.jpg', 'caption': 'Embedded photo caption.'},
                {'type': 'paragraph', 'text': 'Second paragraph of the lead article. ' * 10},
                {'type': 'divider'},
                {'type': 'paragraph', 'text': 'Closing paragraph. ' * 6},
            ],
        },
    }, f)
PY

cat > "$T/script.txt" <<'S'
shot 01_front_initial
expect-title Top Stories · 4 stories
key right press
shot 02_section_tech
expect-title Tech · 1 stories
key left press
key push press
shot 03_reader_top
expect-title Lead Broadsheet Headline in C99
key jog press 4
shot 04_reader_scrolled
key menu press
shot 05_options_open
key down press
key right press
shot 06_theme_toggled
key back press
shot 07_options_closed
key back press
shot 08_back_to_front
key back press
S

env G80_PARKED=1 G80_APP_DIR="$B" G80_DATA_DIR="$T/save" G80_LOG_DIR="$T/log" \
    G80_BROADSHEET_DATA="$T/bundle" G80_BROADSHEET_FONTS="$B/data/fonts" \
    G80_HEADLESS="$T/run" G80_SCRIPT="$T/script.txt" "$B/broadsheet" || fail "headless run failed ($?)"

for s in 01_front_initial 02_section_tech 03_reader_top 04_reader_scrolled 05_options_open 06_theme_toggled 07_options_closed 08_back_to_front; do
    [ -s "$T/run/$s.png" ] || fail "missing screenshot $s"
done
cmp -s "$T/run/01_front_initial.png" "$T/run/02_section_tech.png" && fail "section switch did not change screen"
cmp -s "$T/run/03_reader_top.png" "$T/run/04_reader_scrolled.png" && fail "reader jog did not scroll"
cmp -s "$T/run/04_reader_scrolled.png" "$T/run/05_options_open.png" && fail "menu did not open options"
cmp -s "$T/run/05_options_open.png" "$T/run/06_theme_toggled.png" && fail "theme toggle did not change screen"
tail -1 "$T/run/proto.txt" | grep -q '^back-unhandled$' || fail "BACK on front must send back-unhandled"
if ! grep -q '"s1"' "$T/save/library.json" 2>/dev/null; then
    for f in "$T/save/library.json" "$T/run/proto.txt" "$T"/log/*; do echo "--- $f" >&2; tail -40 "$f" >&2 2>/dev/null; done
    fail "library.json did not record s1 as read"
fi

echo "== safety disclaimer test (not in P, passenger ack deposit)"
mkdir -p "$T/safety_run"
cat > "$T/safety.txt" <<'S'
shot 01_safety_not_parked
tap 640 455
shot 02_after_ack
key back press
S
env G80_PARKED=0 G80_SAFETY_DEPOSIT="$T/safety_ack.json" G80_APP_DIR="$B" G80_DATA_DIR="$T/save" G80_LOG_DIR="$T/log" \
    G80_BROADSHEET_DATA="$T/bundle" G80_BROADSHEET_FONTS="$B/data/fonts" \
    G80_HEADLESS="$T/safety_run" G80_SCRIPT="$T/safety.txt" "$B/broadsheet" || fail "safety run failed ($?)"
[ -f "$T/safety_ack.json" ] || fail "broadsheet missing passenger_ack.json deposit"
cmp -s "$T/safety_run/01_safety_not_parked.png" "$T/safety_run/02_after_ack.png" && fail "passenger tap did not dismiss broadsheet safety screen"

echo "== empty bundle safety test"
printf 'shot 01_empty\nkey back press\n' > "$T/empty.txt"
env G80_PARKED=1 G80_APP_DIR="$T/empty_app" G80_DATA_DIR="$T/empty_save" G80_LOG_DIR="$T/log" \
    G80_HEADLESS="$T/empty_run" G80_SCRIPT="$T/empty.txt" "$B/broadsheet" || fail "empty run failed"
[ -s "$T/empty_run/01_empty.png" ] || fail "missing empty screenshot"
tail -1 "$T/empty_run/proto.txt" | grep -q '^back-unhandled$' || fail "empty BACK must send back-unhandled"

echo "== target i686 cross-build + symcheck"
"$D/build.sh" target

echo "ALL BROADSHEET TESTS PASSED (screens: $T/run)"
