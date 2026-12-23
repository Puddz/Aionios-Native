"""An update after the .nup was moved or deleted: the setup builds from the game files it unpacked before (issue #20)."""
import argparse
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import xc3_setup as setup

BUILD_ID = next(iter(setup.SUPPORTED))
AFTER_UNPACKING = ("stage_patch", "stage_lift", "stage_compile", "stage_link", "stage_shaders", "stage_config",
                   "stage_pipelines")


def nso(build_id):
    return b"NSO0" + bytes(0x3C) + bytes.fromhex(build_id).ljust(0x20, b"\0") + b"code"


class KeptGameTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.data = Path(tmp.name) / "recompdata"
        self.args = argparse.Namespace(data=str(self.data), app=None, game=None, jobs=1, force=False, fetch_zig=False,
                                       iris_zip=None)
        self.L = setup.Layout(self.args)
        for m in setup.MODULES:
            self.write(self.L.exefs / m, nso(BUILD_ID) if m == "main" else b"module")
        self.archive = self.L.dlc / setup.DATA_ADDON / "romfs" / "bf3.ard"
        self.write(self.archive, b"archive")
        self.write(self.archive.with_name("bf3.arh"), b"header")
        self.write(self.L.romfs / "dummy.bin", b"\0")
        self.list = self.L.game / setup.UNPACKED

    @staticmethod
    def write(path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def kept(self, state=None):
        return setup.kept_game(self.L, {"lift": {"tool": "x"}} if state is None else state)

    def refused(self, words, state=None):
        with self.assertRaisesRegex(ValueError, words):
            self.kept(state)

    def test_an_older_release_left_no_list(self):
        self.assertEqual(self.kept(), BUILD_ID)
        files = json.loads(self.list.read_text(encoding="utf-8"))["files"]
        self.assertEqual(files["dlc/%s/romfs/bf3.ard" % setup.DATA_ADDON], 7)
        self.assertEqual(len(files), len(setup.MODULES) + 3)
        self.assertEqual(self.kept({}), BUILD_ID)            # from here on the list says it

    def test_an_older_release_stopped_while_unpacking(self):
        self.refused("never unpacked to the end", {})
        self.write(self.archive.with_name("sound.bin.part"), b"half")
        self.refused("needed again: 1 of")
        self.assertFalse(self.list.exists())

    def test_missing_and_short_files(self):
        self.kept()
        self.write(self.archive, b"arch")
        (self.L.exefs / "sdk").unlink()
        self.refused(r"needed again: 2 of .*bf3\.ard")

    def test_a_damaged_list_counts_as_none(self):
        self.write(self.list, b"{\"files\": [")
        self.assertEqual(self.kept(), BUILD_ID)
        self.write(self.list, b"[]")
        self.refused("never unpacked", {})

    def test_other_versions_and_nothing_at_all(self):
        self.write(self.L.exefs / "main", nso("ab" * 20))
        self.refused("supported version")
        (self.L.exefs / "main").unlink()
        self.refused("no .nup given")

    def prepare(self, game=None):
        """cmd_prepare with every stage but the check replaced. Returns the exit code, the stages run and the output."""
        ran, out = [], io.StringIO()
        self.args.game = game
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(setup, "check_tools", return_value=[]))
            quiet = setup.Reporter(None)                      # no log file: it would stay open under the folder
            stack.enter_context(mock.patch.object(setup, "Reporter", return_value=quiet))
            stack.enter_context(mock.patch.object(setup, "recipe_key", return_value={"recipe": 1}))
            for name in ("ensure_zig", "stage_extract") + AFTER_UNPACKING:
                stack.enter_context(mock.patch.object(setup, name, side_effect=lambda *a, _n=name: ran.append(_n)))
            stack.enter_context(contextlib.redirect_stdout(out))
            rc = setup.cmd_prepare(self.args)
        return rc, ran, out.getvalue()

    def test_an_update_without_the_nup(self):
        key = {"build_id": BUILD_ID, "size": 5}
        self.L.save_state({"lift": {"tool": "x"}, "complete": {"recipe": 0}, "game": {"key": key, "path": "Z:/gone.nup"}})
        rc, ran, out = self.prepare()
        self.assertEqual((rc, ran), (setup.EXIT_OK, ["ensure_zig", *AFTER_UNPACKING]))
        self.assertIn("without the .nup", out)
        state = self.L.load_state()
        self.assertEqual((state["complete"], state["game"]["key"]), ({"recipe": 1}, key))

    def test_asks_for_the_nup_when_it_is_needed(self):
        self.archive.unlink()
        self.L.save_state({"lift": {"tool": "x"}, "game": {"key": {"build_id": BUILD_ID, "size": 5}, "path": "Z:/gone.nup"}})
        rc, ran, out = self.prepare("Z:/gone.nup")
        self.assertEqual((rc, ran), (setup.EXIT_INPUT, []))
        self.assertIn("wrong-input game choose your", out)
        self.assertIn("error: the .nup is needed again", out.splitlines()[-1])


if __name__ == "__main__":
    unittest.main()
