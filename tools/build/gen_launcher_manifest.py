# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the settings, config and groups blocks of recomplauncher.json from launcher/settings.json.

launcher/settings.json describes every launcher setting once; Aionios.exe builds its Settings panel from it, and
RecompLauncher reads the same settings from recomplauncher.json. This script keeps the two in step.

    python tools/build/gen_launcher_manifest.py           # rewrite recomplauncher.json
    python tools/build/gen_launcher_manifest.py --check   # exit 1 when recomplauncher.json is out of date

Left out of the manifest: settings of a launcher-only config (they are about Aionios.exe itself), and the choices a
setting fills in on the player's PC ("dynamic": monitors, audio devices) - RecompLauncher gets the fixed ones.
Added as written: the entries of "recomplauncher_settings", which only RecompLauncher shows.
"""
import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SETTINGS = ROOT / "launcher" / "settings.json"
# At the top of the repository: RecompLauncher's repository check looks for it next to the README.
MANIFEST = ROOT / "recomplauncher.json"


def build(table):
    configs = {c["id"]: c for c in table["configs"]}
    config_out = []
    for c in table["configs"]:
        if c.get("launcher_only"):
            continue
        config_out.append({"id": c["id"], "format": "ini", "file": [{"path": "{data}/" + c["file"]}]})
    used_groups = []
    settings_out = []
    for s in table["settings"]:
        cfg = configs[s["in"]]
        if cfg.get("launcher_only"):
            continue
        out = {"id": s["id"], "label": s["label"]}
        if s.get("help"):
            out["help"] = s["help"]
        out["in"] = s["in"]
        if "slider" in s:
            sl = s["slider"]
            out["slider"] = {"key": s["key"], "min": sl["min"], "max": sl["max"], "step": sl["step"], "format": sl.get("format", "%g")}
        else:
            choices = s["choices"]
            if len(choices) < 2:
                continue        # only filled in on the PC (audio devices): RecompLauncher needs at least two
            out["choices"] = [{"label": c["label"], "set": {s["key"]: c["value"]}} for c in choices]
        if "default" in s:
            out["defaults"] = {s["key"]: s["default"]}
        out["group"] = s["group"]
        if s.get("advanced"):
            out["advanced"] = True
        settings_out.append(out)
        if s["group"] not in used_groups:
            used_groups.append(s["group"])
    # Settings only RecompLauncher shows (a choice of command-line arguments, say): passed through as written.
    for s in table.get("recomplauncher_settings", []):
        settings_out.append(s)
        if s.get("group") and s["group"] not in used_groups:
            used_groups.append(s["group"])
    groups_out = [{"id": g["id"], **({"advanced": True} if g.get("advanced") else {})}
                  for g in table["groups"] if g["id"] in used_groups]
    return config_out, settings_out, groups_out


def render(manifest, table):
    config_out, settings_out, groups_out = build(table)
    m = dict(manifest)
    for k in ("config", "groups", "settings"):
        m.pop(k, None)
    # keep the manifest's own order, with the three generated blocks after "saves"
    out = {}
    for k, v in m.items():
        out[k] = v
        if k == "saves":
            out["config"] = config_out
            out["groups"] = groups_out
            out["settings"] = settings_out
    if "settings" not in out:
        out.update(config=config_out, groups=groups_out, settings=settings_out)
    return json.dumps(out, indent=2, ensure_ascii=False) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true", help="exit 1 when recomplauncher.json is out of date")
    a = ap.parse_args(argv)
    table = json.loads(SETTINGS.read_text(encoding="utf-8"))
    old = MANIFEST.read_text(encoding="utf-8")
    new = render(json.loads(old), table)
    if a.check:
        if old != new:
            print("recomplauncher.json is out of date: run python tools/build/gen_launcher_manifest.py")
            return 1
        print("recomplauncher.json matches launcher/settings.json")
        return 0
    if old != new:
        MANIFEST.write_text(new, encoding="utf-8", newline="\n")
        print("wrote " + str(MANIFEST.relative_to(ROOT)))
    else:
        print("recomplauncher.json is up to date")
    return 0


if __name__ == "__main__":
    sys.exit(main())
