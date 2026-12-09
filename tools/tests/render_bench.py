# SPDX-License-Identifier: GPL-3.0-or-later
"""Render-thread benchmark: stand at the place a save loads into and report what a frame costs the render thread.

It drives tools/tests/settings_smoke.py (so the settings go in through the launcher and are put back afterwards),
loads the newest save of the install with the usual A presses, waits until the field is up, and reads the runtime's
own ten-second summaries from the play log:

    hitch: per frame: replay 6.8, idle 1.5, present 0.0, ...

"replay" is the time the render thread spends turning the game's command lists into Vulkan calls, per frame.

    python tools/tests/render_bench.py --install <release folder> [--runs 3]

    --runs N           how many runs (default 1); each is a fresh start of the game
    --seconds N        length of a run (default 105)
    --after S          only summaries logged at or after this second count (default 70: the field is up by then)
    --resolution WxH   default 2560x1440
    --quality Q        render_quality, default balanced
    --fps-limit N      default 144
    --shots DIR        also write the pictures of --shot-frames into DIR/run<N> (absolute path is made for you)
    --shot-frames SPEC default 4200,4800,5400
    --press SPEC       default A@30,A@33,A@36,A@39,A@42 (title screen -> continue -> field)
    --env KEY=VALUE    extra environment for the run; repeatable
    --target MS        exit 1 unless every run's mean replay is at or under this

The place measured is wherever the install's newest save stands; the numbers in docs/BUILD.md ("Profile-guided build") are from the
Everblight Plain save of a bug report (xc3_setup.py load-report puts such a save into a data folder).
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINE = re.compile(r"^\[\s*([\d.]+) .*hitch: per frame: (.*) ms\s*$", re.M)
FIRST = re.compile(r"^\[\s*([\d.]+) .*nvn\.replay: first frame with 16\+ draws", re.M)
FRAMES = re.compile(r"^\[\s*([\d.]+) .*hitch: (\d+) frames in ([\d.]+) s: mean ([\d.]+) fps", re.M)


def one_run(a, n):
    cmd = [sys.executable, str(HERE / "settings_smoke.py"), "--install", a.install, "--headless",
           "--seconds", str(a.seconds), "--press", a.press,
           "--set", "resolution=%s" % a.resolution, "--set", "upscaler=dlss",
           "--set", "render_quality=%s" % a.quality, "--set", "fps_limit=%s" % a.fps_limit]
    if a.shots:
        d = Path(a.shots).resolve() / ("run%d" % n)
        d.mkdir(parents=True, exist_ok=True)
        cmd += ["--env", "NXRT_NVN_SHOT_FRAMES=%s" % a.shot_frames, "--env", "NXRT_NVN_SHOT_DIR=%s" % d]
    for kv in a.env:
        cmd += ["--env", kv]
    r = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    m = re.search(r"^log: (.+)$", r.stdout, re.M)
    if not m:
        print(r.stdout[-3000:])
        print(r.stderr[-2000:])
        return None
    smoke_ok = "RESULT: PASS" in r.stdout
    text = Path(m.group(1).strip()).read_text(encoding="utf-8", errors="replace")
    # The presses are timed from the start of the process: a start that was slow (a new pipeline cache being built, say)
    # misses them and the run then measures the title screen, which costs a quarter of the field.
    first = FIRST.search(text)
    press0 = min([float(x.split("@")[1]) for x in a.press.split(",") if "@" in x] or [0.0])
    if not first or (press0 and float(first.group(1)) > press0 - 5):
        print("run %d: the game drew its first frame at %s s, too late for the first press at %.0f s: not the field, run again"
              % (n, first.group(1) if first else "?", press0))
        return None
    fps = {t: float(f) for t, _, _, f in FRAMES.findall(text)}
    rows = []
    for t, body in LINE.findall(text):
        if float(t) < a.after:
            continue
        vals = dict((k.strip(), float(v)) for k, v in (p.rsplit(" ", 1) for p in body.split(", ")))
        rows.append((float(t), vals, body))
    print("run %d: log %s%s" % (n, m.group(1).strip(), "" if smoke_ok else "   (GUEST TRAP or HOST EXCEPTION in the log!)"))
    for t, vals, body in rows:
        near = min(fps, key=lambda k: abs(float(k) - t)) if fps else None
        print("  [%6.1f s] hitch: per frame: %s ms   (%s fps)" % (t, body, fps.get(near, "?")))
    if not rows:
        print("  no summary after %d s" % a.after)
        return None
    mean = sum(v["replay"] for _, v, _ in rows) / len(rows)
    worst = max(v["replay"] for _, v, _ in rows)
    print("  replay: mean %.2f ms, worst window %.1f ms over %d windows" % (mean, worst, len(rows)))
    return (mean, worst) if smoke_ok else None


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--install", required=True)
    ap.add_argument("--runs", type=int, default=1)
    ap.add_argument("--seconds", type=int, default=105)
    ap.add_argument("--after", type=float, default=70)
    ap.add_argument("--resolution", default="2560x1440")
    ap.add_argument("--quality", default="balanced")
    ap.add_argument("--fps-limit", default="144")
    ap.add_argument("--shots", default="")
    ap.add_argument("--shot-frames", default="4200,4800,5400")
    ap.add_argument("--press", default="A@30,A@33,A@36,A@39,A@42")
    ap.add_argument("--env", action="append", default=[])
    ap.add_argument("--target", type=float, default=0)
    a = ap.parse_args(argv)

    res = [one_run(a, n) for n in range(1, a.runs + 1)]
    if any(r is None for r in res):
        print("RESULT: a run failed")
        return 2
    print("replay per run (mean / worst window): %s" % ", ".join("%.2f / %.1f" % r for r in res))
    if a.target:
        ok = all(w <= a.target for _, w in res)
        print("RESULT: %s (target %.1f ms, every window of every run)" % ("PASS" if ok else "FAIL", a.target))
        return 0 if ok else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
