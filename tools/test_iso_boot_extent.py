#!/usr/bin/env python3
"""Regression tests for El Torito boot-image load extent validation."""

import unittest

from build_iso import validate_boot_load
from verify_iso import boot_image_extent

class ElToritoExtentTests(unittest.TestCase):
    def test_builder_accepts_exact_declared_extent(self):
        self.assertEqual(validate_boot_load(2048, 4), 2048)
        self.assertEqual(validate_boot_load(512, 1), 512)

    def test_builder_rejects_zero_negative_and_overflow_counts(self):
        for count in (0, -1, 65536):
            with self.subTest(count=count):
                with self.assertRaises(ValueError):
                    validate_boot_load(1024 * 1024, count)

    def test_builder_rejects_boot_image_smaller_than_load(self):
        with self.assertRaises(ValueError):
            validate_boot_load(2047, 4)

    def test_verifier_uses_512_byte_virtual_sectors(self):
        start, end = boot_image_extent(21 * 2048, 21, 20, 4)
        self.assertEqual(start, 20 * 2048)
        self.assertEqual(end - start, 4 * 512)
        self.assertEqual(end, 21 * 2048)

    def test_verifier_rejects_zero_sector_count(self):
        with self.assertRaises(ValueError):
            boot_image_extent(21 * 2048, 21, 20, 0)

    def test_verifier_rejects_extent_past_declared_volume(self):
        with self.assertRaises(ValueError):
            boot_image_extent(21 * 2048, 20, 20, 1)

    def test_verifier_rejects_extent_past_actual_image(self):
        start = 20 * 2048
        with self.assertRaises(ValueError):
            boot_image_extent(start + 511, 21, 20, 1)

    def test_verifier_rejects_large_count_with_only_prefix_available(self):
        with self.assertRaises(ValueError):
            boot_image_extent(21 * 2048, 21, 20, 5)

if __name__ == "__main__":
    unittest.main(verbosity=2)
