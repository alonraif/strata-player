#!/usr/bin/env python3
"""Generates the placeholder LiveU Player icon set (pure stdlib).

Outputs next to this script: liveu-player.png (512), LiveUPlayer.ico, and
(macOS only, needs iconutil) LiveUPlayer.icns. Replace with official artwork
by dropping in real files of the same names.
"""
import os, struct, subprocess, sys, zlib, shutil, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))

def render(size):
    ss = 3
    bg = (0, 119, 200)      # blue
    bg2 = (0, 60, 120)
    r = size * 0.22
    cx0, cy0, cx1, cy1 = 0, 0, size, size
    # play triangle
    tri = [(size * .36, size * .27), (size * .36, size * .73), (size * .74, size * .5)]
    def in_tri(x, y):
        def s(p, q, a, b):
            return (p[0]-b[0])*(q[1]-b[1]) - (q[0]-b[0])*(p[1]-b[1])
        d1 = s((x, y), tri[0], tri[1], tri[0]) if False else None
        (x1,y1),(x2,y2),(x3,y3) = tri
        d1 = (x-x2)*(y1-y2) - (x1-x2)*(y-y2)
        d2 = (x-x3)*(y2-y3) - (x2-x3)*(y-y3)
        d3 = (x-x1)*(y3-y1) - (x3-x1)*(y-y1)
        neg = d1 < 0 or d2 < 0 or d3 < 0
        pos = d1 > 0 or d2 > 0 or d3 > 0
        return not (neg and pos)
    def in_round(x, y):
        dx = max(r - x, 0, x - (size - r)); dy = max(r - y, 0, y - (size - r))
        return dx*dx + dy*dy <= r*r
    rows = []
    for py in range(size):
        row = bytearray([0])
        for px in range(size):
            a = 0; wr = 0
            for sy in range(ss):
                for sx in range(ss):
                    x = px + (sx + .5) / ss; y = py + (sy + .5) / ss
                    if in_round(x, y):
                        a += 1
                        if in_tri(x, y): wr += 1
            t = py / size
            base = tuple(int(bg[i] * (1-t) + bg2[i] * t) for i in range(3))
            n = ss * ss
            if a == 0:
                row += bytes((0, 0, 0, 0)); continue
            wf = wr / a
            col = tuple(int(base[i] * (1-wf) + 255 * wf) for i in range(3))
            row += bytes(col + (int(255 * a / n),))
        rows.append(bytes(row))
    raw = b"".join(rows)
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))

def main():
    cache = {}
    def png(s):
        if s not in cache: cache[s] = render(s)
        return cache[s]
    open(os.path.join(HERE, "liveu-player.png"), "wb").write(png(512))
    sizes = [16, 32, 48, 256]
    entries = [(s, png(s)) for s in sizes]
    hdr = struct.pack("<HHH", 0, 1, len(entries))
    off = 6 + 16 * len(entries); dirs = b""; data = b""
    for s, d in entries:
        dirs += struct.pack("<BBBBHHII", s % 256, s % 256, 0, 0, 1, 32, len(d), off + len(data))
        data += d
    open(os.path.join(HERE, "LiveUPlayer.ico"), "wb").write(hdr + dirs + data)
    if shutil.which("iconutil"):
        tmp = tempfile.mkdtemp(suffix=".iconset")
        for s in (16, 32, 128, 256, 512):
            open(f"{tmp}/icon_{s}x{s}.png", "wb").write(png(s))
            open(f"{tmp}/icon_{s}x{s}@2x.png", "wb").write(png(s * 2))
        subprocess.check_call(["iconutil", "-c", "icns", tmp, "-o", os.path.join(HERE, "LiveUPlayer.icns")])
        shutil.rmtree(tmp)
    else:
        print("iconutil not found: skipped .icns", file=sys.stderr)

if __name__ == "__main__":
    main()
