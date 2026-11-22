# Verify source-only feature expansion, shared spatial holdouts, and independent coverage scoring.
from pathlib import Path
import runpy
import tempfile
import unittest

import numpy as np
from scipy.ndimage import maximum_filter

training = runpy.run_path(str(Path(__file__).parents[1] / "tools/train-apertures.py"))


# Keep offline model-fitting invariants covered independently of game asset availability.
class ApertureTrainingTests(unittest.TestCase):
    # Reconstruct neighboring channels with clamped boundaries and no identity or label inputs.
    def test_source_features_ignore_identities_and_reference_labels(self):
        width, height = 4, 3
        stored = np.arange(width * height * 72, dtype=np.uint16).astype(np.uint8).reshape(height, width, 72)
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "source.features"
            file.write_bytes(np.array([width, height, 72, 1], dtype="<u4").tobytes() + stored.tobytes())
            material = {"width": width, "height": height, "features": str(file),
                        "expected": "missing-label-file", "hash": "a" * 64, "texture": "first.dds"}
            actual = training["read_features"](material).reshape(height, width, 131)
            changed = {**material, "hash": "b" * 64, "texture": "unrelated.dds", "expected": "another-missing-label"}
            np.testing.assert_array_equal(actual.reshape(-1, 131), training["read_features"](changed))
            np.testing.assert_array_equal(actual[:, :, :67], stored[:, :, :67])
            channels = [0, 1, 2, 67, 68, 10, 11, 13]
            for position, (dx, dy) in enumerate(((-1, 0), (1, 0), (0, -1), (0, 1), (-3, 0), (3, 0), (0, -3), (0, 3))):
                for y in range(height):
                    for x in range(width):
                        expected = stored[max(0, min(height - 1, y + dy)), max(0, min(width - 1, x + dx)), channels]
                        np.testing.assert_array_equal(actual[y, x, 67 + position * 8:75 + position * 8], expected)

    # Reserve identical tiles for every binding variant and exclude a full 32-pixel neighborhood from fitting.
    def test_material_variants_share_guarded_holdouts(self):
        material = {"width": 512, "height": 384, "hash": "12345678" * 8, "index": 0}
        allowed, heldout, tiles = training["spatial_split"](material)
        other_allowed, other_heldout, other_tiles = training["spatial_split"]({**material, "index": 9})
        np.testing.assert_array_equal(allowed, other_allowed)
        np.testing.assert_array_equal(heldout, other_heldout)
        self.assertEqual(tiles, other_tiles)
        forbidden = maximum_filter(heldout.reshape(384, 512), size=65, mode="constant", cval=False).ravel()
        self.assertFalse(np.any(allowed & forbidden))
        self.assertTrue(np.any(allowed))
        self.assertGreaterEqual(np.mean(heldout), .2)

    # Keep rare positive panes in sampled fitting data while never sampling forbidden labels.
    def test_balanced_samples_respect_allowed_regions(self):
        labels = np.zeros(100, dtype=bool)
        labels[7] = labels[21] = True
        allowed = np.ones(100, dtype=bool)
        allowed[21:40] = False
        indices = training["training_indices"](labels, allowed, np.random.default_rng(42), 40)
        self.assertTrue(np.all(allowed[indices]))
        self.assertIn(7, indices)
        self.assertNotIn(21, indices)
        self.assertTrue(np.any(~labels[indices]))


if __name__ == "__main__":
    unittest.main()
