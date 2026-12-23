"""Each specialised header should invalidate only its matching main object."""
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import xc3_setup as setup


class QueryBuildTests(unittest.TestCase):
    def test_scoped_rebuild(self):
        self.check_unit("c_016c", "xc3_query.h", ["-O3"])
        self.check_unit("c_014d", "xc3_vector.h", [])
        self.check_unit("c_0150", "xc3_occlusion.h", [])

    def test_traversal_flags(self):
        with tempfile.TemporaryDirectory() as tmp:
            layout = SimpleNamespace(lift=Path(tmp))
            src = layout.lift / "main/c_0168.cpp"
            src.parent.mkdir()
            src.touch()
            self.assertEqual(setup.unit_flags(layout, src), ["-O3"])
            self.assertEqual(setup.unit_flags(layout, layout.lift / "sdk/c_0168.cpp"), [])
            self.assertIn("main/c_0168", setup.source_hashes(layout))

    def test_plane_calls_are_scoped_and_fall_back_together(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "lift.cpp"
            output = Path(tmp) / "private.cpp"
            calls = [f"0x7100fa{lr}ULL; f_7100f9fff0(c);" for lr in ("03b8", "05b8", "086c")]
            for lines, count in [(calls, 2), (calls[1:], 0), (calls + calls, 0)]:
                text = "\n".join(lines)
                source.write_text(text)
                setup.unit_source("main/c_014d", source, output)
                self.assertEqual(source.read_text(), text)
                self.assertEqual(output.read_text().count("xc3_planes("), count)
                self.assertIn(calls[-1], output.read_text())

    def test_occlusion_calls_are_scoped_and_fall_back_together(self):
        calls = (b"c->x[30] = 0x7100fc6ab0ULL; f_7100fc6c20(c);", b"c->x[30] = 0x7100fc7790ULL; f_7100fc77a0(c);")
        want = (b"c->x[30] = 0x7100fc6ab0ULL; xc3_occluders(c, f_7100fc6c20);",
                b"c->x[30] = 0x7100fc7790ULL; xc3_sightline(c, f_7100fc77a0);")
        both = b"\n".join(calls)
        self.assertEqual(setup.unit_code("main/c_0150", both), b"\n".join(want))
        self.assertEqual(setup.unit_code("main/c_0151", both), both)
        for call in calls:                      # one of the two alone: not the program these were written for
            self.assertEqual(setup.unit_code("main/c_0150", call), call)

    def check_unit(self, unit, filename, flags_prefix):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            layout = SimpleNamespace(lift=root / "lift", stub_dir=root / "src")
            layout.stub_dir.mkdir()
            header = layout.stub_dir / filename
            header.write_bytes(b"// original")
            keys = (f"main/{unit}", "main/c_016d", f"sdk/{unit}")
            for key in keys:
                src = layout.lift / (key + ".cpp")
                src.parent.mkdir(parents=True, exist_ok=True)
                src.write_bytes(b"// unchanged")
                flags = setup.unit_flags(layout, src)
                self.assertEqual(flags, flags_prefix + ["-include", str(header)] if key == keys[0] else [])
            before = setup.source_hashes(layout)
            header.write_bytes(b"// changed")
            after = setup.source_hashes(layout)
            self.assertEqual([k for k in keys if before[k] != after[k]], [keys[0]])
