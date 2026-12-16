"""Hand-built archive records with no game content."""
import struct
import sys
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "shader/cache"))
from extract_embedded import CONTROL_MAGIC, parse_record


def control(size, stage, length=0xd8):
    data = bytearray(length)
    data[:4] = CONTROL_MAGIC
    struct.pack_into("<I", data, 4, 201)
    struct.pack_into("<I", data, 0x30, length)
    struct.pack_into("<I", data, 0x44, size)
    struct.pack_into("<H", data, 0x56, stage)
    return data


class ShaderRecords(unittest.TestCase):
    def test_selection_offsets_and_padding(self):
        data = bytearray(2048)
        data[:4] = b"HCPS"
        struct.pack_into("<10I", data, 8, 64, 1, 0, 0, 128, 128, 1024, 512, 256, 512)
        data[128:132] = b"SLCT"
        struct.pack_into("<4I", data, 128 + 0x28, 16, 0xe0 + 0xd8, 32, 260)
        data[272:496] = control(4, 0, 0xe0)
        data[496:712] = control(4, 1)
        data[1056:1060] = b"vert"
        data[1312:1316] = b"frag"
        groups, _, _, entries, programs = parse_record(bytes(data))
        self.assertEqual(groups, 1)
        self.assertEqual([(e[0], len(e[1])) for e in entries], [(b"vert", 224), (b"frag", 216)])
        self.assertEqual(len(programs), 1)

    def test_nested_firehawk_without_outer_controls(self):
        body = control(4, 2, 0xe0)
        struct.pack_into("<II", body, 0xd8, 0xe0, 8)
        body += bytes(8) + b"geom"
        payload = zlib.compress(body)
        record = b"ARC\0cmp\0zlib" + struct.pack("<II", len(payload), len(body)) + payload
        self.assertEqual([e[0] for e in parse_record(record)[3]], [b"geom"])
        self.assertEqual(parse_record(record[:-2])[3], [])

    def test_ndsr_uses_only_the_backward_reference(self):
        data = bytearray(8192)
        data[:4] = b"NDSR"
        struct.pack_into("<4I", data, 32, 512, 0, 256, 4 << 4)
        data[256:260] = b"code"
        data[512:728] = control(4, 1)
        data[728:732] = b"junk"
        self.assertEqual([e[0] for e in parse_record(bytes(data))[3]], [b"code"])

    def test_legacy_group(self):
        record = bytes(control(4, 0)).ljust(4096, b"\0") + b"vert"
        self.assertEqual([e[0] for e in parse_record(record)[3]], [b"vert"])
