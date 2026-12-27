import sys, glob, os
from PIL import Image, ImageDraw
R = int(os.environ.get("CORNER_R", "56"))
for f in sorted(glob.glob('shots/*.ppm')):
    im = Image.open(f).convert('RGB')
    W, H = im.size
    mask = Image.new('L', (W, H), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, W - 1, H - 1], radius=R, fill=255)
    out = Image.new('RGB', (W + 16, H + 16), (38, 38, 44))      # grey "bezel" so the glass edge is visible
    out.paste(im, (8, 8), mask)
    out.save(f.replace('.ppm', '.png'))
print("converted", len(glob.glob('shots/*.png')))
