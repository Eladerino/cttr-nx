# Build the texswap file (prompts.bin) that turns CTTR's PS2 prompt glyphs into Switch ones.
# Usage: python build_swap.py <FRONTEND.RCF> <art_dir> <out.bin> [preview.png]
#   FRONTEND.RCF: from your own disc (COMMON/FRONTEND.RCF); read only to hash the PS2 tiles, nothing of it is written out.
#   art_dir: Kenney's "Input Prompts" pack, folder "Nintendo Switch/Double" (CC0, kenney.nl/assets/input-prompts).
#   art_dir holds one PNG per Switch glyph, named as in MAP below (RGBA, any size; fitted into the glyph box).
# The original payloads are read from the local FRONTEND.RCF only to hash them; prompts.bin holds hashes + new art only.
import sys, os, struct
sys.path.insert(0, os.path.dirname(__file__))
from gsswz import swizzle, unswizzle, clut_csm1
from PIL import Image

# FRONTEND.RCF chunk offset of the 0x19002 P3DI chunk -> (what it shows on PS2, Switch art file, box fill)
MAP = [
    (0x37a57, "triangle (Back)",  "switch_button_y.png"),
    (0x38339, "SELECT",           "switch_button_minus.png"),
    (0x3981b, "right stick",      "switch_stick_r.png"),
    (0x3a0fd, "R1",               "switch_button_r.png"),
    (0x3a9df, "cross",            "switch_button_a.png"),
    (0x3b2c1, "circle",           "switch_button_b.png"),
    (0x3bba3, "triangle",         "switch_button_y.png"),
    (0x3c485, "square",           "switch_button_x.png"),
    (0x3cd67, "left stick",       "switch_stick_l.png"),
    (0x3d649, "d-pad",            "switch_dpad.png"),
]

# layout 1 (buttons by position): the Switch button in the PS2 button's place
POSITIONAL = {"switch_button_a.png": "switch_button_b.png", "switch_button_b.png": "switch_button_a.png",
              "switch_button_x.png": "switch_button_y.png", "switch_button_y.png": "switch_button_x.png"}

def fnv64(b):
    h = 0xcbf29ce484222325
    for x in b: h = ((h ^ x) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h

def header(r, c):
    assert r[c + 16:c + 20] == b"P3DI", hex(c)
    typ, w, h, bpp, pal, pix = struct.unpack_from("<6I", r, c + 20)
    return w, h, bpp, pal, pix, c + 44

def fit(img, w, h, margin):
    img = img.convert("RGBA")
    img = img.crop(img.getbbox())  # Kenney's art has padding around it: fill the glyph box like the PS2 tiles do
    bw, bh = w - 2 * margin, h - 2 * margin
    s = min(bw / img.width, bh / img.height)
    nw, nh = max(1, round(img.width * s)), max(1, round(img.height * s))
    # resize premultiplied so transparent edges don't bleed dark
    pm = Image.new("RGBA", img.size)
    px = [(r * a // 255, g * a // 255, b * a // 255, a) for r, g, b, a in img.getdata()]
    pm.putdata(px)
    pm = pm.resize((nw, nh), Image.LANCZOS)
    un = [((r * 255 // a) if a else 0, (g * 255 // a) if a else 0, (b * 255 // a) if a else 0, a) for r, g, b, a in pm.getdata()]
    pm.putdata(un)
    out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    out.paste(pm, ((w - nw) // 2, (h - nh) // 2))
    return out

def dilate_colors(img):
    # give fully transparent pixels the colour of an opaque neighbour, so bilinear filtering doesn't pull in black
    w, h = img.size
    px = img.load()
    for _ in range(3):
        upd = {}
        for y in range(h):
            for x in range(w):
                if px[x, y][3]: continue
                for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                    xx, yy = x + dx, y + dy
                    if 0 <= xx < w and 0 <= yy < h and px[xx, yy][3]:
                        r, g, b, _ = px[xx, yy]; upd[(x, y)] = (r, g, b, 0); break
        for k, v in upd.items(): px[k] = v
    return img

def shared_palette(imgs):
    # one palette for every tile: a layout change then only swaps pixel blocks, never a palette (a CLUT the game keeps
    # resident in the GS stays right for the new picture too)
    tw = max(i.width for i in imgs)
    comp = Image.new("RGBA", (tw, sum(i.height for i in imgs)), (0, 0, 0, 0))
    y = 0
    for i in imgs:
        comp.paste(i, (0, y)); y += i.height
    q = comp.quantize(256, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE)
    pal = q.getpalette("RGBA")[:1024]
    return pal + [0] * (1024 - len(pal))

def encode(img, w, h, bpp, pal):
    assert bpp == 8
    import numpy as np
    P = np.array(pal, dtype=np.int32).reshape(256, 4)
    X = np.array(img, dtype=np.int32).reshape(-1, 4)
    d = ((X[:, None, :] - P[None, :, :]) ** 2).sum(axis=2)
    idx = [int(v) for v in d.argmin(axis=1)]
    # flip vertically (the game's images are stored bottom row first)
    rows = [idx[y * w:(y + 1) * w] for y in range(h)][::-1]
    idx = [v for row in rows for v in row]
    stored_pal = bytearray(1024)
    for i in range(256):
        r, g, b, a = pal[4 * i:4 * i + 4]
        j = clut_csm1(i)  # palette entry i is stored at position csm1(i)
        stored_pal[4 * j:4 * j + 4] = bytes((r, g, b, (a * 128 + 127) // 255))
    return bytes(stored_pal) + swizzle(idx, w, h, 8)

def decode_payload(payload, w, h):
    pal, pix = payload[:1024], payload[1024:]
    idx = unswizzle(pix, w, h, 8)
    cols = [tuple(pal[4 * clut_csm1(i):4 * clut_csm1(i) + 4]) for i in range(256)]
    im = Image.new("RGBA", (w, h))
    im.putdata([(c[0], c[1], c[2], min(255, c[3] * 2)) for c in (cols[i] for i in idx)])
    return im.transpose(Image.FLIP_TOP_BOTTOM)

def main():
    frontend, art, out = sys.argv[1], sys.argv[2], sys.argv[3]
    r = open(frontend, "rb").read()
    entries, previews, previews2, seen = [], [], [], set()
    fitted = {}
    for c, what, fn in MAP:
        w = header(r, c)[0]
        for name in (fn, POSITIONAL.get(fn, fn)):
            if (name, w) not in fitted:
                fitted[(name, w)] = dilate_colors(fit(Image.open(os.path.join(art, name)), w, w, 2 if w == 32 else 17))
    PAL = shared_palette(list(fitted.values()))
    for c, what, fn in MAP:
        w, h, bpp, pal, pix, po = header(r, c)
        orig = r[po:po + pal + pix]
        hsh = fnv64(orig)
        news = []
        for layout, name in enumerate((fn, POSITIONAL.get(fn, fn))):
            img = fitted[(name, w)]
            new = encode(img, w, h, bpp, PAL)
            assert len(new) == len(orig)
            news.append(new)
            previews.append((what, decode_payload(orig, w, h), decode_payload(new, w, h))) if layout == 0 else previews2.append(decode_payload(new, w, h))
        if hsh in seen: continue  # the two triangle tiles are identical
        seen.add(hsh)
        entries.append((len(orig), pal, hsh, news))
        print(f"{what:16s} {w}x{h} payload {len(orig)} hash {hsh:016x} <- {fn} / {POSITIONAL.get(fn, fn)}")
    with open(out, "wb") as f:
        f.write(b"TXSW0002" + struct.pack("<II", len(entries), 2))
        for n, pal, hsh, news in entries: f.write(struct.pack("<IIQ", n, pal, hsh) + b"".join(news))
    print("wrote", out, os.path.getsize(out), "bytes,", len(entries), "entries")
    if len(sys.argv) > 4:  # before/after preview, 4x
        S = 4
        sheet = Image.new("RGBA", (len(previews) * (64 * S + 8), 3 * (64 * S + 8)), (40, 40, 60, 255))
        for i, (what, a, b) in enumerate(previews):
            for row, im in enumerate((a, b, previews2[i])):
                big = im.resize((im.width * S, im.height * S), Image.NEAREST)
                sheet.alpha_composite(big, (i * (64 * S + 8) + 4, row * (64 * S + 8) + 4))
        sheet.save(sys.argv[4])

if __name__ == "__main__":
    main()
