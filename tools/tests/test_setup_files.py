"""A file that another program is reading: the setup waits for it instead of giving up."""
import os
from pathlib import Path
import sys
import tempfile
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import xc3_setup as setup


class ReplaceFileTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.new, self.old = Path(tmp.name) / "game.new.exe", Path(tmp.name) / "game.exe"
        self.new.write_bytes(b"new")
        self.old.write_bytes(b"old")

    @unittest.skipUnless(os.name == "nt", "only Windows refuses to replace an open file")
    def test_waits_for_a_reader(self):
        reader = open(self.old, "rb")
        with self.assertRaises(PermissionError):
            os.replace(self.new, self.old)
        threading.Timer(0.6, reader.close).start()
        setup.replace_file(self.new, self.old)
        self.assertEqual(self.old.read_bytes(), b"new")

    def test_gives_up_in_the_end(self):
        def refused():
            raise PermissionError("in use")
        with self.assertRaises(PermissionError):
            setup.when_free(refused, seconds=0.3)

    def test_other_errors_come_through_at_once(self):
        with self.assertRaises(FileNotFoundError):
            setup.replace_file(self.new.with_name("missing"), self.old)


if __name__ == "__main__":
    unittest.main()
