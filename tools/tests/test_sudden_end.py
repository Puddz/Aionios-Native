# SPDX-License-Identifier: GPL-3.0-or-later
"""The game ended by a driver or a DLL: the file Windows names reaches the log and a report, nothing private does."""
from pathlib import Path
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import game_report
import xc3_setup as setup

NS = "http://schemas.microsoft.com/win/2004/08/events/event"
REPORT = "3264ee4a-aa7f-4251-82cf-2b34e9ffadd7"


def event(values, names=None):
    data = "".join("<Data%s>%s</Data>" % (" Name='%s'" % names[i] if names else "", v) for i, v in enumerate(values))
    return "<Event xmlns='%s'><System><EventID>1</EventID></System><EventData>%s</EventData></Event>" % (NS, data)


def note(pid, module="amdvlk64.dll", version="32.0.32029.2010"):
    folder = "C:\\Users\\Someone\\game\\"
    return event(["xc3_boot.exe", "0.0.0.0", "6b384574", module, version, "6b384574", "c0000409", "0000000002e9fe45",
                  "0x%x" % pid, "0x1dd9a50a7c6256a", folder + "xc3_boot.exe", folder + module, REPORT, "", ""])


def reason(code, report=REPORT):
    return event(["127", "5", "BEX64", "Not available", "0", "xc3_boot.exe", "0.0.0.0", "6b384574", "amdvlk64.dll", "32.0.32029.2010",
                  "6b384574", "0000000002e9fe45", "c0000409", "%016x" % code, "", "C:\\x.dmp", "C:\\store", "", "0", report, "0"])


class SuddenEnd(unittest.TestCase):
    def test_the_file_is_named_for_this_process_only(self):
        line, report = setup.read_windows_note(note(77, "other.dll") + note(4884), 4884)
        self.assertEqual(line, "Windows names the file that failed: amdvlk64.dll (version 32.0 build 32029.2010), "
                               "exception 0xc0000409 at offset 0x2e9fe45")
        self.assertEqual(report, REPORT)
        self.assertIsNone(setup.read_windows_note(note(77), 4884))
        self.assertIsNone(setup.read_windows_note("", 4884))

    def test_only_a_plain_file_name_is_written(self):
        line, _ = setup.read_windows_note(note(1, "C:\\Users\\Someone\\a b.dll", "1.2"), 1)
        self.assertIn(": a_b.dll (version ?)", line)
        self.assertNotIn("Someone", line)

    def test_the_reason(self):
        self.assertEqual(setup.read_windows_reason(reason(3, "another") + reason(7), REPORT), "the reason it gave: 7, its own abort()")
        self.assertIsNone(setup.read_windows_reason(reason(7, "another"), REPORT))

    def test_a_report_keeps_the_lines(self):
        for version in ("32.0.32029.2010", "31.0.101.5"):
            line = "launcher: " + setup.read_windows_note(note(1, version=version), 1)[0]
            self.assertEqual(game_report.redact(line), line)
        line = "launcher: " + setup.read_windows_reason(reason(7), REPORT)
        self.assertEqual(game_report.redact(line), line)

    def test_when_windows_is_asked(self):
        answers = lambda args, **_: mock.Mock(stdout=(note(9) if "EventID=1000" in args[2] + args[3] else reason(7)).encode())
        with mock.patch.object(setup, "IS_WIN", True), mock.patch.object(setup, "linux_wine", return_value=False), \
                mock.patch.object(setup.subprocess, "run", side_effect=answers) as run:
            for rc in (0, 4, 1, 82, -11, 0xC000013A):
                self.assertEqual(setup.windows_notes(rc, 9), [])
            run.assert_not_called()
            self.assertEqual([x.split(":")[0] for x in setup.windows_notes(0xC0000409, 9)],
                             ["Windows names the file that failed", "the reason it gave"])
            self.assertEqual(setup.windows_notes(0xC0000409, 10, wait=0), ["Windows' event log has no note about it"])
        with mock.patch.object(setup, "IS_WIN", True), mock.patch.object(setup, "linux_wine", return_value=False), \
                mock.patch.object(setup.subprocess, "run", side_effect=FileNotFoundError):
            self.assertEqual(setup.windows_notes(0xC0000409, 9), ["Windows' event log could not be read (FileNotFoundError)"])


if __name__ == "__main__":
    unittest.main()
