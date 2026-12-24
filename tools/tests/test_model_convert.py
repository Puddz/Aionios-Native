#!/usr/bin/env python3
"""Unit tests for tools/mods/model_convert.py, with models made up here (no game file is needed)."""
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "mods"))

import model_convert as mc  # noqa: E402

PAGE = 0x1000
APP = "040074F013262001"


def record(content, name=b"0000"):
    raw = zlib.compress(content)
    out = struct.pack("<4sIIII", b"xbc1", 1, len(content), len(raw), 7) + name.ljust(28, b"\0") + raw
    return out + bytes(-len(out) % 16)


def shaders(techniques, switch1, tag=b""):
    """A shader part. A technique is (attributes {name: place}, buffers {name: (handle, size)}, samplers {name: handle})."""
    slcts, offsets = b"", []
    for attributes, buffers, samplers in techniques:
        p = bytearray(32 + 60)                          # one program, right after the technique's own header
        strings = b""

        def text(name, base):
            nonlocal strings
            strings += name.encode() + b"\0"
            return base + len(strings) - len(name) - 1
        tables = 92 + 16 * len(buffers) + 12 * len(samplers) + 8 * len(attributes)
        bo, so, ao = 92, 92 + 16 * len(buffers), 92 + 16 * len(buffers) + 12 * len(samplers)
        body = b"".join(struct.pack("<IHHIHH", text(n, tables), 0, 0, 0, h, size) for n, (h, size) in buffers.items())
        body += b"".join(struct.pack("<IIHH", text(n, tables), 0, h, 0) for n, h in samplers.items())
        body += b"".join(struct.pack("<II", text(n, tables), at) for n, at in attributes.items())
        struct.pack_into("<HHIIHHIIHHII", p, 32, len(buffers), 0, bo, 0, 0, 0, 0, 0, len(samplers), 0, so, 0)
        struct.pack_into("<II", p, 32 + 48, len(attributes), ao)
        slct = struct.pack("<4sIIIIII", b"SLCT", 0, 0, 0, 1, 32, 0) + bytes(4)
        slct += struct.pack("<II", 40, 0) + bytes(p) + body + strings
        slct += bytes(-len(slct) % 16)
        offsets.append(len(slcts))
        slcts += slct
    head = 4 + 48
    slct_at = head + 8 * len(offsets)
    code_at = slct_at + len(slcts)
    code = struct.pack("<I", mc.MAXWELL if switch1 else 0x020C0481) + tag
    out = b"HCPS" + struct.pack("<12I", 1010, head, len(offsets), 0, 0, slct_at, len(slcts), code_at, len(code), 0, 0, 0)
    return out + b"".join(struct.pack("<II", o, 0) for o in offsets) + slcts + code


def model(spch, materials, vertex=b"V" * 100, low=b"L" * 50, textures=(b"T" * 500, b"U" * 900), after=b"after"):
    """(wimdo, wismt). `after` is what follows the streaming header in the .wimdo, inside the header's padding."""
    first, entries = b"", []
    for kind, part in ((0, vertex), (1, spch), (2, low)):
        first += bytes(-len(first) % PAGE)
        entries.append((len(first), len(part), 0, kind, 0, 0))
        first += part
    first += bytes(-len(first) % PAGE)
    entries += [(0, len(t), i + 3, 3, 0, 0) for i, t in enumerate(textures)]
    streams = [record(first)] + [record(t) for t in textures]
    entries_at, streams_at = 0x5C, 0x5C + 20 * len(entries)
    real = streams_at + 12 * len(streams) + 2       # two bytes of names, then padding
    size = -(-(real + 12) // 16) * 16
    head = bytearray(size)
    struct.pack_into("<6I", head, 0, 4097, 15, len(entries), entries_at, len(streams), streams_at)
    struct.pack_into("<7I", head, 24, 0, 1, 2, 0, 1, 3, len(textures))
    head[real - 2:real] = b"n\1"
    for i, e in enumerate(entries):
        struct.pack_into("<IIHHII", head, entries_at + 20 * i, *e)
    at = 16 + size
    for i, s in enumerate(streams):
        struct.pack_into("<III", head, streams_at + 12 * i, len(s), len(mc.unpack_xbc1(s)[0]), at)
        at += len(s)
    wismt = struct.pack("<4sIII", b"DRSM", 10001, size, 16) + bytes(head) + b"".join(streams)
    names = b"".join(m.encode() + b"\0" for m in materials)
    table = b""
    for i in range(len(materials)):
        name = 0x20 + 0x74 * len(materials) + sum(len(m) + 1 for m in materials[:i])
        table += struct.pack("<I", name) + bytes(0x70)
    mats = struct.pack("<II", 0x20, len(materials)) + bytes(0x18) + table + names
    mats += bytes(-len(mats) % 16)
    wimdo = bytearray(0x50)
    struct.pack_into("<4sIII", wimdo, 0, b"DMXM", 10112, 0, 0x50)
    struct.pack_into("<I", wimdo, 0x24, 0x50 + len(mats))
    return bytes(wimdo) + mats + bytes(head[:-(-real // 4) * 4]) + after, wismt


TECH = [({"vPos": 0, "nWgtIdx": 1}, {"U_Mate": (257, 128)}, {"s0": 256, "s1": 257}),
        ({"vPos": 0}, {"U_Static": (1, 64)}, {"s0": 256, "texRef": 260})]
# The same shaders as the Switch 2 Edition lists them: more names, another stage for a buffer, other places for engine textures.
TECH2 = [({"vPos": 0, "nWgtIdx": 1, "gOutPro": 2}, {"U_Mate": (513, 128)}, {"s0": 256, "s1": 257, "s2": 258}),
         ({"vPos": 0}, {"U_Static": (1, 64)}, {"s0": 256, "texRef": 262})]
OTHER = [({"vPos": 0}, {"U_Mate": (257, 16)}, {"s0": 256})] * 2


class FakeGame:
    files = {}

    def __init__(self, dlc=None):
        pass

    def stamp(self):
        return [sorted(self.files)]

    def paths(self):
        return self.files

    def get(self, path):
        return self.files.get(path)


def game_with(**models):
    g = type("G", (FakeGame,), {"files": {}})
    for name, (wimdo, wismt) in models.items():
        g.files["chr/ch/%s.wimdo" % name], g.files["chr/ch/%s.wismt" % name] = wimdo, wismt
    return g


class ConvertModelTests(unittest.TestCase):
    def setUp(self):
        self.s2 = shaders(TECH2, False, b"switch 2 code" * 900)
        self.game = game_with(own=model(self.s2, ["body", "body_outline"], vertex=b"g" * 9000),
                              far=model(shaders(OTHER, False), ["arm", "leg"]))

    def check(self, made, before):
        wimdo, wismt, _ = made
        old, new = mc.Model(before[1]), mc.Model(wismt)
        self.assertEqual(new.part(mc.SHADER), self.s2)
        self.assertFalse(new.shaders.switch1)
        self.assertEqual(new.part(mc.VERTEX), old.part(mc.VERTEX))
        self.assertEqual(new.part(mc.LOW_TEXTURES), old.part(mc.LOW_TEXTURES))
        for e in new.entries[:3]:
            self.assertEqual(e[0] % PAGE, 0)
        self.assertEqual(new.entries[3:], old.entries[3:])
        for i in range(1, len(old.streams)):
            self.assertEqual(mc.unpack_xbc1(wismt, new.streams[i][2]), mc.unpack_xbc1(before[1], old.streams[i][2]))
            self.assertEqual(new.streams[i][2] % 16, 0)
        self.assertEqual(new.streams[0][1], len(new.first))
        self.assertEqual(new.streams[-1][2] + new.streams[-1][0], len(wismt))
        self.assertTrue(mc.same_head(wimdo, new.head))
        self.assertTrue(wimdo.endswith(b"after"))
        self.assertEqual(len(wimdo), len(before[0]))
        self.assertEqual(wimdo[:mc.head_offset(wimdo)], before[0][:mc.head_offset(wimdo)])

    def test_shaders_are_exchanged_and_nothing_else(self):
        mod = model(shaders(TECH, True, b"switch 1"), ["body", "body_outline"], vertex=b"mine" * 2000)
        made = mc.convert_model("chr/ch/own", *mod, self.game())
        self.check(made, mod)
        self.assertEqual(made[2], "chr/ch/own")

    def test_outfit_in_another_models_place(self):
        mod = model(shaders(TECH, True), ["body", "body_outline"])
        made = mc.convert_model("chr/ch/far", *mod, self.game())
        self.check(made, mod)
        self.assertEqual(made[2], "chr/ch/own")

    def test_no_model_has_these_shaders(self):
        mod = model(shaders(TECH[:1], True), ["body"])
        with self.assertRaisesRegex(mc.ModelError, "not those of any model"):
            mc.convert_model("chr/ch/own", *mod, self.game())
        with self.assertRaisesRegex(mc.ModelError, "no such model"):
            mc.convert_model("chr/ch/new", *mod, self.game())

    def test_a_shader_that_needs_something_else_does_not_fit(self):
        s2 = mc.Shaders(self.s2)
        self.assertTrue(mc.Shaders(shaders(TECH, True)).fits(s2))
        for what, value in ((0, {"vPos": 0, "nWgtIdx": 2}), (0, {"vPos": 0, "vNormal": 3}), (1, {"U_Mate": (257, 112)}),
                            (1, {"U_Bone": (257, 128)}), (2, {"s0": 257}), (2, {"texNew": 260})):
            t = [list(TECH[0]), TECH[1]]
            t[0][what] = value
            self.assertFalse(mc.Shaders(shaders(t, True)).fits(s2), value)

    def test_switch_2_models_are_left_alone(self):
        self.assertIsNone(mc.convert_model("chr/ch/own", *model(self.s2, ["body"]), self.game()))
        # The game's own file there still has Switch 1 shaders: a mod's is used as it is.
        g = game_with(own=model(shaders(TECH, True), ["body"]))
        self.assertIsNone(mc.convert_model("chr/ch/own", *model(shaders(TECH, True), ["body"]), g()))

    def test_only_one_of_the_two_files(self):
        mod = model(shaders(TECH, True), ["body"], vertex=b"g" * 9000)
        wimdo, wismt, _ = mc.convert_model("chr/ch/own", mod[0], None, self.game())
        self.assertIsNone(wismt)
        self.assertTrue(mc.same_head(wimdo, mc.Model(self.game.files["chr/ch/own.wismt"]).head))
        with self.assertRaisesRegex(mc.ModelError, r"needs a \.wimdo"):
            mc.convert_model("chr/ch/own", None, mod[1], self.game())
        other = model(shaders(TECH, True), ["body"], vertex=b"x")
        with self.assertRaisesRegex(mc.ModelError, "do not belong together"):
            mc.convert_model("chr/ch/own", other[0], mod[1], self.game())


class GameTests(unittest.TestCase):
    def test_which_copy_of_a_file_counts(self):
        """The game takes the main add-on's files first, those in its dlc01 to dlc04 before the rest, then the newest add-on's."""
        holds = {"9/romfs/bf3": "abc", "1/romfs/bf3_dlc01": "bce", "4/romfs/bf3_dlc04": "bcde", "9/romfs/dlc01/bf3_dlc01": "c",
                 "9/romfs/dlc04/bf3_dlc04": "d"}
        with tempfile.TemporaryDirectory() as tmp:
            for name, files in holds.items():
                arh = Path(tmp, name + ".arh")
                arh.parent.mkdir(parents=True, exist_ok=True)
                arh.write_text(files)
                arh.with_suffix(".ard").write_text(name)
            Path(tmp, "9/romfs/movie").mkdir()
            Path(tmp, "9/romfs/movie/A.webm").write_text("film")
            entries = lambda arh: [{"path": "/" + c.upper(), "offset": 0, "comp": len(arh.with_suffix(".ard").read_text()),
                                    "flags": 0} for c in arh.read_text()]
            with mock.patch.object(mc.arh_index, "load_arh_entries", entries):
                game = mc.Game(tmp)
                got = {c: game.get(c).decode() for c in "abcde"}
                self.assertEqual(got, {"a": "9/romfs/bf3", "b": "9/romfs/bf3", "c": "9/romfs/dlc01/bf3_dlc01",
                                       "d": "9/romfs/dlc04/bf3_dlc04", "e": "4/romfs/bf3_dlc04"})
                self.assertEqual(game.get("movie/a.webm"), b"film")
                self.assertEqual(len(game.stamp()), len(holds))


class PrepareTests(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.root = Path(t.name)
        self.mods, self.out = self.root / "mods", self.root / "cache"
        self.mods.mkdir()
        self.game = game_with(own=model(shaders(TECH2, False), ["body"]))
        self.log = []

    def put(self, path, data):
        p = self.mods / path
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)

    def run_it(self, ini=None):
        self.log = []
        with mock.patch.object(mc, "Game", self.game):
            return mc.prepare(self.mods, self.root, self.out, ini, APP, self.log.append)

    def test_a_mod_from_start_to_removal(self):
        a, b = model(shaders(TECH, True), ["body"])
        base = "Hair/unpacked/atmosphere/contents/010074F013262000/romfs/chr/ch/"
        self.put(base + "OWN.wimdo", a)
        self.put(base + "OWN.wismt", b)
        self.assertEqual(self.run_it(), 2)
        self.assertIn("mods: Hair: chr/ch/own is a Switch 1 model: converted", self.log)
        made = self.out / "Hair" / "chr" / "ch" / "own.wismt"
        self.assertFalse(mc.Model(made.read_bytes()).shaders.switch1)
        # Nothing changed: nothing is made again, and the log still says it.
        stamp = made.stat().st_mtime_ns
        with mock.patch.object(mc, "convert_model", side_effect=AssertionError):
            self.assertEqual(self.run_it(), 2)
        self.assertEqual(made.stat().st_mtime_ns, stamp)
        self.assertEqual(len(self.log), 1)
        # Switched off: its files go.
        ini = self.root / "nxrt.ini"
        ini.write_text("[mods]\ndisabled = Other, Hair\n", encoding="utf-8")
        self.assertEqual(self.run_it(ini), 0)
        self.assertEqual([p.name for p in self.out.iterdir()], [mc.MANIFEST])

    def test_what_cannot_be_used_is_left_empty(self):
        a, b = model(shaders(TECH[:1], True), ["body"])
        self.put("Bad/romfs/chr/ch/own.wimdo", a)
        self.put("Bad/romfs/chr/ch/own.wismt", b)
        self.put("Bad/romfs/chr/ch/cut.wismt", b[:300])
        self.assertEqual(self.run_it(), 3)
        for name in ("own.wimdo", "own.wismt", "cut.wismt"):
            self.assertEqual((self.out / "Bad" / "chr" / "ch" / name).stat().st_size, 0)
        self.assertEqual(sum("cannot be used" in x for x in self.log), 2)

    def test_notes_on_other_files(self):
        def bdat(tables):
            body, offsets = b"", []
            for name, columns, rows in tables:
                offsets.append(16 + 4 * len(tables) + len(body))
                body += b"BDAT" + struct.pack("<11I", 0x3004, columns, rows, 1, 0, 48, 48, 48, 4, 48, 5) + struct.pack("<BI", 0, name) + bytes(3)
            return b"BDAT" + struct.pack("<III", 0x01001004, len(tables), 16 + 4 * len(tables) + len(body)) + struct.pack("<%dI" % len(offsets), *offsets) + body
        self.game.files["bdat/a.bdat"] = bdat([(1, 3, 10), (2, 3, 10), (3, 1, 1)])
        self.game.files["bdat/b.bdat"] = bdat([(1, 3, 10)])
        self.put("Data/romfs/bdat/a.bdat", bdat([(1, 3, 10), (2, 3, 9)]))
        self.put("Data/romfs/bdat/b.bdat", bdat([(1, 3, 12)]))
        self.put("Data/romfs/bdat/ub/new.bdat", b"x")
        self.assertEqual(self.run_it(), 0)
        self.assertEqual(len(self.log), 2)
        self.assertIn("1 of its 3 files are not in this version of the game: bdat/ub/new.bdat", self.log[0])
        self.assertIn("bdat/a.bdat is for an older version of the game (2 of its tables", self.log[1])

    def test_only_its_own_folder_is_cleaned(self):
        self.out.mkdir()
        (self.out / "photo.png").write_bytes(b"mine")
        with self.assertRaises(ValueError):
            self.run_it()
        self.assertTrue((self.out / "photo.png").is_file())

    def test_no_mods_leaves_nothing(self):
        self.assertEqual(self.run_it(), 0)
        self.assertFalse(self.out.exists())

    def test_a_download_with_variants_says_so(self):
        for v in ("Blue", "Red"):
            self.put("Pack/Pack 1.2/%s/romfs/chr/ch/own.wimdo" % v, b"x")
        self.assertEqual(self.run_it(), 0)
        self.assertEqual(self.log, ["mods: Pack: holds 2 variants and is not used: keep the folder of the one you want and "
                                    "remove the others"])

    def test_folder_layouts(self):
        for name, layout, want in (("a", "romfs", 1), ("b", "010074F013263004/romfs", 1), ("c", "contents/040074f013262001/romfs", 1),
                                   ("d", "x/y/romfs", 1), ("e", "w/x/y/z/romfs", 0), ("f", "0100E95004038001/romfs", 1)):
            (self.mods / name / layout).mkdir(parents=True)
            self.assertEqual(len(mc.romfs_roots(self.mods / name, APP)), want, name)
        for v in ("one", "two"):
            (self.mods / "g" / v / "romfs").mkdir(parents=True)
        self.assertEqual(mc.romfs_roots(self.mods / "g", APP), [])
        for v in ("010074F013262000", "010074F013263001", "0100E95004038001"):
            (self.mods / "h" / "contents" / v / "romfs").mkdir(parents=True)
        self.assertEqual([p.parent.name for p in mc.romfs_roots(self.mods / "h", APP)], ["010074F013262000", "010074F013263001"])


if __name__ == "__main__":
    unittest.main()
