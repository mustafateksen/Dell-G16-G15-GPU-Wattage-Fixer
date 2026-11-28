"""Generate DNFix icon: dark rounded tile, gradient 270-degree gauge ring, lightning bolt."""
import math
import sys
from PIL import Image, ImageDraw, ImageFilter

def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(len(a)))

MINT = (52, 227, 160)
CYAN = (56, 189, 248)

def render(size, ring=True):
    S = 1024  # supersample
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))

    # tile with vertical gradient
    tile = Image.new("RGBA", (S, S))
    td = ImageDraw.Draw(tile)
    for y in range(S):
        td.line([(0, y), (S, y)], fill=lerp((32, 37, 48, 255), (12, 14, 19, 255), y / S))
    mask = Image.new("L", (S, S), 0)
    pad = 40 if size > 32 else 0
    ImageDraw.Draw(mask).rounded_rectangle([pad, pad, S - pad, S - pad], radius=230, fill=255)
    img.paste(tile, (0, 0), mask)

    cx = cy = S / 2
    if ring:
        R = 330 if size > 32 else 360
        w = 74 if size > 32 else 120
        # track
        d = ImageDraw.Draw(img)
        d.arc([cx - R, cy - R, cx + R, cy + R], 135, 405, fill=(40, 46, 58, 255), width=w)
        # gradient value arc (draw segments), with glow
        glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
        gd = ImageDraw.Draw(glow)
        arc = Image.new("RGBA", (S, S), (0, 0, 0, 0))
        ad = ImageDraw.Draw(arc)
        steps = 120
        sweep = 270 * 0.82
        for i in range(steps):
            a0 = 135 + sweep * i / steps
            a1 = 135 + sweep * (i + 1) / steps + 0.6
            c = lerp(MINT, CYAN, i / steps) + (255,)
            ad.arc([cx - R, cy - R, cx + R, cy + R], a0, a1, fill=c, width=w)
            gd.arc([cx - R, cy - R, cx + R, cy + R], a0, a1, fill=c[:3] + (150,), width=w + 40)
        # round caps
        for ang, col in ((135, MINT), (135 + sweep, CYAN)):
            r = math.radians(ang)
            px, py = cx + (R - w / 2) * math.cos(r), cy + (R - w / 2) * math.sin(r)
            ad.ellipse([px - w / 2, py - w / 2, px + w / 2, py + w / 2], fill=col + (255,))
        glow = glow.filter(ImageFilter.GaussianBlur(38))
        img = Image.alpha_composite(img, Image.composite(glow, Image.new("RGBA", (S, S)), mask))
        img = Image.alpha_composite(img, arc)

    # lightning bolt
    k = 1.0 if ring else 1.95
    bolt = [(40, -230), (-120, 30), (-10, 30), (-50, 230), (120, -40), (5, -40), (60, -230)]
    pts = [(cx + x * k, cy + y * k) for x, y in bolt]
    bl = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    bd = ImageDraw.Draw(bl)
    bd.polygon(pts, fill=(255, 255, 255, 255))
    grad = Image.new("RGBA", (S, S))
    gg = ImageDraw.Draw(grad)
    for y in range(S):
        gg.line([(0, y), (S, y)], fill=lerp((255, 255, 255, 255), (190, 250, 225, 255), y / S) if ring else lerp((120, 255, 200, 255), (56, 210, 250, 255), y / S))
    bolt_img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    bolt_img.paste(grad, (0, 0), bl.split()[3])
    shadow = bl.filter(ImageFilter.GaussianBlur(18))
    sh = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    sh.paste((0, 0, 0, 120), (0, 14), shadow.split()[3])
    img = Image.alpha_composite(img, sh)
    img = Image.alpha_composite(img, bolt_img)
    return img.resize((size, size), Image.LANCZOS)

if __name__ == "__main__":
    out = sys.argv[1]
    sizes = [256, 128, 64, 48, 32, 24, 20, 16]
    imgs = [render(s, ring=s >= 24) for s in sizes]
    imgs[0].save(out, format="ICO", sizes=[(s, s) for s in sizes], append_images=imgs[1:])
    imgs[0].save(out.replace(".ico", "_256.png"))
    imgs[-1].resize((128, 128), Image.NEAREST).save(out.replace(".ico", "_16_preview.png"))
