#!/bin/sh
# Render the reference pictures in docs/design (needs Node with Playwright and
# a Python with Pillow in $PYTHON).  Exact values are in docs/DESIGN.md.
set -e
cd "$(dirname "$0")/../.."
out=docs/design
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
shot() { node tools/assets/shot.js "$@"; }
for scene in desktop menu launcher login control components; do
    for theme in light dark; do
        shot "assets/mockups/index.html?scene=$scene&theme=$theme&smooth=1" "$tmp/$scene-$theme.png"
    done
done
for kind in symbols apps files; do
    python3 tools/assets/sheet.py $kind "$tmp/$kind.html"
done
shot "$tmp/symbols.html" "$tmp/sheet-symbols.png" 1330 1290
shot "$tmp/apps.html" "$tmp/sheet-apps.png" 1310 1480
shot "$tmp/files.html" "$tmp/sheet-files.png" 1310 840
python3 tools/assets/sheet.py cursors "$tmp/cursors.html" luma
shot "$tmp/cursors.html" "$tmp/sheet-cursors.png" 1040 640
"${PYTHON:-python3}" - "$tmp" "$out" <<'PY'
import os, sys
from PIL import Image
source, target = sys.argv[1:]
os.makedirs(target, exist_ok=True)
for name in sorted(os.listdir(source)):
    if name.endswith(".png"):
        picture = Image.open(os.path.join(source, name)).convert("RGB")
        if name.startswith(("sheet-symbols", "sheet-cursors")):
            picture = picture.quantize(256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
        picture.save(os.path.join(target, name), optimize=True)
        print("%-24s %4d KB" % (name, os.path.getsize(os.path.join(target, name)) // 1024))
scenes = ["horizon", "dunes", "tide", "aperture"]
sheet = Image.new("RGB", (4 * 330 + 10, 430), "#262523")
for i, scene in enumerate(scenes):
    for j, mode in enumerate(("light", "dark")):
        sheet.paste(Image.open("assets/dist/Wallpapers/thumbnails/%s-%s.jpg" % (scene, mode)), (10 + 330 * i, 10 + 210 * j))
sheet.save(os.path.join(target, "sheet-wallpapers.jpg"), quality=88)
PY
