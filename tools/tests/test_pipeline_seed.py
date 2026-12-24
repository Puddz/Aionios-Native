"""The shipped pipeline list: what gets in, and how the setup adds it to a player's own list."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import pipeline_seed as ps


def rec(vs, fs=0, gs=0, **at):
    """A plain valid record; at: byte offset in the state (as b<offset>) = value."""
    state = bytearray(ps.STATE_BYTES)
    struct.pack_into("<I", state, 44, 1)                # samples
    for k, v in at.items():
        state[int(k[1:])] = v
    return struct.pack("<4Q", vs, fs, gs, 0) + bytes(state)


class PipelineSeedTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.shaders = self.dir / "shaders"
        self.spirv = self.shaders / "spirv"
        self.spirv.mkdir(parents=True)
        (self.shaders / "missing").mkdir()
        for h in (1, 2, 3, 4):
            (self.spirv / ("%016x.spv" % h)).write_bytes(b"")
        (self.shaders / "missing" / ("code_%016x.bin" % 4)).write_bytes(b"")
        self.seed, self.keys = self.dir / "s.seed", self.dir / "pipeline_keys.bin"

    def key_file(self, recs, name="k.bin", tail=b""):
        p = self.dir / name
        p.write_bytes(ps.KEYS_HEADER + b"".join(recs) + tail)
        return p

    def test_state_size(self):
        self.assertEqual(ps.STATE.size, ps.STATE_BYTES)

    def test_build_keeps_what_has_a_translation(self):
        good, second = rec(1, 2), rec(3)
        bad = [rec(9), rec(1, 9), rec(0, 2), rec(1, 2, b269=1), rec(1, b32=9), rec(1, b272=1), rec(1, b279=1)]
        ps.build([self.key_file([good, *bad, good, second], tail=b"cut off")], self.shaders, self.seed, False)
        self.assertEqual(ps.read_seed(self.seed), [good, second])
        ps.build([self.key_file([rec(2), second])], self.shaders, self.seed, False)
        self.assertEqual(ps.read_seed(self.seed), [good, second, rec(2)])

    def test_a_shader_dumped_once_counts_like_any_other(self):
        self.assertTrue((self.shaders / "missing" / ("code_%016x.bin" % 4)).is_file())
        ps.build([self.key_file([rec(1, 4)])], self.shaders, self.seed, False)
        self.assertEqual(ps.read_seed(self.seed), [rec(1, 4)])

    def test_added_after_the_players_own(self):
        ps.write_seed([rec(1), rec(2), rec(9)], self.seed)
        self.key_file([rec(3), rec(2)], self.keys.name)
        self.assertEqual(ps.add_to_keys(self.keys, self.spirv, self.seed), (1, 3))
        self.assertEqual(ps.records(self.keys.read_bytes()), [rec(3), rec(2), rec(1)])
        before = self.keys.read_bytes()
        self.assertEqual(ps.add_to_keys(self.keys, self.spirv, self.seed), (0, 3))
        self.assertEqual(self.keys.read_bytes(), before)

    def test_new_player_and_a_file_of_another_layout(self):
        ps.write_seed([rec(1)], self.seed)
        for old in (None, b"NXPKEYS1" + bytes(400)):
            if old:
                self.keys.write_bytes(old)
            self.assertEqual(ps.add_to_keys(self.keys, self.spirv, self.seed), (1, 1))
            self.keys.unlink()

    def test_a_bug_report_carries_only_what_is_new(self):
        ps.write_seed([rec(1)], self.seed)
        self.key_file([rec(1)], self.keys.name)
        self.assertEqual(ps.not_in_seed(self.keys, self.seed), b"")
        self.key_file([rec(1), rec(2), rec(9)], self.keys.name)
        z = self.dir / "report.zip"
        with zipfile.ZipFile(z, "w") as f:
            f.writestr(ps.REPORT_NAME, ps.not_in_seed(self.keys, self.seed))
        self.assertEqual(ps.records(ps.key_data(z)), [rec(2), rec(9)])
        ps.build([z], self.shaders, self.seed, False)
        self.assertEqual(ps.read_seed(self.seed), [rec(1), rec(2)])

    def test_a_damaged_seed_changes_nothing(self):
        ps.write_seed([rec(1)], self.seed)
        d = bytearray(self.seed.read_bytes())
        d[20] ^= 1
        self.seed.write_bytes(d)
        self.key_file([rec(3)], self.keys.name)
        before = self.keys.read_bytes()
        with self.assertRaises(ValueError):
            ps.add_to_keys(self.keys, self.spirv, self.seed)
        self.assertEqual(self.keys.read_bytes(), before)

    def test_the_shipped_list(self):
        recs = ps.read_seed()
        self.assertGreater(len(recs), 1000)
        self.assertEqual(len(recs), len(set(recs)))
        self.assertEqual([ps.fault(r) for r in recs if ps.fault(r)], [])


if __name__ == "__main__":
    unittest.main()
