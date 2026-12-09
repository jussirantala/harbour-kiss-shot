#!/usr/bin/env python3
"""Generate the harbour-kiss-shot app icons as PNGs (stdlib only).

Design: transparent background, pink ball (filled circle, radius 0.46*N,
soft darker edge), white inner disc (radius 0.2*N) slightly up-left of
centre, and a small white highlight dot at the top-left.  Edges are
antialiased with 4x4 supersampling.
"""

import os
import struct
import zlib

SIZES = (86, 108, 128, 172)
SS = 4  # supersampling factor per axis

# Geometry in normalized [0,1] coordinates (y down).
BALL_CENTER = (0.50, 0.50)
BALL_RADIUS = 0.46
BALL_EDGE = 0.02          # width of the soft darker edge band
DISC_CENTER = (0.42, 0.42)
DISC_RADIUS = 0.20
DOT_CENTER = (0.22, 0.28)
DOT_RADIUS = 0.035

PINK = (0xE8, 0x48, 0x7A)
PINK_DARK = (0xA8, 0x2E, 0x56)
WHITE = (0xFF, 0xFF, 0xFF)


def clamp01(x):
    return 0.0 if x < 0.0 else (1.0 if x > 1.0 else x)


def coverage(dist, radius):
    """1 inside, 0 outside, linear ramp within one pixel handled by SS."""
    return clamp01((radius - dist) / 0.004 + 0.5)


def sample(x, y):
    """Colour+alpha at one supersample point, front-to-back compositing."""
    # Ball layer.
    dx = x - BALL_CENTER[0]
    dy = y - BALL_CENTER[1]
    d = (dx * dx + dy * dy) ** 0.5
    a = coverage(d, BALL_RADIUS)
    if a <= 0.0:
        return (0, 0, 0, 0.0)
    # Soft darker edge: darken over the band near the rim.
    t = clamp01((BALL_RADIUS - d) / BALL_EDGE)
    r = PINK_DARK[0] + (PINK[0] - PINK_DARK[0]) * t
    g = PINK_DARK[1] + (PINK[1] - PINK_DARK[1]) * t
    b = PINK_DARK[2] + (PINK[2] - PINK_DARK[2]) * t

    # White inner disc.
    dx = x - DISC_CENTER[0]
    dy = y - DISC_CENTER[1]
    a2 = coverage((dx * dx + dy * dy) ** 0.5, DISC_RADIUS)
    if a2 > 0.0:
        r += (WHITE[0] - r) * a2
        g += (WHITE[1] - g) * a2
        b += (WHITE[2] - b) * a2

    # Small white highlight dot, top-left.
    dx = x - DOT_CENTER[0]
    dy = y - DOT_CENTER[1]
    a3 = coverage((dx * dx + dy * dy) ** 0.5, DOT_RADIUS)
    if a3 > 0.0:
        r += (WHITE[0] - r) * a3
        g += (WHITE[1] - g) * a3
        b += (WHITE[2] - b) * a3

    return (r / 255.0, g / 255.0, b / 255.0, a)


def render(n):
    rows = bytearray()
    for py in range(n):
        rows.append(0)  # PNG filter: None
        for px in range(n):
            acc = [0.0, 0.0, 0.0, 0.0]
            for sy in range(SS):
                for sx in range(SS):
                    x = (px + (sx + 0.5) / SS) / n
                    y = (py + (sy + 0.5) / SS) / n
                    r, g, b, a = sample(x, y)
                    # Premultiplied accumulation, then unpremultiply.
                    acc[0] += r * a
                    acc[1] += g * a
                    acc[2] += b * a
                    acc[3] += a
            cnt = SS * SS
            alpha = acc[3] / cnt
            if alpha <= 0.0:
                rows.extend((0, 0, 0, 0))
                continue
            r = round(clamp01(acc[0] / acc[3]) * 255)
            g = round(clamp01(acc[1] / acc[3]) * 255)
            b = round(clamp01(acc[2] / acc[3]) * 255)
            rows.extend((r, g, b, round(alpha * 255)))
    return bytes(rows)


def chunk(tag, data):
    return (struct.pack(">I", len(data)) + tag + data
            + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))


def write_png(path, n, raw):
    ihdr = struct.pack(">IIBBBBB", n, n, 8, 6, 0, 0, 0)  # 8-bit RGBA
    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", ihdr)
           + chunk(b"IDAT", zlib.compress(raw, 9))
           + chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    repo = os.path.dirname(here)
    for n in SIZES:
        out_dir = os.path.join(repo, "icons", "%dx%d" % (n, n))
        os.makedirs(out_dir, exist_ok=True)
        out = os.path.join(out_dir, "harbour-kiss-shot.png")
        write_png(out, n, render(n))
        print("wrote", out)


if __name__ == "__main__":
    main()