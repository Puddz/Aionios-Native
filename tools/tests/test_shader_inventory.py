"""Synthetic inventory fixtures. No game files needed."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "shader/cache"))
from compare_inventory import compare, inventory


class InventoryTests(unittest.TestCase):
    def test_overlap_runtime_retries_and_stale_index(self):
        a, b, c, d = (str(i) * 16 for i in range(4))
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            cache = root / "spirv"
            cache.mkdir()
            stage = root / "stage" / "bf3" / "out"
            stage.mkdir(parents=True)
            (cache / "results.tsv").write_text(f"hash\tstatus\n{a}\tok\n{d}\tok-retry\n{c}\tok\n")
            (stage / "results.tsv").write_text(f"hash\tstatus\n{a}\tunsupported\n{b}\tfailed\n")
            for key in (a, d):
                (cache / (key + ".spv")).touch()
            runtime = root / "runtime.tsv"
            runtime.write_text(f"code_sha1_16\n{c}\n{d}\n{d}\n")
            left = {"base": {a, b}, "dlc": {a}}
            right = {"base": {a, c}, "dlc": {a}}
            counts, diff = compare(left, right, cache, runtime)
            self.assertEqual(counts["unique"]["local"], 2)
            self.assertEqual(counts["cache"]["missing_file"], 1)
            self.assertEqual(diff["runtime_only"], {d})
            self.assertEqual(diff["missing_runtime"], {c})
            self.assertEqual(diff["recovered"], {a})
            self.assertEqual(diff["failed"], {b})
            self.assertEqual(diff["reference_only"], {c})

    def test_mismatched_archives_and_invalid_hash(self):
        with self.assertRaises(ValueError):
            compare({"base": set()}, {"dlc": set()})
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "bf3.tsv").write_text("code_sha1_16\ninvalid\n")
            with self.assertRaises(ValueError):
                inventory(root)


if __name__ == "__main__":
    unittest.main()
