# SPDX-License-Identifier: GPL-3.0-or-later
"""Settings smoke test: start a built install with some launcher settings and check the game's log.

The settings go in through the launcher itself (Aionios.exe --set id=value), so the test covers the same code a
player's click runs; the game is started by the setup engine's `play`, as the launcher's Play button does. The
settings files (nxrt.ini, controls.ini, launcher.ini) are put back afterwards, whatever happens.

    python tools/tests/settings_smoke.py --install <release folder> \
        --set window_mode=borderless --expect "window: borderless" --seconds 40

    --set id=value      a launcher setting (launcher/settings.json ids); repeatable
    --expect REGEX      a line the play log must have; repeatable
    --reject REGEX      a line the play log must not have; repeatable (GUEST TRAP and HOST EXCEPTION always are)
    --seconds N         how long the game runs (default 40)
    --headless          no window (the runtime renders off screen; window settings then do nothing)
    --press SPEC        XC2_PRESS for the run, e.g. A@40,A@45
                        (NAME@seconds, +seconds held; sticks LSU/LSD/LSL/LSR/RSU/..., *0..1 for a partial
                        deflection; items overlap: A@40,LSU@50+10,RSR*0.5@52+3)
    --ini FILE:SEC/KEY=VALUE  a key the launcher does not offer, written straight into nxrt.ini or controls.ini
                        (e.g. controls.ini:fps/in_screenshots=1); repeatable, put back afterwards like the rest
    --env KEY=VALUE     extra environment for the run; repeatable
    --keep              leave the settings as the test set them

Exit 0 when every expectation held, 1 when one did not, 2 when the run could not be made.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ALWAYS_REJECT = [r"GUEST TRAP", r"HOST EXCEPTION"]
FILES = ("nxrt.ini", "controls.ini", "launcher.ini")


def ini_set(path, section, key, value):
    """Set one key in an ini file, keeping every other line: replaced in its section, else added at the section's end."""
    lines = path.read_text(encoding="utf-8").splitlines() if path.exists() else []
    cur, end = None, None
    for i, line in enumerate(lines):
        t = line.strip()
        if t.startswith("[") and t.endswith("]"):
            cur = t[1:-1].strip()
            continue
        if cur == section:
            end = i if t else end
            if end is None:
                end = i - 1     # the section header itself
            if "=" in t and not t.startswith(("#", ";")) and t.split("=", 1)[0].strip() == key:
                lines[i] = "%s = %s" % (key, value)
                break
    else:
        if end is None:
            lines += ["", "[%s]" % section, "%s = %s" % (key, value)]
        else:
            lines.insert(end + 1, "%s = %s" % (key, value))
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--install", required=True, help="the release folder (Aionios.exe, engine/, tools/python)")
    ap.add_argument("--data", help="the data folder (default <install>/recompdata)")
    ap.add_argument("--set", action="append", default=[])
    ap.add_argument("--expect", action="append", default=[])
    ap.add_argument("--reject", action="append", default=[])
    ap.add_argument("--seconds", type=int, default=40)
    ap.add_argument("--headless", action="store_true")
    ap.add_argument("--press", default="")
    ap.add_argument("--ini", action="append", default=[])
    ap.add_argument("--env", action="append", default=[])
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args(argv)

    inst = Path(a.install).resolve()
    data = Path(a.data).resolve() if a.data else inst / "recompdata"
    exe, py, engine = inst / "Aionios.exe", inst / "tools" / "python" / "python.exe", inst / "engine" / "xc3_setup.py"
    for p in (exe, py, engine, data / "nxrt.ini"):
        if not p.exists():
            print("error: %s is missing (a built install is needed)" % p)
            return 2

    backup = Path(tempfile.mkdtemp(prefix="settings-smoke-"))
    for f in FILES:
        if (data / f).exists():
            shutil.copy2(data / f, backup / f)
    try:
        if a.set:
            cmd = [str(exe), "--data", str(data)]
            for kv in a.set:
                cmd += ["--set", kv]
            r = subprocess.run(cmd, capture_output=True, text=True)
            print(r.stdout.strip())
            if r.returncode != 0:
                print("error: the launcher refused a setting")
                return 2
        for spec in a.ini:
            m = re.fullmatch(r"([^:]+):([^/]+)/([^=]+)=(.*)", spec)
            if not m or m.group(1) not in FILES:
                print("error: --ini wants FILE:section/key=value with FILE one of %s" % ", ".join(FILES))
                return 2
            ini_set(data / m.group(1), m.group(2), m.group(3), m.group(4))
            print("ini %s [%s] %s = %s" % m.groups())
        env = dict(os.environ, PYTHONUTF8="1")
        if a.press:
            env["XC2_PRESS"] = a.press
        for kv in a.env:
            k, _, v = kv.partition("=")
            env[k] = v
        cmd = [str(py), "-u", str(engine), "play", "--data", str(data), "--app", str(inst),
               "--seconds", str(a.seconds), "--no-shaders"]
        if a.headless:
            cmd.append("--headless")
        print("running the game for %d s ..." % a.seconds, flush=True)
        r = subprocess.run(cmd, cwd=str(inst), env=env, capture_output=True, text=True, errors="replace")
        m = re.search(r"\(log (.+?)\)", r.stdout)
        log = Path(m.group(1)) if m else None
        if not log or not log.is_file():
            print(r.stdout[-2000:])
            print("error: no play log")
            return 2
        text = log.read_text(encoding="utf-8", errors="replace")
        print("log: %s" % log)
        ok = True
        for rx in a.expect:
            hit = re.search(rx, text, re.M)
            print("%s  expect %r%s" % ("PASS" if hit else "FAIL", rx, ("  -> " + hit.group(0)[:160]) if hit else ""))
            ok &= bool(hit)
        for rx in ALWAYS_REJECT + a.reject:
            hit = re.search(rx, text, re.M)
            print("%s  reject %r%s" % ("FAIL" if hit else "PASS", rx, ("  -> " + hit.group(0)[:160]) if hit else ""))
            ok &= not hit
        print("RESULT: %s" % ("PASS" if ok else "FAIL"))
        return 0 if ok else 1
    finally:
        if not a.keep:
            for f in FILES:
                if (backup / f).exists():
                    shutil.copy2(backup / f, data / f)
                elif (data / f).exists():
                    (data / f).unlink()
        shutil.rmtree(backup, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
