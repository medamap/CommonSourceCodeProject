"""Tests of the PNG decoder and the region comparison."""

from __future__ import annotations

import unittest

from tools.smoke_runner.png import PngError, compare_regions, decode_png, decode_png_file
from tools.smoke_runner.tests.dummy_peer import READY_RECT, STATE_RECT, encode_png, render_screen
from tools.smoke_runner.tests.support import make_temp_dir, remove_temp_dir


class PngTest(unittest.TestCase):
    def test_round_trip_of_encoded_image(self):
        image = decode_png(render_screen(False))
        self.assertEqual(image.width, 160)
        self.assertEqual(image.height, 100)
        self.assertEqual(image.pixel(READY_RECT[0], READY_RECT[1]), (32, 200, 64, 255))
        self.assertEqual(image.pixel(STATE_RECT[0], STATE_RECT[1]), (96, 96, 96, 255))

    def test_chunk_crc_is_verified(self):
        data = bytearray(render_screen(False))
        data[30] = (data[30] + 1) % 256
        with self.assertRaises(PngError):
            decode_png(bytes(data))

    def test_missing_terminator_is_rejected(self):
        data = render_screen(False)
        with self.assertRaises(PngError):
            decode_png(data[:-12])

    def test_region_comparison_counts_differing_pixels(self):
        idle = decode_png(render_screen(False))
        acked = decode_png(render_screen(True))
        same = compare_regions(idle, idle, READY_RECT)
        self.assertTrue(same.equal)
        self.assertEqual(same.diff_pixel_count, 0)
        different = compare_regions(idle, acked, STATE_RECT)
        self.assertFalse(different.equal)
        self.assertEqual(different.diff_pixel_count, STATE_RECT[2] * STATE_RECT[3])
        self.assertEqual(different.max_channel_diff, 124)

    def test_rectangle_outside_the_image_is_rejected(self):
        image = decode_png(render_screen(False))
        with self.assertRaises(PngError):
            compare_regions(image, image, (150, 90, 40, 40))

    def test_decoded_file_is_read_from_disk(self):
        tmp = make_temp_dir("png-")
        try:
            path = f"{tmp}/shot.png"
            with open(path, "wb") as handle:
                handle.write(render_screen(True))
            image = decode_png_file(path)
            self.assertEqual(image.width, 160)
        finally:
            remove_temp_dir(tmp)


if __name__ == "__main__":
    unittest.main()
