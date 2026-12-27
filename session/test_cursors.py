"""Regression tests for Xcursor badge placement and frame storage."""
from pathlib import Path
import runpy
import tempfile
import unittest

theme = runpy.run_path(str(Path(__file__).with_name("make-seat-cursors")))


def arrow(size):
    pixels = bytearray(size * size * 4)
    for y in range(15):
        for x in range(y // 2 + 1):
            start = (size*y + x) * 4
            pixels[start:start+4] = bytes([16, 24, 32, 255])
    return (24, size, size, 1, 1, 60, bytes(pixels))


class TestCursors(unittest.TestCase):
    def test_padding_does_not_move_badge(self):
        centers = [theme["badge_center"](*arrow(size)[1:5], arrow(size)[6])
                   for size in (16, 32, 80)]
        self.assertEqual(len(set(centers)), 1)
        x, y = centers[0]
        self.assertLessEqual(x, 7 + theme["BADGE_RAD"])
        self.assertLessEqual(y, 15)

    def test_roundtrip_preserves_visible_pixels_hotspot_and_delay(self):
        original = [arrow(16), arrow(64)]
        for seat, rgb in enumerate(theme["SEATS"], 1):
            frames = theme["add_badge"](original, rgb, seat)
            with tempfile.TemporaryDirectory() as folder:
                path = Path(folder) / "default"
                theme["write_xcursor"](frames, path)
                decoded = theme["parse"](path.read_bytes())
            self.assertEqual(decoded, frames)
            for before, after in zip(original, decoded):
                self.assertEqual(before[0], after[0])
                self.assertEqual(before[3:6], after[3:6])
                self.assertGreater(sum(after[6][3::4]), sum(before[6][3::4]))
                for i, alpha in enumerate(before[6][3::4]):
                    if alpha:
                        y, x = divmod(i, before[1])
                        start = 4 * (y*after[1]+x)
                        self.assertEqual(after[6][start:start+4], before[6][i*4:i*4+4])


if __name__ == "__main__":
    unittest.main()
