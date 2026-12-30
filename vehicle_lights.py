"""Generate the low-beam mask and stage it over FH2's shared headlight projectors."""

import argparse
import math
import struct
import sys
import uuid
import zlib
from pathlib import Path

# 353 of the 354 stock cars point all four headlamp spots at these two textures.
PROJECTOR_DIRECTORY = Path("Cars", "_library", "Textures", "headlight_projections", "swatches")
PROJECTORS = ("4202d3c1-b286-4003-8494-ec3aa9919883", "2c315b0c-e147-4372-b697-3415c3110a18")
SIZE = 512


def smooth(lo, hi, value):
    t = min(1.0, max(0.0, (value - lo) / (hi - lo)))
    return t * t * (3 - 2 * t)


def cutoff(u):
    # Stock xenon_b projectors fade out around v = +0.22; the cutoff sits lower so beams don't glare.
    return 0.165 + min(0.08, max(0.0, u - 0.02) * math.tan(math.radians(15)))


def low_beam(u, v):
    """Linear intensity across the stock projector square; u right, v up, both -1..1."""
    relative = v - cutoff(u)
    edge = 1 - smooth(-0.014, 0.012, relative)
    leak = 0.004 * math.exp(-(relative / 0.08) ** 2) * (1 - edge)
    hot = math.exp(-((u - 0.10) / 0.34) ** 2 - ((relative + 0.11) / 0.16) ** 2)
    fill = math.exp(-(u / 0.95) ** 2 - ((v + 0.05) / 0.80) ** 2)
    beam = min(1.0, 0.45 * hot + 0.95 * fill) * edge
    foreground = 0.50 + 0.50 * smooth(-0.95, -0.10, v)
    disc = 1 - smooth(0.82, 1.0, math.hypot(u, v))
    return (beam * foreground + leak) * disc


def render(pattern, size=SIZE, fringe=0.0):
    """Linear RGB rows; fringe lifts the blue edge and drops the red one by that much in v."""
    step = 2 / size
    return [[tuple(pattern((col + 0.5) * step - 1, 1 - (row + 0.5) * step + offset)
                   for offset in (fringe, 0.0, -fringe))
             for col in range(size)] for row in range(size)]


def halve(image):
    return [[tuple(sum(image[2 * row + dy][2 * col + dx][c] for dy in (0, 1) for dx in (0, 1)) / 4
                   for c in range(3))
             for col in range(len(image) // 2)] for row in range(len(image) // 2)]


def srgb(value):
    value = min(1.0, max(0.0, value))
    encoded = 12.92 * value if value <= 0.0031308 else 1.055 * value ** (1 / 2.4) - 0.055
    return round(255 * encoded)


def mask_png(image):
    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data)))

    rows = bytearray()
    for line in image:
        rows.append(0)
        rows.extend(srgb(c) for pixel in line for c in pixel)
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", len(image), len(image), 8, 2, 0, 0, 0))
            + chunk(b"sRGB", b"\0")
            + chunk(b"IDAT", zlib.compress(rows))
            + chunk(b"IEND", b""))


# Header of the stock 512x512 BC7 sRGB projectors (10 mips); only the GUID at 0x30 differs.
HEADER = bytes.fromhex(
    "62757247010001005300000053680500424358540200010028000000530000000068050000680500"
    "4843585430020800000000000000000000000000000000000002000201000002000201000a0a002e0112b0")
MIP_BYTES = (262144, 65536, 16384, 4096, 1024, 1024, 1024, 1024, 1024, 1024)


def block_index(x, y, blocks):
    """Xbox One tiling of the stock projectors, in 16-byte BC7 blocks."""
    def bit(value, k):
        return value >> k & 1

    if blocks >= 64:
        # 2D macro tiles with pipe/bank XOR swizzle (mips 0-1).
        bits = [bit(x, 0), bit(y, 0), bit(x, 1), bit(y, 1),
                bit(x, 3) ^ bit(x, 4) ^ bit(y, 3), bit(x, 4) ^ bit(y, 4), bit(x, 5) ^ bit(y, 5),
                bit(x, 6) ^ bit(y, 4) ^ bit(y, 5), bit(y, 3), bit(x, 2), bit(y, 2)]
        bits += [bit(x, 6), bit(y, 5), bit(y, 6)] if blocks == 128 else [bit(y, 5)]
        return sum(value << k for k, value in enumerate(bits))
    # 1D thin 8x8 micro tiles in row-major order; small mips pad to one tile.
    micro = (bit(x, 0) | bit(y, 0) << 1 | bit(x, 1) << 2 | bit(y, 1) << 3
             | bit(x, 2) << 4 | bit(y, 2) << 5)
    return micro + 64 * ((x >> 3) + max(1, blocks // 8) * (y >> 3))


def swatchbin(image, guid):
    """Encode a linear 512x512 RGB image as a stock-layout BC7 sRGB projector."""
    import etcpak  # Only the build command needs the encoder.

    data = bytearray()
    for level, size in enumerate(MIP_BYTES):
        width = SIZE >> level
        texels = max(4, width)
        rgba = bytearray()
        for row in range(texels):
            for col in range(texels):
                pixel = image[row % width][col % width]
                rgba.extend((*(srgb(c) for c in pixel), 255))
        linear = etcpak.compress_bc7(bytes(rgba), texels, texels)
        blocks = texels // 4
        tiled = bytearray(size)
        for y in range(blocks):
            for x in range(blocks):
                at = block_index(x, y, blocks) * 16
                tiled[at:at + 16] = linear[(y * blocks + x) * 16:(y * blocks + x + 1) * 16]
        data += tiled
        if width > 1:
            image = halve(image)
    header = bytearray(HEADER)
    header[0x30:0x40] = uuid.UUID(guid).bytes_le
    return bytes(header + data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    preview = commands.add_parser("preview", help="write the low-beam mask as an sRGB PNG")
    preview.add_argument("png", type=Path)
    build = commands.add_parser("build", help="write the two projectors into a new mediaoverride")
    build.add_argument("directory", type=Path, help="new directory; merge its mediaoverride into Mount")
    args = parser.parse_args()
    image = render(low_beam, fringe=0.002)
    try:
        if args.command == "preview":
            args.png.write_bytes(mask_png(image))
        else:
            target = args.directory / "mediaoverride" / PROJECTOR_DIRECTORY
            target.mkdir(parents=True)
            for side, guid in zip("lr", PROJECTORS):
                name = f"headlight_beam_projection_xenon_b_{side}_{guid}.swatchbin"
                (target / name).write_bytes(swatchbin(image, guid))
                print(target / name)
    except (OSError, ImportError) as error:
        print(f"Error: {error}. Do not install an incomplete directory.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
