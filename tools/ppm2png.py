#!/usr/bin/env python3
"""Convert P6 PPM files to PNG (stdlib zlib only). Used by `make ui-render`."""
import os
import struct
import sys
import zlib


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    # P6\n<w> <h>\n255\n<rgb>
    parts = data.split(b"\n", 3)
    if parts[0] != b"P6" or parts[3] is None:
        raise ValueError(f"{path}: not a P6 PPM")
    w, h = (int(x) for x in parts[1].split())
    maxv = int(parts[2])
    if maxv != 255:
        raise ValueError(f"{path}: unsupported maxval {maxv}")
    rgb = parts[3]
    if len(rgb) != w * h * 3:
        raise ValueError(f"{path}: truncated pixel data")
    return w, h, rgb


def png_chunk(tag, payload):
    return (struct.pack(">I", len(payload)) + tag + payload +
            struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF))


def write_png(path, w, h, rgb):
    raw = bytearray()
    stride = w * 3
    for y in range(h):
        raw.append(0)  # filter: none
        raw.extend(rgb[y * stride:(y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    png = (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", ihdr) +
           png_chunk(b"IDAT", zlib.compress(bytes(raw), 9)) +
           png_chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def main():
    out_dir = sys.argv[1] if len(sys.argv) > 1 else "design/ui/rendered"
    count = 0
    for name in sorted(os.listdir(out_dir)):
        if not name.endswith(".ppm"):
            continue
        ppm = os.path.join(out_dir, name)
        w, h, rgb = read_ppm(ppm)
        png = ppm[:-4] + ".png"
        write_png(png, w, h, rgb)
        os.remove(ppm)
        print(f"ppm2png: {png} ({w}x{h})")
        count += 1
    if count == 0:
        print("ppm2png: no PPM files found", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
