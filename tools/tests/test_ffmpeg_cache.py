"""Optional movie decoder delivery and offline fallback."""
import hashlib
import io
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import ffmpeg_cache as cache
import xc3_setup as setup


class MovieCacheTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.layout = SimpleNamespace(ini=self.root / "nxrt.ini", data=self.root)
        self.env = {"XC3_FFMPEG_DIR": "inherited"}
        self.logs = []

    def test_default_no_network_and_no_inherited_directory(self):
        with patch("urllib.request.urlopen") as get:
            setup.configure_ffmpeg(self.layout, self.env, self.logs.append)
            get.assert_not_called()
        self.assertNotIn("XC3_FFMPEG_DIR", self.env)

    def test_enabled_offline_falls_back(self):
        self.layout.ini.write_text("[media]\nhwdec = on\n")
        with patch("urllib.request.urlopen", side_effect=OSError("offline")) as get:
            setup.configure_ffmpeg(self.layout, self.env, self.logs.append)
            get.assert_called_once()
        self.assertNotIn("XC3_FFMPEG_DIR", self.env)
        self.assertIn("CPU", self.logs[-1])

    def test_only_verified_libraries_are_installed(self):
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as archive:
            archive.writestr(cache.BUILD + "/bin/demo.dll", b"verified")
            archive.writestr(cache.BUILD + "/bin/unused.exe", b"unused")
            archive.writestr(cache.BUILD + "/LICENSE.txt", b"license")
        data = buf.getvalue()
        dll = self.root / "demo.dll"
        with patch.multiple(cache, DLLS={"demo.dll": hashlib.sha256(b"verified").hexdigest()},
                            SIZE=len(data), SHA256=hashlib.sha256(data).hexdigest()):
            with patch("urllib.request.urlopen", return_value=io.BytesIO(data)):
                cache.install(self.root, self.logs.append)
            self.assertEqual(dll.read_bytes(), b"verified")
            self.assertFalse((self.root / "unused.exe").exists())
            with patch("urllib.request.urlopen") as get:
                cache.install(self.root, self.logs.append)
                get.assert_not_called()
            dll.write_bytes(b"corrupt")
            self.assertFalse(cache.verified(self.root))
            with patch("urllib.request.urlopen", return_value=io.BytesIO(bytes(len(data)))):
                with self.assertRaisesRegex(ValueError, "archive checksum"):
                    cache.install(self.root, self.logs.append)
            self.assertFalse(cache.verified(self.root))
            with patch.dict(cache.DLLS, {"demo.dll": "wrong"}), patch(
                    "urllib.request.urlopen", return_value=io.BytesIO(data)):
                with self.assertRaisesRegex(ValueError, "library checksum"):
                    cache.install(self.root, self.logs.append)
            self.assertEqual(dll.read_bytes(), b"corrupt")
