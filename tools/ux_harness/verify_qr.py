#!/usr/bin/env python3
"""Verify the QR page render from the host harness shots:
1. Decode the QR in 52_qrpage.png and check it equals the expected WIFI: string.
2. Pixel-sanity the AP / Dashboard / QR pages (not blank, expected ink coverage).
"""
import sys
import numpy as np
import cv2
from pyzbar.pyzbar import decode as zbar_decode

SHOTS = __import__("os").environ.get("SHOTS", "./shots")
# stub creds the harness pages show: SecureVault-1A2B / Xk7#mQ2v
EXPECT = "WIFI:S:SecureVault-1A2B;T:WPA;P:Xk7#mQ2v;H:false;;"

fail = 0

# ── 1. QR decode ────────────────────────────────────────────────────────────
img = cv2.imread(f"{SHOTS}/52_qrpage.png")
if img is None:
    print("FAIL: 52_qrpage.png unreadable"); sys.exit(1)
gray = cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)
res = zbar_decode(gray)
if not res:
    # retry once with a mild threshold + upscale, as a phone camera would cope
    _, th = cv2.threshold(gray, 128, 255, cv2.THRESH_BINARY)
    res = zbar_decode(cv2.resize(th, None, fx=2, fy=2, interpolation=cv2.INTER_NEAREST))
if not res:
    print("FAIL: no QR detected in 52_qrpage.png"); sys.exit(1)
text = res[0].data.decode()
ok = text == EXPECT
print(f"QR decoded     : {text!r}")
print(f"QR matches     : {'PASS' if ok else 'FAIL (expected ' + EXPECT + ')'}")
fail += 0 if ok else 1
# geometry: pyzbar's rect is the QR CONTENT area (33x33 modules, no quiet zone).
# canvas: 298px at TOP_MID y=84 (screen coords) + 8px png border, 4-mod quiet
# zone => content top = 84 + 4*(298/41) = 84 + 29 = 113 (+8 border = 121).
x, y, w, h = res[0].rect.left, res[0].rect.top, res[0].rect.width, res[0].rect.height
print(f"QR rect        : x={x} y={y} w={w} h={h}")
cx_ok = abs((x + w / 2) - (410 / 2 + 8)) <= 6
top_ok = abs(y - (84 + 8 + 4 * 298 / 41)) <= 6
mod_w = w / 33.0
scale_ok = 6.5 <= mod_w <= 8.0
print(f"QR geometry    : center={'PASS' if cx_ok else 'FAIL'} top={'PASS' if top_ok else 'FAIL'} "
      f"module={mod_w:.2f}px ({'PASS' if scale_ok else 'FAIL'})")
fail += 0 if (cx_ok and top_ok and scale_ok) else 1

# ── 2. page pixel sanity ────────────────────────────────────────────────────
for name, dark_ink in [("50_apinfo", None), ("51_dashinfo", None), ("52_qrpage", None)]:
    im = cv2.imread(f"{SHOTS}/{name}.png", cv2.IMREAD_GRAYSCALE)
    nonwhite = 1 - float((im > 200).mean())
    blank = nonwhite < 0.02
    print(f"{name:12s}  size={im.shape[1]}x{im.shape[0]}  ink={nonwhite:.2%}  "
          f"{'BLANK?!' if blank else 'ok'}")
    fail += 1 if blank else 0

# QR page: quiet zone = the 8px BAND between the decoded content rect and the
# plate edge (sample only the border ring, not the filled rect: the QR content
# itself is ~45% dark by design)
im = cv2.imread(f"{SHOTS}/52_qrpage.png", cv2.IMREAD_GRAYSCALE)
x, y, w, h = res[0].rect.left, res[0].rect.top, res[0].rect.width, res[0].rect.height
big = im[max(0, y - 10):y + h + 10, max(0, x - 10):x + w + 10]
inner = big[2:-2, 2:-2]                     # content + 6px of margin each side
band = np.ones_like(big, dtype=bool)
band[10:-10, 10:-10] = False                # only the outermost 10px frame
ring_vals = big[band]
white_share = float((ring_vals > 220).mean())
print(f"quiet zone wht : {white_share:.2%} (expect > 80%)  {'PASS' if white_share > 0.8 else 'FAIL'}")
fail += 0 if white_share > 0.8 else 1

sys.exit(fail)
