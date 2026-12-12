# Generates the Android launcher icon (original artwork): a tyre with a smoke
# trail and the letters DP. Usage: python3 tools/make_icon.py android/res
import math, os, sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

out = sys.argv[1] if len(sys.argv) > 1 else "android/res"
S = 512
img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(img)
# Rounded dark background with a warm sunset gradient at the bottom.
bg = Image.new("RGBA", (S, S))
bd = ImageDraw.Draw(bg)
for y in range(S):
    t = y / S
    c = (int(18 + 60 * t * t), int(16 + 22 * t * t), int(30 + 10 * t), 255)
    bd.line([(0, y), (S, y)], fill=c)
mask = Image.new("L", (S, S), 0)
ImageDraw.Draw(mask).rounded_rectangle([0, 0, S - 1, S - 1], radius=110, fill=255)
img.paste(bg, (0, 0), mask)
# Smoke trail.
smoke = Image.new("RGBA", (S, S), (0, 0, 0, 0))
sd = ImageDraw.Draw(smoke)
for i in range(14):
    r = 40 + i * 9
    x = 300 - i * 22
    y = 330 - i * 6 + int(10 * math.sin(i))
    sd.ellipse([x - r, y - r * 0.7, x + r, y + r * 0.7], fill=(230, 230, 240, 70 - i * 4))
smoke = smoke.filter(ImageFilter.GaussianBlur(10))
img = Image.alpha_composite(img, Image.composite(smoke, Image.new("RGBA", (S, S)), mask))
d = ImageDraw.Draw(img)
# Tyre.
cx, cy, R = 352, 344, 92
d.ellipse([cx - R, cy - R, cx + R, cy + R], fill=(20, 20, 24, 255))
d.ellipse([cx - 62, cy - 62, cx + 62, cy + 62], fill=(170, 172, 180, 255))
for k in range(5):
    a = k * 2 * math.pi / 5
    d.line([(cx, cy), (cx + 56 * math.cos(a), cy + 56 * math.sin(a))], fill=(90, 92, 100, 255), width=14)
d.ellipse([cx - 16, cy - 16, cx + 16, cy + 16], fill=(60, 60, 66, 255))
# Letters.
font = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", 190)
d.text((52, 40), "DP", font=font, fill=(255, 199, 64, 255))
for i in range(3):
    y = 270 + i * 26
    d.rounded_rectangle([40, y, 200 - i * 40, y + 12], radius=6, fill=(255, 199, 64, 200 - i * 50))
sizes = {"mdpi": 48, "hdpi": 72, "xhdpi": 96, "xxhdpi": 144, "xxxhdpi": 192}
for name, px in sizes.items():
    os.makedirs(f"{out}/mipmap-{name}", exist_ok=True)
    img.resize((px, px), Image.LANCZOS).save(f"{out}/mipmap-{name}/ic_launcher.png")
img.save(f"{out}/../icon_512.png")
print("icons written")
