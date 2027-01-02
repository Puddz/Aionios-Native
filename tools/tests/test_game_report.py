"""F1 uses private pipes only. All requests in this suite use a mock transport."""
import gzip
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import game_report as report


class ReportTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.prev = "play-20261230-100000.log"
        self.now = "play-20261230-100100.log"
        self.logs = self.root / "logs"
        self.logs.mkdir()
        (self.logs / self.prev).write_text("SDL event: focus lost\nlauncher: game process ended with signal 11\n")
        (self.logs / self.now).write_text("current\nF8: BUG MARK reports/marks/mark-20261230-100130 (test)\n")
        self.mark = self.root / "reports" / "marks" / "mark-20261230-100130"
        self.mark.parent.mkdir(parents=True)
        self.mark.with_suffix(".txt").write_text("mark text\n")
        self.mark.with_suffix(".png").write_bytes(b"\x89PNG\r\n\x1a\nTESTIEND\xaeB\x60\x82")
        self.enterContext(patch.object(Path, "cwd", return_value=self.root))
        self.enterContext(patch.dict(os.environ, AIONIOS_LOG_NOW=self.now, AIONIOS_LOG_PREV=self.prev))
        self.http = self.enterContext(patch.object(report.http.client, "HTTPSConnection")).return_value
        self.http.getresponse.return_value.status = 201
        self.http.getresponse.return_value.read.return_value = b'{"id":"0123456789abcdef0123456789abcdef"}'

    def process(self, data):
        out = io.BytesIO()
        report.run(io.BytesIO(data), out)
        return out.getvalue()

    def test_preview_cancel_or_inexact_consent_never_connects(self):
        for command in (b"", b"send\n", b"SEND", b"YES\n"):
            preview = self.process(b"3 2 test\n" + command)
            self.assertIn(b"focus lost", preview)
            self.assertIn(b"signal 11", preview)
            self.assertIn(b"current", preview)
            self.assertNotIn(b"mark text", preview)
        report.http.client.HTTPSConnection.assert_not_called()

    def test_both_logs_only_after_approval(self):
        result = self.process(b"3 2 overlay\nSEND\n")
        self.assertIn(b"sent 0123456789abcdef0123456789abcdef", result)
        verb, route, body, headers = self.http.request.call_args.args
        self.assertEqual((verb, route, headers["Content-Encoding"]), ("POST", report.ROUTE, "gzip"))
        body = body.getvalue()
        self.assertEqual(headers["Content-Length"], str(len(body)))
        obj = json.loads(gzip.decompress(body))
        self.assertEqual(set(obj), {"previousLog", "currentLog", "consent", "title", "description"})
        for key in ("currentLog", "previousLog", "title", "description"):
            self.assertIn(obj[key].encode(), result)

    def test_previous_only(self):
        self.process(b"1 1 \nSEND\n")
        self.assertNotIn("currentLog", json.loads(gzip.decompress(self.http.request.call_args.args[2].getvalue())))

    def test_first_launch_and_separate_mark_consent(self):
        for flags in (2, 6, 10, 14):
            view, body = report.prepare(self.root, self.now, "", flags, 0, "")
            obj = json.loads(gzip.decompress(body))
            self.assertNotIn("previousLog", obj)
            self.assertEqual("markText" in obj, bool(flags & 4))
            self.assertEqual("screenshotPng" in obj, bool(flags & 8))
            self.assertEqual("screenshotConsent" in obj, bool(flags & 8))
            self.assertEqual(b".png" in view, bool(flags & 8))

    def test_everything_together_with_a_large_picture(self):
        def picture(size):
            head, tail = b"\x89PNG\r\n\x1a\n", b"IEND\xaeB\x60\x82"
            return head + os.urandom(size - len(head) - len(tail)) + tail
        line = "[ 12.345678 I t1 -] a line of an ordinary play log %d\n"
        long = "".join(line % i for i in range(40000))
        (self.logs / self.prev).write_text(long)
        (self.logs / self.now).write_text(long + "F8: BUG MARK reports/marks/mark-20261230-100130 (test)\n")
        self.mark.with_suffix(".txt").write_text(long[:500000])
        png = self.mark.with_suffix(".png")
        png.write_bytes(picture(report.PICTURE))
        view, body = report.prepare(self.root, self.now, self.prev, 15, 0, "")
        self.assertIn(b"mark-20261230-100130.png (%d bytes)" % report.PICTURE, view)
        self.assertEqual(len(json.loads(gzip.decompress(body))["screenshotPng"]), 16 * report.MIB)
        png.write_bytes(picture(report.PICTURE + 1))   # one byte too many: the half size copy, or nothing
        with self.assertRaises((ValueError, OSError)):
            report.prepare(self.root, self.now, self.prev, 15, 0, "")
        self.mark.with_suffix(".small.png").write_bytes(picture(4096))
        view, body = report.prepare(self.root, self.now, self.prev, 15, 0, "")
        self.assertIn(b"mark-20261230-100130.small.png (4096 bytes)", view)

    def test_unrelated_marks_and_unsafe_names(self):
        (self.logs / self.now).write_text("no marks this run\n")
        for flags in (0, 6, 10):
            self.assertIn(b"error", self.process(("%d 0 \nSEND\n" % flags).encode()))
        with self.assertRaises(ValueError):
            report.prepare(self.root, self.now, "../save/file", 1, 0, "")
        report.http.client.HTTPSConnection.assert_not_called()

    def test_privacy_and_truncation(self):
        sample = "C:\\Users\\someone\\data\n/home/someone/test\nuser@example.org\nBearer xyz\n192.0.2.1\n"
        (self.logs / self.now).write_text("first\n" + sample + "noise\n"*300000 + "last\n")
        preview, body = report.prepare(self.root, self.now, "", 2, 0, "http://example.org")
        for content in (preview, gzip.decompress(body)):
            for secret in (b"example.org", b"someone", b"192.0.2.1", b"xyz"):
                self.assertNotIn(secret, content)
            for item in (b"first", b"middle omitted", b"last"):
                self.assertIn(item, content)

    def test_no_retry_or_redirect(self):
        for status in (301, 413, 429, 503):
            self.http.reset_mock()
            self.http.getresponse.return_value.status = status
            self.assertIn(("error %d" % status).encode(), self.process(b"2 0 \nSEND\n"))
            self.http.request.assert_called_once()

    def test_log_counters_namespaces_and_private_data(self):
        safe = "[12:34:56] report: @0.146152 frame\nnn::codec movie::AudioDecoder\nnn::audio::detail"
        self.assertEqual(report.redact(safe), safe)
        for value in ("[::1]:80", "2001:db8:0:1::", "fe80::abcd%eth0", "::ffff:192.0.2.1",
                      "a@1.2", "a@example.org", r"\\.\DISPLAY1", "/home/example", "token=abc"):
            for prefix in ("", "[time] report: @0.123 "):
                self.assertEqual(report.redact(prefix + value), "[private line removed]")

    def test_what_a_lost_card_did_last_is_sent(self):
        lines = ["[ 48.761951 E t1 nvn-render] gfx: devicelost: " + text for text in (
            "--- how far the card got ([gfx] progress_markers; started: its commands were read, finished: it and all before it is done) ---",
            "render: started #346416, finished #346415, recorded up to #347292",
            "  NOT FINISHED   #346416 [pass 960x540 c6:37 d:130] frame 2398 submission 2399, 29 draws: vs+fs 13b53e53b19cb3e2+db5b470d616934a8 x3",
            "upscaler: chosen fsr3, running FSR 3.1.6, 960x540 to 1280x720; FSR contexts alive 1",
            "card: AMD Radeon(TM) Graphics, driver 2.0.353 (AMD proprietary driver, 26.12.1 (LLPC))")]
        self.assertEqual(report.redact("\n".join(lines)).splitlines(), lines)

    def test_optional_build_details(self):
        for name in ("engine/game_report.py", "engine/xc3_setup.py", "runtime/xc3_rt.dll", "runtime/libxc3_rt.so"):
            path = self.root / name
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(b"fixture")
        (self.root / "version.txt").write_text("1.2.3\n")
        with patch.object(report, "__file__", str(self.root / "engine/game_report.py")):
            view, body = report.prepare(self.root, self.now, "", 18, 0, "")
        data = json.loads(gzip.decompress(body))
        for key in ("version", "platform", "fingerprint"):
            self.assertIn(data[key].encode(), view)
        self.assertEqual(data["version"], "1.2.3")
        (self.root / "engine/xc3_setup.py").write_bytes(b"changed")
        self.assertNotEqual(data["fingerprint"], report.build_details(self.root)["fingerprint"])
        report.http.client.HTTPSConnection.assert_not_called()
