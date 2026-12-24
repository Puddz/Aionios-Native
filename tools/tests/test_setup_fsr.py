"""AMD's FSR files: fetched once, checked, and never left half there."""
import functools
import hashlib
import http.server
from pathlib import Path
import sys
import tempfile
import threading
import types
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import xc3_setup as setup

FILES = {"loader.dll": ("bin/loader.dll", b"loader" * 50), "upscaler.dll": ("bin/upscaler.dll", b"upscaler" * 9000)}


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):
        self.server.asked.append(self.path)


class FsrDownloadTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.site, self.lines = Path(tmp.name) / "site", []
        for path, data in FILES.values():
            (self.site / path).parent.mkdir(parents=True, exist_ok=True)
            (self.site / path).write_bytes(data)
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(Quiet, directory=self.site))
        self.server.asked = []
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.L = types.SimpleNamespace(bin=Path(tmp.name) / "bin", ini=Path(tmp.name) / "nxrt.ini")
        self.r = types.SimpleNamespace(log=self.lines.append, raw_progress=lambda *a: None)
        table = {n: (p, len(d), hashlib.sha256(d).hexdigest()) for n, (p, d) in FILES.items()}
        for name, value in (("FSR_FILES", table), ("FSR_URL", "http://127.0.0.1:%d/" % self.server.server_port)):
            patch = mock.patch.object(setup, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def there(self):
        return sorted(f.name for f in setup.fsr_dir(self.L).iterdir())

    def test_fetches_once(self):
        self.assertFalse(setup.fsr_ready(self.L))
        self.assertTrue(setup.ensure_fsr(self.L, self.r))
        self.assertTrue(setup.fsr_ready(self.L))
        self.assertEqual(self.there(), ["SOURCE.txt", "loader.dll", "upscaler.dll"])
        self.assertTrue(setup.ensure_fsr(self.L, self.r))
        self.assertEqual(len(self.server.asked), 2)

    def test_a_damaged_file_is_fetched_again(self):
        setup.ensure_fsr(self.L, self.r)
        (setup.fsr_dir(self.L) / "loader.dll").write_bytes(b"cut short")
        self.assertTrue(setup.ensure_fsr(self.L, self.r))
        self.assertEqual((setup.fsr_dir(self.L) / "loader.dll").read_bytes(), FILES["loader.dll"][1])
        self.assertEqual(self.server.asked[2:], ["/bin/loader.dll"])

    def test_a_wrong_file_is_refused(self):
        for wrong in (b"upscalex" * 9000, b"short", b"upscaler" * 9001):
            with self.subTest(size=len(wrong)):
                (self.site / "bin/upscaler.dll").write_bytes(wrong)
                self.assertFalse(setup.ensure_fsr(self.L, self.r))
                self.assertFalse(setup.fsr_ready(self.L))
                self.assertEqual(self.there(), ["loader.dll"])
        self.assertIn("does not match its checksum", self.lines[-1])

    def test_not_there_or_offline(self):
        (self.site / "bin/upscaler.dll").unlink()
        self.assertFalse(setup.ensure_fsr(self.L, self.r))
        with mock.patch.object(setup, "FSR_URL", "http://127.0.0.1:9/"):
            self.assertFalse(setup.ensure_fsr(self.L, self.r))
        self.assertIn("could not be downloaded", self.lines[-1])

    def test_which_choices_want_it(self):
        for word, want in (("fsr3", True), ("FSR4", True), ("dlss", False), ("taau", False), ("", False)):
            self.L.ini.write_text("[dlss]\nupscaler = %s\n" % word, encoding="utf-8")
            self.assertEqual(setup.wants_fsr(self.L), want, word)


if __name__ == "__main__":
    unittest.main()
