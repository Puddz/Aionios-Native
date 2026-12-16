#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The optional native analytics package is separate from the player's history."""
import json
import zipfile
from types import SimpleNamespace
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "setup"))
import xc3_setup as setup


class CombatPackage(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.app = Path(temp.name) / "Aionios Native"
        self.data = Path(temp.name) / "data"
        self.ini = self.data / "nxrt.ini"
        self.package = self.data / "mods" / "Iris.zip"
        self.package.parent.mkdir(parents=True)
        self.ini.write_text("[xc3]\niris = true\n")
        self.source = self.app.parent / "download.zip"
        self.spec = {"schema": 1, "id": "Iris", "platform": "windows-x64", "library": "Iris.dll",
                     "entry": "IrisOpenV1", "interfaces": {"combat": 1, "canvas": 1, "input": 1}}
        self.build = next(iter(setup.SUPPORTED))

    def load_state(self):
        return {"game": {"key": {"build_id": self.build}}}

    def environment(self):
        env = {"NXRT_COMBAT_PACKAGE": "stale", "NXRT_COMBAT_BUILD": "old", "NXRT_COMBAT_DATA": "old"}
        setup.combat_environment(self, env)
        return env

    def pack(self, spec, extra=None, dll=b"MZfixture"):
        with zipfile.ZipFile(self.source, "w") as archive:
            for name, data in [("manifest.json", json.dumps(spec)), ("Iris.dll", dll),
                               ("README.md", "doc"), ("assets/iris.svg", "icon")]:
                archive.writestr("mods/Iris/" + name, data)
            if extra:
                archive.writestr(extra, "unexpected")

    def install(self):
        return setup.cmd_install_iris(SimpleNamespace(data=self.data, iris_zip=self.source))

    def test_package(self):
        self.assertEqual(self.environment(), {})
        self.pack(self.spec)
        self.assertEqual(self.install(), setup.EXIT_OK)
        env = self.environment()
        dll = Path(env["NXRT_COMBAT_PACKAGE"])
        self.assertEqual(dll.read_bytes(), b"MZfixture")
        self.assertEqual(env["NXRT_COMBAT_BUILD"], self.build)
        history = self.data / "mods" / "Iris"
        self.assertEqual(env["NXRT_COMBAT_DATA"], str(history))
        history.mkdir()
        (history / "history.db").write_bytes(b"fixture")
        self.pack(self.spec, dll=b"MZupgrade")
        self.assertEqual(self.install(), setup.EXIT_OK)
        self.assertNotEqual(self.environment()["NXRT_COMBAT_PACKAGE"], str(dll))
        self.build = "unknown"
        self.assertEqual(self.environment(), {})
        self.package.unlink()
        self.assertEqual((history / "history.db").read_bytes(), b"fixture")

    def test_invalid_update_preserves_installed_package(self):
        self.pack(self.spec)
        self.assertEqual(self.install(), setup.EXIT_OK)
        original = self.package.read_bytes()
        for bad in [None, [], dict(self.spec, library="../Iris.dll"), dict(self.spec, schema=True),
                    dict(self.spec, interfaces={"combat": 2})]:
            self.pack(bad)
            self.assertEqual(self.install(), setup.EXIT_FAIL)
        self.pack(self.spec, "../outside")
        self.assertEqual(self.install(), setup.EXIT_FAIL)
        self.assertEqual(self.package.read_bytes(), original)
        self.assertFalse((self.data / "outside").exists())

    def test_opt_in_and_removal(self):
        self.pack(self.spec)
        self.ini.write_text("[xc3]\niris = false\n")
        self.assertEqual(self.install(), setup.EXIT_OK)
        self.assertEqual(self.environment(), {})
        self.assertFalse((self.data / "cache").exists())
        self.ini.write_text("[xc3]\niris = on\n")
        self.assertTrue(self.environment())
        self.package.unlink()
        self.assertEqual(self.environment(), {})
        self.package.write_bytes(b"broken")
        self.assertEqual(self.environment(), {})

    def test_inherited_environment(self):
        with patch.dict(os.environ, {"NXRT_COMBAT_PACKAGE": "stale", "NXRT_COMBAT_DATA": "old"}):
            self.assertFalse(any(k.startswith("NXRT_COMBAT_") for k in setup.game_env(self)))


if __name__ == "__main__":
    unittest.main()
