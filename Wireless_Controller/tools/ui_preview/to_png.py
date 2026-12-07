"""Convert the UI preview's .ppm screenshots to .png and build a contact sheet.

    py tools/ui_preview/to_png.py <dir>
"""
import glob
import os
import sys

from PIL import Image, ImageDraw

out = sys.argv[1] if len(sys.argv) > 1 else "."
files = sorted(glob.glob(os.path.join(out, "*.ppm")))
images = []
for f in files:
    img = Image.open(f).convert("RGB")
    png = f[:-4] + ".png"
    img.save(png)
    os.remove(f)
    images.append((os.path.basename(png)[:-4], img))

if images:
    cols = 6
    # cells fit the largest shot, so rotated (landscape) screenshots aren't cropped
    w = max(img.width for _, img in images)
    h = max(img.height for _, img in images)
    label = 16
    rows = (len(images) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * (w + 8), rows * (h + label + 8)), (40, 40, 40))
    draw = ImageDraw.Draw(sheet)
    for i, (name, img) in enumerate(images):
        x = (i % cols) * (w + 8)
        y = (i // cols) * (h + label + 8)
        draw.text((x + 2, y + 2), name, fill=(220, 220, 220))
        sheet.paste(img, (x, y + label))
    sheet.save(os.path.join(out, "contact_sheet.png"))
print(f"converted {len(images)} screenshots")
