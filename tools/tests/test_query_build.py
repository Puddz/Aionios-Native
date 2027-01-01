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
        self.check_unit("c_0158", "xc3_grass_cells.h", [])
        if sys.platform == "linux":
            self.check_unit("c_014f", "xc3_buffer_write.h", [])

    def test_buffer_write_hints_are_linux_only_and_all_or_nothing(self):
        functions = [f"void f_7100fb{suffix}(Ctx *__restrict c) {{\n  store();\n}}".encode()
                     for suffix in ("6390", "6410", "6480", "6510", "6580", "67a0")]
        unit = "main/c_014f"
        body = b"\n".join(functions)
        self.assertEqual(setup.unit_code("sdk/c_014f", body), body)
        for other in (body + functions[0], body.replace(functions[-1], b"")):
            self.assertEqual(setup.unit_code(unit, other), other)
        with tempfile.TemporaryDirectory() as tmp:
            src, dst = Path(tmp) / "lift.cpp", Path(tmp) / "private.cpp"
            src.write_bytes(body)
            actual = setup.unit_source(unit, src, dst)
            self.assertEqual(src.read_bytes(), body)
            if sys.platform != "linux":
                self.assertEqual(actual, src)
                self.assertEqual(setup.unit_code(unit, body), body)
                return
            self.assertEqual(actual, dst)
            patched = dst.read_bytes()
            self.assertEqual(patched.count(b"store();"), len(functions))
            self.assertEqual(patched.count(b"xc3_buffer_write_hint("), 5)
            self.assertEqual(patched.count(b"xc3_buffer_word_hint("), 1)
            for f, size in zip(functions, (68, 48, 64, 48, 64)):
                self.assertIn(f.splitlines()[0] + f"\n  xc3_buffer_write_hint(c->x[0], {size});".encode(), patched)

    def test_grass_prefetch_only_in_matching_walk(self):
        entry = b"void f_7101025820(Ctx *__restrict c) {"
        loop = b"L_71010258ec:"
        body = entry + b"\n" + loop + b" step();\n}\n"
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "original.cpp"
            out = Path(tmp) / "private.cpp"
            src.write_bytes(body)
            self.assertEqual(setup.unit_source("main/c_0158", src, out), out)
            self.assertEqual(src.read_bytes(), body)
            self.assertIn(b"Xc3GrassPrefetch grass;", out.read_bytes())
            self.assertIn(loop + b" grass.visit(c->x[22]); step();", out.read_bytes())
        self.assertEqual(setup.unit_code("sdk/c_0158", body), body)
        for other in (entry, loop, body + body, entry + b"\n}\n" + loop):
            self.assertEqual(setup.unit_code("main/c_0158", other), other)

    def test_grass_rotations_are_scoped_and_fall_back_together(self):
        unit = "main/c_0158"
        walk = b"void f_7101025820(Ctx *__restrict c) {\nL_71010258ec: visit();\n}\n"
        calls = [f"0x710102{lr}ULL; f_7101492a{fn}0(c);".encode()
                 for lr, fn in zip(("a654", "a664", "a8a4", "a8b4", "aa80", "aa90"), "efefef")]
        body = walk + b"\n".join(calls)
        patched = setup.unit_code(unit, body)
        self.assertEqual(patched.count(b"xc3_grass_trig<false>(c, f_7101492ae0)"), 3)
        self.assertEqual(patched.count(b"xc3_grass_trig<true>(c, f_7101492af0)"), 3)
        self.assertEqual(setup.unit_code("sdk/c_0158", body), body)
        for incomplete in (body + calls[0], body.replace(calls[4], b"")):
            self.assertNotIn(b"xc3_grass_trig", setup.unit_code(unit, incomplete))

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
