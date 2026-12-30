"""Generate original beam masks and stage local FH2 car overrides."""

import argparse
import math
import re
import struct
import sys
import zipfile
import zlib
from pathlib import Path

HEADLIGHT = {13, 17}  # FH2 also uses type 17 for its normal headlamps.
REAR = {0, 19, 32, 33, 34, 35, 36, 69}
STOCK_PROJECTORS = {
    b"/cars/_library/textures/headlight_projections/swatches/headlight_beam_projection_xenon_b_"
    + name + b".swatchpre\0"
    for name in (b"l_4202d3c1-b286-4003-8494-ec3aa9919883", b"r_2c315b0c-e147-4372-b697-3415c3110a18")
}
SIZE = 512
SLOPE = math.tan(math.radians(42))


def smooth(lo, hi, value):
    t = min(1.0, max(0.0, (value - lo) / (hi - lo)))
    return t * t * (3 - 2 * t)


def cutoff(x):
    return -0.015 + min(0.069, max(0.0, x - 0.015) * math.tan(math.radians(15)))


def low_beam(x, y):
    """Linear intensity on a unit-distance wall; x right, y up."""
    relative = y - cutoff(x)
    edge = 1 - smooth(-0.005, 0.008, relative)
    core = math.exp(-((x - 0.045) / 0.29) ** 2 - ((relative + 0.043) / 0.090) ** 2)
    fill = math.exp(-(x / 0.49) ** 2 - ((y + 0.14) / 0.21) ** 2)
    sides = 1 - smooth(0.45, 0.79, abs(x))
    foreground = smooth(-0.58, -0.13, y)
    return (0.79 * core + 0.21 * fill) * edge * sides * foreground


def rear_beam(x, y):
    """Wide, subdued ground spill; the stock brake controller supplies intensity."""
    return (math.exp(-(x / 0.38) ** 2 - ((y + 0.25) / 0.21) ** 2)
            * (1 - smooth(-0.18, 0.02, y))
            * (1 - smooth(0.59, 0.84, abs(x))) * smooth(-0.78, -0.47, y))


def mask_png(pattern):
    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data)))

    def srgb(value):
        encoded = 12.92 * value if value <= 0.0031308 else 1.055 * value ** (1 / 2.4) - 0.055
        return round(255 * encoded)

    step = 2 * SLOPE / SIZE
    rows = bytearray()
    for row in range(SIZE):
        rows.append(0)
        y = SLOPE - (row + 0.5) * step
        for col in range(SIZE):
            x = (col + 0.5) * step - SLOPE
            value = srgb(pattern(x, y))
            rows.extend((value, value, value))
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 2, 0, 0, 0))
            + chunk(b"sRGB", b"\0")
            + chunk(b"IDAT", zlib.compress(rows))
            + chunk(b"IEND", b""))


def lamp_references(data):
    magic, version, model_count = struct.unpack_from("<III", data)
    if (magic, version) != (0xDEADBEEF, 1) or model_count > len(data) // 6:
        raise ValueError("unsupported Lights.bin header")
    offset = 12
    for _ in range(model_count):
        offset += 6 + struct.unpack_from("<I", data, offset)[0]
    count, = struct.unpack_from("<I", data, offset)
    offset += 4
    end = offset + 76 * count
    lod_count, = struct.unpack_from("<I", data, end)
    if end + 4 + lod_count * 72 != len(data):
        raise ValueError("invalid Lights.bin records or LOD data")
    references = {}
    for at in range(offset, end, 76):
        index, controller = struct.unpack_from("<IH", data, at)
        references.setdefault(index, set()).add(controller)
    return references


def patch_presets(lights, presets, front_cookie, rear_cookie=None, shadows=False):
    references = lamp_references(lights)
    magic, length, version, count = struct.unpack_from("<4sIII", presets)
    if (magic, length, version) != (b"LDFB", len(presets), 1) or count > (length - 16) // 8:
        raise ValueError("unsupported LightPresets.bin header")
    if any(index >= count for index in references):
        raise ValueError("Lights.bin references a missing preset")

    output = bytearray(presets[:16])
    start = 16
    changed = [0, 0]
    for index in range(count):
        size, fields = struct.unpack_from("<II", presets, start)
        end = start + size
        if size < 8 or size % 4 or end > len(presets) or fields > (size - 8) // 2:
            raise ValueError("invalid light preset size")
        offset = start + 8
        tags = {}
        for _ in range(fields):
            tag, length = struct.unpack_from("<BB", presets, offset)
            offset += 2
            if offset + length > end or tag in tags:
                raise ValueError("invalid or duplicate light preset field")
            tags[tag] = presets[offset:offset + length]
            offset += length
        if end - offset > 3 or any(presets[offset:end]):
            raise ValueError("invalid light preset padding")

        controllers = references.get(index, set())
        front = bool(controllers) and controllers <= HEADLIGHT
        rear = bool(controllers) and controllers <= REAR
        cookie = front_cookie if front else rear_cookie if rear else None
        if cookie is None or 12 in tags or tags.get(1) != struct.pack("<I", 1):
            output.extend(presets[start:end])
        elif not (tags.get(11, b"\0") in (b"", b"\0", cookie)
                  or front and tags.get(11) in STOCK_PROJECTORS):
            # Keep custom car packs' pre-existing projectors.
            output.extend(presets[start:end])
        else:
            already_projected = tags.get(11) == cookie
            tags[5] = struct.pack("<f", 10.0)
            tags[6] = struct.pack("<f", 84.0)
            tags[7] = struct.pack("<I", 5)
            tags[11] = cookie
            if front and shadows:
                tags[10] = struct.pack("<I", 2)
            if rear and not already_projected and len(tags.get(4, b"")) == 4:
                intensity, = struct.unpack("<f", tags[4])
                if not math.isfinite(intensity) or intensity < 0:
                    raise ValueError("invalid rear spotlight intensity")
                tags[4] = struct.pack("<f", intensity * 0.65)
            body = b"".join(bytes((tag, len(value))) + value for tag, value in tags.items())
            body += bytes(-len(body) % 4)
            output.extend(struct.pack("<II", len(body) + 8, len(tags)) + body)
            changed[0 if front else 1] += 1
        start = end
    if start != len(presets):
        raise ValueError("unexpected data at end of LightPresets.bin")
    struct.pack_into("<I", output, 4, len(output))
    return bytes(output), changed


def stage_car(source, destination, front, rear, shadows):
    with zipfile.ZipFile(source) as incoming:
        names = {}
        for entry in incoming.infolist():
            name = entry.filename.lower()
            if name in names:
                raise ValueError(f"{source.name}: duplicate archive entry {entry.filename}")
            names[name] = entry
        if not {"lights.bin", "lightpresets.bin"} <= names.keys():
            raise ValueError(f"{source.name}: missing root Lights.bin or LightPresets.bin")
        lights = incoming.read(names["lights.bin"])
        presets = incoming.read(names["lightpresets.bin"])
        edited, counts = patch_presets(lights, presets, front, rear, shadows)
        if not any(counts):
            raise ValueError(f"{source.name}: no eligible native spotlights")
        with zipfile.ZipFile(destination, "x") as outgoing:
            outgoing.comment = incoming.comment
            for entry in incoming.infolist():
                payload = edited if entry == names["lightpresets.bin"] else incoming.read(entry)
                outgoing.writestr(entry, payload)
    return counts


def stage_texture(texture, media):
    name = texture.name
    if not re.fullmatch(r"[a-z0-9_-]{1,200}\.swatchbin", name, re.IGNORECASE | re.ASCII):
        raise ValueError(f"unsupported projection filename: {name}")
    data = texture.read_bytes()
    if (len(data) < 0x53 or data[:8] != b"burG\x01\x00\x01\x00"
            or data[0x10:0x16] != b"BCXT\x02\x00"
            or struct.unpack_from("<I", data, 0x0C)[0] != len(data)
            or struct.unpack_from("<HH", data, 0x40) != (SIZE, SIZE)
            or data[0x4C:0x4F] != bytes((10, 10, 0))
            or (data[0x4F] >> 5 | (data[0x50] & 7) << 3) != 9 or data[0x51] != 0x12):
        raise ValueError(f"{name}: expected a 512x512 BC7 sRGB swatchbin with all mips from FH2Tex")
    name = name.lower()
    (media / name).write_bytes(data)
    return f"/rvl/{Path(name).stem}.swatchpre\0".encode("ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    masks = commands.add_parser("masks", help="generate sRGB PNG inputs for FH2Tex")
    masks.add_argument("directory", type=Path)
    stage = commands.add_parser("stage", help="build an experimental mediaoverride in a new directory")
    stage.add_argument("directory", type=Path)
    stage.add_argument("--front", type=Path, required=True, help="front mask converted by FH2Tex")
    stage.add_argument("--rear", type=Path, help="optional rear mask converted by FH2Tex")
    stage.add_argument("--shadows", action="store_true", help="mark front spots for the experimental DLL")
    stage.add_argument("cars", nargs="+", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "masks":
            args.directory.mkdir(parents=True)
            (args.directory / "low-beam.png").write_bytes(mask_png(low_beam))
            (args.directory / "rear-spill.png").write_bytes(mask_png(rear_beam))
        else:
            names = [car.name.lower() for car in args.cars]
            if len(set(names)) != len(names) or any(car.suffix.lower() != ".zip" for car in args.cars):
                raise ValueError("provide unique car ZIP filenames")
            if args.rear and args.rear.name.lower() == args.front.name.lower():
                raise ValueError("front and rear projection filenames must differ")
            media = args.directory / "mediaoverride"
            args.directory.mkdir(parents=True)
            (media / "rvl").mkdir(parents=True)
            front = stage_texture(args.front, media / "rvl")
            rear = stage_texture(args.rear, media / "rvl") if args.rear else None
            (media / "cars").mkdir()
            for car in args.cars:
                counts = stage_car(car, media / "cars" / car.name, front, rear, args.shadows)
                print(f"{car.name}: staged {counts[0]} front and {counts[1]} rear presets")
    except (OSError, ValueError, struct.error, zipfile.BadZipFile, NotImplementedError) as error:
        print(f"Error: {error}. Do not install an incomplete staging directory.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
