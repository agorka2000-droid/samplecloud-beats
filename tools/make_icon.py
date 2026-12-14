"""SampleCloud Beats app icon: a dark chassis with 2x2 pads, one lit in the editor's accent blue.

Usage: python tools/make_icon.py resources/icon [preview.png]  (needs Pillow)
Writes beats.ico (Windows), beats.icns (macOS) and beats_1024.png."""
import math, sys
from PIL import Image, ImageDraw, ImageFilter, ImageChops

OUT = sys.argv[1]

def hexc(h, a=255):
    return ((h >> 16) & 255, (h >> 8) & 255, h & 255, a)

def vgrad(w, h, top, bottom):
    g = Image.new("RGBA", (1, h))
    for y in range(h):
        t = y / max(1, h - 1)
        g.putpixel((0, y), tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(4)))
    return g.resize((w, h))

def rmask(size, box, r):
    m = Image.new("L", size, 0)
    ImageDraw.Draw(m).rounded_rectangle(box, r, fill=255)
    return m

def paste_grad(img, box, r, top, bottom):
    x0, y0, x1, y1 = [int(v) for v in box]
    g = vgrad(x1 - x0, y1 - y0, top, bottom)
    m = rmask((x1 - x0, y1 - y0), (0, 0, x1 - x0 - 1, y1 - y0 - 1), r)
    img.paste(g, (x0, y0), m)

def render(S, small=False):
    """The icon drawn at 4x and taken down to S."""
    k = 4
    W = S * k
    img = Image.new("RGBA", (W, W), (0, 0, 0, 0))
    # the chassis: macOS-like rounded square with a margin, its own shadow
    m = W * (0.0 if small else 0.085)
    r = (W - 2 * m) * 0.225
    if not small:
        sh = Image.new("RGBA", (W, W), (0, 0, 0, 0))
        ImageDraw.Draw(sh).rounded_rectangle((m, m + W * 0.012, W - m, W - m + W * 0.012), r, fill=(0, 0, 0, 150))
        img = Image.alpha_composite(img, sh.filter(ImageFilter.GaussianBlur(W * 0.018)))
    paste_grad(img, (m, m, W - m, W - m), r, hexc(0x34373c), hexc(0x141517))
    # a fine light rim at the top edge
    rim = Image.new("RGBA", (W, W), (0, 0, 0, 0))
    d = ImageDraw.Draw(rim)
    d.rounded_rectangle((m, m, W - m, W - m), r, outline=(255, 255, 255, 34), width=max(1, int(W * 0.004)))
    fade = vgrad(W, W, (255, 255, 255, 255), (255, 255, 255, 0)).split()[3]
    rim.putalpha(ImageChops.multiply(rim.split()[3], fade))
    img = Image.alpha_composite(img, rim)

    # the pads: 2x2
    inner = W - 2 * m
    pad_m = inner * (0.13 if not small else 0.12)
    gap = inner * (0.075 if not small else 0.09)
    ps = (inner - 2 * pad_m - gap) / 2
    pr = ps * 0.16
    lit = (0, 1)  # column, row: bottom-left, like A01
    accent = hexc(0x7cc4ff)
    for row in range(2):
        for col in range(2):
            x0 = m + pad_m + col * (ps + gap)
            y0 = m + pad_m + row * (ps + gap)
            box = (x0, y0, x0 + ps, y0 + ps)
            if (col, row) == lit:
                # the glow around the lit pad
                glow = Image.new("RGBA", (W, W), (0, 0, 0, 0))
                ImageDraw.Draw(glow).rounded_rectangle(box, pr, fill=accent[:3] + (170,))
                img = Image.alpha_composite(img, glow.filter(ImageFilter.GaussianBlur(W * 0.045)))
                paste_grad(img, box, pr, hexc(0x9fd6ff), hexc(0x3f8fd6))
                if S >= 64:
                    # a waveform across it, as the LCD draws a sound
                    wave = Image.new("RGBA", (W, W), (0, 0, 0, 0))
                    wd = ImageDraw.Draw(wave)
                    cx0, cx1 = x0 + ps * 0.14, x0 + ps * 0.86
                    cy = y0 + ps * 0.56
                    n = 9
                    bw = (cx1 - cx0) / (n * 1.9)
                    for i in range(n):
                        t = i / (n - 1)
                        amp = ps * 0.30 * math.exp(-t * 2.4) * (0.55 + 0.45 * abs(math.sin(i * 1.7 + 0.6)))
                        amp = max(amp, ps * 0.035)
                        bx = cx0 + (cx1 - cx0) * t - bw / 2
                        wd.rounded_rectangle((bx, cy - amp, bx + bw, cy + amp), bw / 2, fill=(255, 255, 255, 235))
                    img = Image.alpha_composite(img, wave)
                # the pad's top sheen
                sheen = Image.new("RGBA", (W, W), (0, 0, 0, 0))
                ImageDraw.Draw(sheen).rounded_rectangle((x0, y0, x0 + ps, y0 + ps * 0.5), pr, fill=(255, 255, 255, 40))
                img = Image.alpha_composite(img, sheen)
            else:
                paste_grad(img, box, pr, hexc(0x45484e), hexc(0x2a2c30))
                hl = Image.new("RGBA", (W, W), (0, 0, 0, 0))
                ImageDraw.Draw(hl).rounded_rectangle(box, pr, outline=(255, 255, 255, 30), width=max(1, int(W * 0.004)))
                img = Image.alpha_composite(img, hl)
            if S >= 64:
                # the LED in the pad's corner
                lr = ps * 0.045
                lx, ly = x0 + ps - ps * 0.13, y0 + ps * 0.13
                col_led = (255, 255, 255, 255) if (col, row) == lit else (110, 116, 124, 255)
                ImageDraw.Draw(img).ellipse((lx - lr, ly - lr, lx + lr, ly + lr), fill=col_led)
    return img.resize((S, S), Image.LANCZOS)

big = {s: render(s, small=s <= 32) for s in (16, 24, 32, 48, 64, 128, 256, 512, 1024)}
big[1024].save(OUT + "/beats_1024.png")
# Windows: the 256 one holds the rest
big[256].save(OUT + "/beats.ico", sizes=[(s, s) for s in (16, 24, 32, 48, 64, 128, 256)],
              append_images=[big[s] for s in (16, 24, 32, 48, 64, 128)])
big[1024].save(OUT + "/beats.icns", append_images=[big[s] for s in (16, 32, 64, 128, 256, 512)])
# a preview of the small ones, if asked for
if len(sys.argv) < 3:
    print("ok")
    sys.exit(0)
sheet = Image.new("RGBA", (16 + 24 + 32 + 48 + 64 + 128 + 70, 140), (30, 30, 30, 255))
x = 5
for s in (16, 24, 32, 48, 64, 128):
    sheet.alpha_composite(big[s], (x, 70 - s // 2))
    x += s + 10
sheet.save(sys.argv[2])
print("ok")
