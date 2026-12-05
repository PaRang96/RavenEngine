"""Writes a sample decal picture for a DecalComponent's Texture (docs/VisualQualityDesign.md, V8).

    python scripts/MakeDecalTexture.py <output.png> [selection-ring] [--size 256]

A decal picture is an RGBA PNG whose alpha is the decal's coverage; the decal's color tints it. "selection-ring" is
the sample selection circle: a white ring near the edge over a faint fill, soft at every edge so it stays smooth when
magnified. Give the PNG a sidecar with "color-space srgb".
"""

import argparse
import math
import struct
import zlib
from pathlib import Path


def smooth(edge0, edge1, x):
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


def selection_ring(u, v):
    # Distance from the center, 1 at the picture's edge.
    r = math.hypot(u, v)
    ring = smooth(0.76, 0.80, r) * (1.0 - smooth(0.90, 0.94, r))
    fill = 0.12 * (1.0 - smooth(0.76, 0.80, r))
    return 1.0, 1.0, 1.0, max(ring, fill)


def png(width, height, rows):
    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + bytes(row) for row in rows)
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("output", type=Path)
    parser.add_argument("style", nargs="?", choices=("selection-ring",), default="selection-ring")
    parser.add_argument("--size", type=int, default=256, choices=(64, 128, 256, 512))
    args = parser.parse_args()
    n = args.size
    rows = []
    for y in range(n):
        row = []
        for x in range(n):
            u = (x + 0.5) / n * 2.0 - 1.0
            v = (y + 0.5) / n * 2.0 - 1.0
            for value in selection_ring(u, v):
                row.append(max(0, min(255, round(value * 255))))
        rows.append(row)
    args.output.write_bytes(png(n, n, rows))
    print(f"Wrote {args.output}: a {n} x {n} {args.style}")


if __name__ == "__main__":
    main()
