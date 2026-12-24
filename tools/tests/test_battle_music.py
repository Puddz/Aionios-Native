"""The battle music settings: the same choices, in the same order, in the runtime, the launcher and the F1 menu."""
import json
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]
HEADER = (ROOT / "xc3/src/xc3_battle_music.h").read_text(encoding="utf-8")
MENU = (ROOT / "third_party/fefw-recomp/runtime/src/gfx/play/play_ui.cpp").read_text(encoding="utf-8")


def block(text: str, start: str, end: str) -> str:
    at = text.index(start)
    return text[at:text.index(end, at)]


def words(text: str) -> list[str]:
    return re.findall(r'"((?:[^"\\]|\\.)*)"', text)


class BattleMusicTests(unittest.TestCase):
    def setUp(self):
        self.choices = re.findall(r'^    \{"(\w+)", ', block(HEADER, "kMusic[] = {", "};"), re.M)
        self.keys = re.findall(r'"(battle_music_\w+)"', block(HEADER, "kKinds[] = {", "};"))
        self.assertGreater(len(self.choices), 10)
        self.assertEqual(len(self.keys), 6)

    def test_menu(self):
        menu = block(MENU, 'card_group("战斗音乐"', "for (const auto& b : kBattles)")
        self.assertEqual(words(block(menu, "kPiece[] =", "};")), self.choices)
        for names in ("kPieceZh[] =", "kPieceEn[] ="):
            names = words(block(menu, names, "};"))
            self.assertEqual(len(names), len(self.choices))
            self.assertEqual(len(set(names)), len(names))
        self.assertEqual(re.findall(r'\{"(battle_music_\w+)"', menu), self.keys)

    def test_launcher(self):
        english = words(block(block(MENU, 'card_group("战斗音乐"', "kBattles"), "kPieceEn[] =", "};"))
        settings = json.loads((ROOT / "launcher/settings.json").read_text(encoding="utf-8"))["settings"]
        mine = [s for s in settings if s["id"].startswith("battle_music_")]
        self.assertEqual([s["id"] for s in mine], self.keys)
        for s in mine:
            self.assertEqual(s["key"], "xc3/" + s["id"])
            self.assertEqual(s["default"], "game")
            self.assertEqual([c["value"] for c in s["choices"]], self.choices)
            self.assertEqual([c["label"] for c in s["choices"]], english)


if __name__ == "__main__":
    unittest.main()
