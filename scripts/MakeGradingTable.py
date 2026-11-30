"""Writes a color grading table for a camera's GradingTable (docs/VisualQualityDesign.md, V5).

    python scripts/MakeGradingTable.py <output.png> [identity|warm-evening] [--size 16]

A table is a PNG of N slices of N x N side by side (N^2 wide, N high): red grows across a slice, green down
it, blue from slice to slice. Each texel holds the display color its input becomes, sRGB-encoded as the
image shows it. Give the PNG a sidecar with "color-space linear", so its values are read as stored.

An identity table leaves the image unchanged; editing its PNG in an image editor's color tools (curves,
levels, hue) is how a grade is authored, until the editor has its own. "warm-evening" is the sample grade:
warmer highlights and slightly cooler, lifted shadows.
"""

import argparse
import struct
import zlib
from pathlib import Path


def grade(r, g, b, style):
    if style == "identity":
        return r, g, b
    luminance = 0.2126 * r + 0.7152 * g + 0.0722 * b
    # Shadows lean blue, highlights lean orange; blacks lift a little.
    warm = luminance
    cool = 1.0 - luminance
    r = r + 0.05 * warm - 0.015 * cool + 0.01
    g = g + 0.015 * warm + 0.005
    b = b - 0.05 * warm + 0.02 * cool + 0.012
    return r, g, b


def png(width, height, rows):
    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + bytes(row) for row in rows)
    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("output", type=Path)
    parser.add_argument("style", nargs="?", choices=("identity", "warm-evening"), default="identity")
    parser.add_argument("--size", type=int, default=16, choices=(16, 32, 64))
    args = parser.parse_args()
    n = args.size
    rows = []
    for y in range(n):
        row = []
        for x in range(n * n):
            r = (x % n) / (n - 1)
            g = y / (n - 1)
            b = (x // n) / (n - 1)
            for value in grade(r, g, b, args.style):
                row.append(max(0, min(255, round(value * 255))))
        rows.append(row)
    args.output.write_bytes(png(n * n, n, rows))
    print(f"Wrote {args.output}: a {n}^3 {args.style} table")


if __name__ == "__main__":
    main()
