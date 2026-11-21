#!/usr/bin/env python3
"""Generates the Strata Player icon set from one geometry definition (pure stdlib, no SVG renderer needed).

The mark: four slanted bands, the layers of a stream (wrapper, PES, essence, ancillary), warm to deep red,
on a dark tile. Small sizes use simplified marks (3 bands at 32 px, 2 at 16 px) so they stay crisp.

Outputs next to this script:
  strata-icon.svg, strata-wordmark.svg   vector masters (docs, web, future artwork work)
  strata-player.png                      512 px, used in-app (window icon, About dialog)
  hicolor/<n>x<n>/apps/strata-player.png Linux icon theme sizes (16..512)
  StrataPlayer.ico                       Windows (16, 24, 32, 48, 64, 128, 256; PNG entries)
  StrataPlayer.icns                      macOS (only when iconutil is available), Big Sur grid with margin
Run: python3 packaging/icons/make-icons.py
"""
import os, shutil, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))

# ---- geometry, in a 64x64 unit tile ------------------------------------------------------------
BG_TOP, BG_BOTTOM = (0x2A, 0x25, 0x22), (0x14, 0x11, 0x0F)
AMBER, ORANGE, RED, DEEP = (0xFB, 0xBF, 0x24), (0xF9, 0x73, 0x16), (0xEF, 0x44, 0x44), (0xB9, 0x1C, 0x1C)

BANDS = {
    4: [([(14.5, 12), (50.5, 12), (46.5, 20), (10.5, 20)], AMBER),
        ([(17.5, 23), (53.5, 23), (49.5, 31), (13.5, 31)], ORANGE),
        ([(14.5, 34), (50.5, 34), (46.5, 42), (10.5, 42)], RED),
        ([(17.5, 45), (41.5, 45), (37.5, 53), (13.5, 53)], DEEP)],
    3: [([(14, 11), (54, 11), (49, 22), (9, 22)], AMBER),
        ([(17, 26.5), (57, 26.5), (52, 37.5), (12, 37.5)], ORANGE),
        ([(14, 42), (46, 42), (41, 53), (9, 53)], RED)],
    2: [([(13, 12), (57, 12), (51, 28), (7, 28)], AMBER),
        ([(13, 36), (57, 36), (51, 52), (7, 52)], RED)],
}

def bands_for(px):
    return 2 if px <= 16 else 3 if px <= 32 else 4

def shapes(nbands, padded):
    """Shapes in 64-unit space. padded=True follows the macOS grid (824/1024 body, 100/1024 margin)."""
    if padded:
        o, s = 64 * 100 / 1024, 824 / 1024
    else:
        o, s = 0.0, 1.0
    t = lambda p: (o + p[0] * s, o + p[1] * s)
    out = [("rrect", (o, o, o + 64 * s, o + 64 * s), 64 * s * 0.225, (BG_TOP, BG_BOTTOM))]
    for pts, col in BANDS[nbands]:
        out.append(("poly", [t(p) for p in pts], col))
    return out

# ---- scanline rasterizer -----------------------------------------------------------------------
def span(shape, y):
    kind = shape[0]
    if kind == "rrect":
        (x0, y0, x1, y1), r = shape[1], shape[2]
        if y < y0 or y >= y1:
            return None
        dy = max(y0 + r - y, 0, y - (y1 - r))
        dx = r - (r * r - min(dy * dy, r * r)) ** 0.5 if dy > 0 else 0
        return x0 + dx, x1 - dx
    pts = shape[1]
    xs = []
    n = len(pts)
    for i in range(n):
        (ax, ay), (bx, by) = pts[i], pts[(i + 1) % n]
        if (ay <= y < by) or (by <= y < ay):
            xs.append(ax + (y - ay) * (bx - ax) / (by - ay))
    return (min(xs), max(xs)) if len(xs) >= 2 else None

def color_at(shape, y):
    if shape[0] == "rrect":
        (c0, c1), (y0, y1) = shape[3], (shape[1][1], shape[1][3])
        f = min(max((y - y0) / (y1 - y0), 0), 1)
        return tuple(c0[i] + (c1[i] - c0[i]) * f for i in range(3))
    return shape[2]

def render(px, padded=False, nbands=None, ss=4):
    """Returns RGBA rows (list of bytearrays) for a px x px icon."""
    shp = shapes(nbands or bands_for(px), padded)
    k = px / 64.0
    rows = []
    for py in range(px):
        acc = [[0.0, 0.0, 0.0, 0.0] for _ in range(px)]       # premultiplied, averaged over sub-rows
        for s in range(ss):
            yu = (py + (s + 0.5) / ss) / k
            r = [0.0] * px; g = [0.0] * px; b = [0.0] * px; a = [0.0] * px
            for sh in shp:
                sp = span(sh, yu)
                if not sp:
                    continue
                xa, xb = sp[0] * k, sp[1] * k
                cr, cg, cb = color_at(sh, yu)
                for x in range(max(int(xa), 0), min(int(xb) + 1, px)):
                    cov = min(xb, x + 1) - max(xa, x)
                    if cov <= 0:
                        continue
                    cov = min(cov, 1.0)
                    inv = 1 - cov
                    r[x] = r[x] * inv + cr * cov; g[x] = g[x] * inv + cg * cov
                    b[x] = b[x] * inv + cb * cov; a[x] = a[x] * inv + cov
            for x in range(px):
                if a[x]:
                    q = acc[x]; q[0] += r[x]; q[1] += g[x]; q[2] += b[x]; q[3] += a[x]
        row = bytearray()
        for q in acc:
            al = q[3] / ss
            if al <= 0:
                row += b"\0\0\0\0"; continue
            row += bytes([min(255, round(q[0] / ss / al)), min(255, round(q[1] / ss / al)),
                          min(255, round(q[2] / ss / al)), min(255, round(al * 255))])
        rows.append(row)
    return rows

def png(rows):
    px = len(rows)
    raw = b"".join(b"\0" + bytes(r) for r in rows)
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", px, px, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))

# ---- SVG masters -------------------------------------------------------------------------------
def hexc(c):
    return "#%02X%02X%02X" % tuple(int(v) for v in c)

def svg_mark(nbands=4, padded=False):
    shp = shapes(nbands, padded)
    (x0, y0, x1, y1), rad = shp[0][1], shp[0][2]
    out = ['<defs><linearGradient id="bg" x1="0" y1="0" x2="0" y2="1">'
           f'<stop offset="0" stop-color="{hexc(BG_TOP)}"/><stop offset="1" stop-color="{hexc(BG_BOTTOM)}"/>'
           '</linearGradient></defs>',
           f'<rect x="{x0:g}" y="{y0:g}" width="{x1 - x0:g}" height="{y1 - y0:g}" rx="{rad:g}" fill="url(#bg)"/>']
    for sh in shp[1:]:
        d = "M" + " L".join(f"{x:g} {y:g}" for x, y in sh[1]) + "Z"
        out.append(f'<path d="{d}" fill="{hexc(sh[2])}"/>')
    return "\n  ".join(out)

def write_svgs():
    icon = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width="512" height="512">\n  '
            + svg_mark() + "\n</svg>\n")
    open(os.path.join(HERE, "strata-icon.svg"), "w").write(icon)
    # Wordmark: mark + STRATA set wide, PLAYER small. Text uses Inter (bundled with the app); outline it in a
    # vector editor before using it outside environments that have Inter.
    word = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 300 64" width="600" height="128">\n'
            '  <g>\n  ' + svg_mark() + '\n  </g>\n'
            '  <text x="80" y="38" font-family="Inter, Helvetica, Arial, sans-serif" font-weight="600" font-size="30" '
            'letter-spacing="7" fill="#F5F0EA">STRATA</text>\n'
            '  <text x="81" y="56" font-family="Inter, Helvetica, Arial, sans-serif" font-weight="500" font-size="11" '
            'letter-spacing="6.2" fill="#F97316">PLAYER</text>\n</svg>\n')
    open(os.path.join(HERE, "strata-wordmark.svg"), "w").write(word)

# ---- outputs -----------------------------------------------------------------------------------
def main():
    write_svgs()
    cache = {}
    def get(px, padded=False):
        key = (px, padded)
        if key not in cache:
            cache[key] = png(render(px, padded))
        return cache[key]

    open(os.path.join(HERE, "strata-player.png"), "wb").write(get(512))

    hic = os.path.join(HERE, "hicolor")
    shutil.rmtree(hic, ignore_errors=True)
    for n in (16, 32, 48, 64, 128, 256, 512):
        d = os.path.join(hic, f"{n}x{n}", "apps"); os.makedirs(d)
        open(os.path.join(d, "strata-player.png"), "wb").write(get(n))

    sizes = (16, 24, 32, 48, 64, 128, 256)
    imgs = [get(n) for n in sizes]
    hdr = struct.pack("<HHH", 0, 1, len(sizes))
    off = 6 + 16 * len(sizes); dirs = b""; data = b""
    for n, im in zip(sizes, imgs):
        dirs += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(im), off + len(data))
        data += im
    open(os.path.join(HERE, "StrataPlayer.ico"), "wb").write(hdr + dirs + data)

    if shutil.which("iconutil"):
        tmp = tempfile.mkdtemp(); iset = os.path.join(tmp, "StrataPlayer.iconset"); os.makedirs(iset)
        for base in (16, 32, 128, 256, 512):
            open(os.path.join(iset, f"icon_{base}x{base}.png"), "wb").write(get(base, True))
            open(os.path.join(iset, f"icon_{base}x{base}@2x.png"), "wb").write(get(base * 2, True))
        subprocess.check_call(["iconutil", "-c", "icns", iset, "-o", os.path.join(HERE, "StrataPlayer.icns")])
        shutil.rmtree(tmp)
    else:
        print("iconutil not found: StrataPlayer.icns not regenerated", file=sys.stderr)
    print("icons written to", HERE)

if __name__ == "__main__":
    main()
