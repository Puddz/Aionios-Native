"""Restart in the F1 menu: the game ends with a code of its own and `play` starts it again (issue #37)."""
import argparse
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import xc3_setup as setup


class RestartTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.args = argparse.Namespace(data=str(Path(tmp.name) / "recompdata"), app=None, headless=True, vault=False,
                                       no_shaders=True, seconds=0, jobs=1)
        L = setup.Layout(self.args)
        for p in (L.exe, L.ini):
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b"")
        L.save_state({"complete": setup.recipe_key(L)})
        self.envs, self.timeouts, self.converted = [], [], 0

    def play(self, codes, ran=0.0):
        """The game stands in as a list of exit codes, one for each start; each start takes `ran` seconds."""
        codes, clock = list(codes), [100.0]

        def popen(argv, cwd, env):
            self.envs.append(env)
            p = mock.Mock()

            def wait(timeout=None):
                self.timeouts.append(timeout)
                clock[0] += ran
                return codes.pop(0)
            p.wait = wait
            return p

        def convert(*_):
            self.converted += 1

        with mock.patch.object(setup.subprocess, "Popen", popen), mock.patch.object(setup, "convert_mods", convert), \
                mock.patch.object(setup.time, "monotonic", lambda: clock[0]), contextlib.redirect_stdout(io.StringIO()):
            rc = setup.cmd_play(self.args)
        self.assertEqual(codes, [])
        return rc

    def test_quitting_ends_it(self):
        self.assertEqual(self.play([0]), 0)
        self.assertEqual(self.envs[0]["NXRT_PLAY_RESTART_CODE"], str(setup.RESTART_CODE))

    def test_restart_prepares_and_starts_again(self):
        self.assertEqual(self.play([setup.RESTART_CODE, setup.RESTART_CODE, 0]), 0)
        self.assertEqual(self.converted, 3)

    def test_a_crash_after_a_restart_is_reported(self):
        self.assertEqual(self.play([setup.RESTART_CODE, 3221225477]), 3221225477)

    def test_the_time_limit_is_for_all_starts(self):
        self.args.seconds = 50
        self.assertEqual(self.play([setup.RESTART_CODE, setup.RESTART_CODE], ran=30), 0)
        self.assertEqual(self.timeouts, [50, 20])

    def test_the_code_is_no_other_result(self):
        self.assertNotIn(setup.RESTART_CODE, (setup.EXIT_OK, setup.EXIT_FAIL, setup.EXIT_INPUT, setup.EXIT_MISSING))


if __name__ == "__main__":
    unittest.main()
