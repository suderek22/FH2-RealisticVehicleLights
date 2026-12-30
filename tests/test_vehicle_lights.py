import struct
import unittest

import vehicle_lights as rvl


def lights(controllers):
    entries = b"".join(struct.pack("<IH70x", index, controller)
                       for index, controller in controllers)
    return struct.pack("<IIII", 0xDEADBEEF, 1, 0, len(controllers)) + entries + bytes(4)


def entry(tags):
    body = b"".join(bytes((key, len(value))) + value for key, value in tags.items())
    body += bytes(-len(body) % 4)
    return struct.pack("<II", 8 + len(body), len(tags)) + body


def presets(*entries):
    return struct.pack("<4sIII", b"LDFB", 16 + sum(map(len, entries)), 1, len(entries)) + b"".join(entries)


class BeamTests(unittest.TestCase):
    def test_paired_wall_cutoff(self):
        half_separation = 0.63
        distance = 25

        def wall(x, y):
            return sum(rvl.low_beam((x + offset) / distance, y / distance)
                       for offset in (-half_separation, half_separation))

        self.assertGreater(wall(-4.5, -0.75), 0.8)
        self.assertLess(wall(-4.5, 0.15), 0.02)
        self.assertGreater(wall(4.5, 0.15), 0.75)
        self.assertGreater(wall(0, -1.5), 1.65)
        self.assertLess(wall(0, -9), 0.22)
        self.assertLess(wall(18, -1.5), 0.1)

    def test_rear_spill_stays_low(self):
        self.assertGreater(rvl.rear_beam(0.0, -0.25), 0.95)
        self.assertLess(rvl.rear_beam(0.0, 0.0), 0.04)
        self.assertLess(rvl.rear_beam(0.70, -0.25), 0.04)


class PresetTests(unittest.TestCase):
    def test_keeps_other_mods_and_only_patches_identified_spots(self):
        spot = {1: struct.pack("<I", 1), 2: b"colour bytes",
                3: struct.pack("<f", 80), 4: struct.pack("<f", 1)}
        plain = entry(spot)
        glow = entry({**spot, 12: b"\1"})
        custom = entry({**spot, 11: b"existing.swatchbin\0"})
        stock = entry({**spot, 11: min(rvl.STOCK_PROJECTORS)})
        data = presets(stock, plain, plain, glow, custom, plain)
        refs = lights([(0, 13), (0, 17), (1, 69), (2, 20), (3, 13), (4, 17), (5, 13), (5, 1)])
        front, rear = b"/rvl/front.swatchpre\0", b"/rvl/rear.swatchpre\0"
        edited, counts = rvl.patch_presets(refs, data, front, rear, True)
        self.assertEqual(counts, [1, 1])
        self.assertEqual(edited, presets(
            entry({**spot, 11: front, 5: struct.pack("<f", 10), 6: struct.pack("<f", 84),
                   7: struct.pack("<I", 5), 10: struct.pack("<I", 2)}),
            entry({**spot, 4: struct.pack("<f", 0.65), 5: struct.pack("<f", 10),
                   6: struct.pack("<f", 84), 7: struct.pack("<I", 5), 11: rear}),
            plain, glow, custom, plain))
        self.assertEqual(rvl.patch_presets(refs, edited, front, rear, True)[0], edited)

    def test_rejects_out_of_range_reference(self):
        with self.assertRaisesRegex(ValueError, "missing preset"):
            rvl.patch_presets(lights([(4, 13)]), presets(entry({})), b"front\0")


if __name__ == "__main__":
    unittest.main()
