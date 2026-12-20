"""nxrt.ini that a launcher made before the setup ran: the setup's paths are added, the player's values kept."""
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import xc3_setup as setup


class EnsureIniTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        d = Path(tmp.name)
        self.L = SimpleNamespace(data=d, ini=d / "nxrt.ini", exefs=d / "game" / "exefs", romfs=d / "game" / "romfs",
                                 dlc=d / "game" / "dlc", spirv=d / "cache" / "shaders" / "spirv", missing=d / "missing")
        self.logs = []

    def get(self, section, key):
        return setup.ini_get(self.L.ini, section, key)

    def test_no_file_gets_the_template(self):
        setup.ensure_ini(self.L, self.logs.append)
        self.assertEqual(self.L.ini.read_text(encoding="utf-8"), setup.ini_text(self.L))

    def test_launcher_file_gets_the_paths_and_keeps_choices(self):
        self.L.ini.write_bytes(b"\xef\xbb\xbf[dlss]\r\nupscaler = dlss\r\n[am]\r\nresolution = 2560x1440")
        setup.ensure_ini(self.L, self.logs.append)
        out = self.L.ini.read_bytes()
        self.assertFalse(out.startswith(b"\xef\xbb\xbf"))        # the runtime does not skip one
        self.assertEqual(self.get("dlss", "upscaler"), "dlss")
        self.assertEqual(self.get("am", "resolution"), "2560x1440")
        self.assertEqual(self.get("fs", "romfs"), "game/romfs")
        self.assertEqual(self.get("nvn", "shader_cache"), "cache/shaders/spirv")
        self.assertEqual(self.get("dlss", "frame_gen"), "0")
        self.assertEqual(out.count(b"[dlss]"), 1)                  # added to the section, not to a second one
        self.assertNotIn(b"\n", out.replace(b"\r\n", b""))         # the file's own line ends
        self.assertIn("[fs] romfs", self.logs[-1])
        setup.ensure_ini(self.L, self.logs.append)
        self.assertEqual(self.L.ini.read_bytes(), out)

    def test_setup_file_is_left_alone(self):
        self.L.ini.write_text("[fs]\nromfs = elsewhere\n", encoding="utf-8")
        before = self.L.ini.read_bytes()
        setup.ensure_ini(self.L, self.logs.append)
        self.assertEqual(self.L.ini.read_bytes(), before)
        self.assertEqual(self.logs, [])


if __name__ == "__main__":
    unittest.main()
