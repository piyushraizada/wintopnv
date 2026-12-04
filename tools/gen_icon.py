#!/usr/bin/env python3
"""Generate src/app/app.ico: dark rounded tile with rising green bars.
Standard library only (zlib + struct). Run from repo root:
    python tools/gen_icon.py
"""
import struct
import zlib
from pathlib import Path

BG = (32, 38, 52, 255)
BAR = (124, 205, 80, 255)
BAR_HI = (158, 225, 110, 255)


def png_bytes(size: int, pix) -> bytes:
    """pix: flat list of (r,g,b,a) length size*size, row-major."""
    raw = b""
    for y in range(size):
        raw += b"\x00" + b"".join(struct.pack("4B", *pix[y * size + x])
                                  for x in range(size))

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) +
            chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def render(size: int):
    pix = [(0, 0, 0, 0)] * (size * size)
    r = max(2.0, size * 0.18)
    for y in range(size):
        for x in range(size):
            cx = min(max(x + 0.5, r), size - r)
            cy = min(max(y + 0.5, r), size - r)
            d = ((x + 0.5 - cx) ** 2 + (y + 0.5 - cy) ** 2) ** 0.5
            if d <= r + 0.5:
                pix[y * size + x] = BG
    # four rising bars
    heights = [0.34, 0.54, 0.74, 0.94]
    m = size * 0.16
    gap = size * 0.07
    bw = (size - 2 * m - 3 * gap) / 4.0
    base = size - m
    for i, h in enumerate(heights):
        x0 = m + i * (bw + gap)
        x1 = x0 + bw
        y0 = base - h * (size - 2 * m)
        y1 = base
        col = BAR_HI if i == len(heights) - 1 else BAR
        for y in range(int(y0), int(y1 + 0.99)):
            for x in range(int(x0), int(x1 + 0.99)):
                if 0 <= x < size and 0 <= y < size:
                    pix[y * size + x] = col
    return pix


def main():
    sizes = [16, 24, 32, 48]
    pngs = [(s, png_bytes(s, render(s))) for s in sizes]
    out = bytearray()
    out += struct.pack("<HHH", 0, 1, len(pngs))
    offset = 6 + 16 * len(pngs)
    for s, data in pngs:
        wh = s if s < 256 else 0
        out += struct.pack("<BBBBHHII", wh, wh, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    for _, data in pngs:
        out += data
    dst = Path(__file__).resolve().parent.parent / "src" / "app" / "app.ico"
    dst.write_bytes(bytes(out))
    print(f"wrote {dst} ({len(out)} bytes)")


if __name__ == "__main__":
    main()
