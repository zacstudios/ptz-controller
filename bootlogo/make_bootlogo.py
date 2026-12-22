# Builds the 800x600 boot screen: MGC Studio / PTZ CONTROLLER.
# Output: baseline JPEG, 4:4:4 (same format as the factory logo), under 128 KB.
# The bootloader shows an 800x600 picture stretched across a 16:9 screen, so the
# design is drawn at 16:9 (1067x600) and squeezed to 800x600; on screen it is
# stretched back to its true proportions.
#   python3 make_bootlogo.py logo.png out.jpg [center|side]
import sys
from PIL import Image, ImageDraw, ImageFont

src, out = sys.argv[1], sys.argv[2]
layout = sys.argv[3] if len(sys.argv) > 3 else "center"
W, H = 1067, 600          # design canvas (16:9)
OUT_W, OUT_H = 800, 600   # what the bootloader expects
NAVY, GREY = (24, 38, 72), (110, 120, 138)
ORANGE, RED, BLUE = (232, 120, 23), (216, 38, 30), (3, 148, 222)
AVENIR = "/System/Library/Fonts/Avenir Next.ttc"

def face(name):
    for i in range(16):
        try:
            f = ImageFont.truetype(AVENIR, 10, index=i)
        except Exception:
            break
        if " ".join(f.getname()) == name:
            return i
    return 0
BOLD, DEMI, MED = face("Avenir Next Bold"), face("Avenir Next Demi Bold"), face("Avenir Next Medium")

# very light, almost white background with a faint cool gradient
img = Image.new("RGB", (W, H))
d = ImageDraw.Draw(img)
top, bottom = (255, 255, 255), (236, 240, 246)
for y in range(H):
    t = y / (H - 1)
    d.line([(0, y), (W, y)], fill=tuple(round(top[i] + (bottom[i] - top[i]) * t) for i in range(3)))

logo = Image.open(src).convert("RGBA")

def text_w(s, f, sp=0):
    return sum(d.textlength(c, font=f) for c in s) + sp * (len(s) - 1)

def draw(s, f, x, y, fill, sp=0):
    for c in s:
        d.text((x, y), c, font=f, fill=fill)
        x += d.textlength(c, font=f) + sp

def tri(x, y, w, h):
    for i, c in enumerate((ORANGE, RED, BLUE)):
        d.rectangle([x + i * w // 3, y, x + (i + 1) * w // 3 - 1, y + h - 1], fill=c)

if layout == "center":
    ls = 290
    lg = logo.resize((ls, ls), Image.LANCZOS)
    img.paste(lg, ((W - ls) // 2, 52), lg)
    f = ImageFont.truetype(AVENIR, 42, index=DEMI)
    s = "MGC Studio"
    draw(s, f, (W - text_w(s, f)) / 2, 372, NAVY)
    tri((W - 90) // 2, 438, 90, 3)
    f2 = ImageFont.truetype(AVENIR, 18, index=MED)
    s2 = "PTZ CONTROLLER"
    draw(s2, f2, (W - text_w(s2, f2, 7)) / 2, 456, GREY, 7)
else:
    ls = 290
    lg = logo.resize((ls, ls), Image.LANCZOS)
    img.paste(lg, (56, (H - ls) // 2 - 6), lg)
    d.line([(384, 180), (384, 410)], fill=(210, 216, 226), width=2)
    x = 414
    f = ImageFont.truetype(AVENIR, 44, index=BOLD)
    draw("MGC Studio", f, x, 243, NAVY)
    tri(x + 3, 318, 90, 4)
    f2 = ImageFont.truetype(AVENIR, 19, index=MED)
    draw("PTZ CONTROLLER", f2, x + 2, 338, GREY, 6)

# thin brand bar along the bottom edge
tri(0, H - 6, W, 6)

img = img.resize((OUT_W, OUT_H), Image.LANCZOS)
for q in (92, 90, 88, 85, 80):
    img.save(out, "JPEG", quality=q, subsampling=0, progressive=False, optimize=False)
    n = len(open(out, "rb").read())
    if n < 115000:
        break
print(layout, "quality", q, "bytes", n)
