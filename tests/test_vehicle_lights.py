import importlib.util
import struct
import unittest

import vehicle_lights as rvl


class BeamTests(unittest.TestCase):
    def test_asymmetric_cutoff_in_stock_projector_space(self):
        self.assertGreater(rvl.low_beam(-0.5, 0.115), 0.6)
        self.assertLess(rvl.low_beam(-0.5, 0.205), 0.01)
        self.assertGreater(rvl.low_beam(0.5, 0.205), 0.6)
        self.assertLess(rvl.low_beam(0.5, 0.295), 0.01)

    def test_hotspot_below_cutoff_and_softer_foreground(self):
        hot = rvl.low_beam(0.1, 0.065)
        self.assertGreater(hot, 0.95)
        self.assertLess(rvl.low_beam(0.0, -0.8), 0.6 * hot)
        self.assertLess(rvl.low_beam(-0.85, 0.0), 0.6 * hot)
        self.assertEqual(rvl.low_beam(0.0, -1.0), 0.0)


class ProjectorTests(unittest.TestCase):
    def test_tiling_fills_each_mip_exactly_once(self):
        for level, size in enumerate(rvl.MIP_BYTES):
            blocks = max(1, rvl.SIZE >> level + 2)
            indices = {rvl.block_index(x, y, blocks) for y in range(blocks) for x in range(blocks)}
            self.assertEqual(len(indices), blocks * blocks)
            self.assertLess(max(indices) * 16, size)

    def test_stock_macro_tile_positions(self):
        # Blocks located in the stock xenon_b texture.
        for index, x, y in ((64, 32, 0), (97, 57, 0), (576, 36, 0), (2176, 64, 0), (1434, 24, 31)):
            self.assertEqual(rvl.block_index(x, y, 128), index)

    @unittest.skipUnless(importlib.util.find_spec("etcpak"), "etcpak is not installed")
    def test_swatchbin_takes_the_stock_identity(self):
        image = [[(0.5, 0.5, 0.5)] * rvl.SIZE for _ in range(rvl.SIZE)]
        data = rvl.swatchbin(image, rvl.PROJECTORS[0])
        self.assertEqual(len(data), 0x53 + sum(rvl.MIP_BYTES))
        self.assertEqual(struct.unpack_from("<I", data, 0x0C)[0], len(data))
        self.assertEqual(data[0x30:0x40].hex(), "c1d3024286b203408494ec3aa9919883")


if __name__ == "__main__":
    unittest.main()
