"""The query optimisation should invalidate only the matching main object."""
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import xc3_setup as setup


class QueryBuildTests(unittest.TestCase):
    def test_scoped_rebuild(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            layout = SimpleNamespace(lift=root / "lift", stub_dir=root / "src")
            layout.stub_dir.mkdir()
            header = layout.stub_dir / "xc3_query.h"
            header.write_bytes(b"// original")
            keys = ("main/c_016c", "main/c_016d", "sdk/c_016c")
            for key in keys:
                src = layout.lift / (key + ".cpp")
                src.parent.mkdir(parents=True, exist_ok=True)
                src.write_bytes(b"// unchanged")
                flags = setup.query_flags(layout, src)
                self.assertEqual(flags, ["-O3", "-include", str(header)] if key == keys[0] else [])
            before = setup.source_hashes(layout)
            header.write_bytes(b"// changed")
            after = setup.source_hashes(layout)
            self.assertEqual([k for k in keys if before[k] != after[k]], [keys[0]])
