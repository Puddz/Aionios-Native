#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Setup engine of Aionios Native (Xenoblade Chronicles 3 - Nintendo Switch 2 Edition, static recompilation).

One program builds the game from the player's own .nup and runs it. RecompLauncher calls it through the launcher
(Aionios.exe --prepare / --play), the launcher's own window calls the same commands, and so does a developer:

    python xc3_setup.py prepare --game <file.nup> --data <folder>     build everything that is missing
    python xc3_setup.py play    --data <folder> [--headless] [--seconds N] [--vault]
    python xc3_setup.py shaders --data <folder>                       translate shaders the last run dumped
    python xc3_setup.py status  --data <folder>                       one JSON object: what is built
    python xc3_setup.py emit-env                                      KEY=VALUE lines the game needs

Output follows RecompLauncher's setup protocol (docs/DEVELOPERS.md, "prepare"): plain text lines, and
`progress <0..1> <text>` for the bar, `wrong-input <id> <reason>` for a copy that cannot be used, and the reason for a
failure printed last, before a non-zero exit. Nothing is written outside --data.

The folder --data holds everything the build makes:

    cache/game/exefs, cache/game/romfs, cache/game/dlc/<title id>/romfs     unpacked from the .nup; unpacked.json lists them
    cache/build/lift, cache/build/obj                                        lifted C++ and its objects
    cache/shaders/{index,blocks,stage,spirv,missing}                         the translated shader cache
    cache/shaders/programs/, programs.bin, prepare.state                     which shaders form a program; what was prepared
    bin/xc3_boot.exe + the runtime DLLs                                      the game
    save/  logs/  nxrt.ini  controls.ini  build.json
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

# The build recipe. Bump it whenever a release changes what prepare produces, so every install rebuilds once.
RECIPE = 3

# BEGIN GENERATED GRAPHICS PRESETS (tools/build/gen_graphics_presets.py)
GRAPHICS_PRESETS = {
    'setting': 'graphics_preset',
    'custom': 'custom',
    'choices': [
        {
            'id': 'custom',
            'label': 'Custom',
            'values': {}
        },
        {
            'id': 'low',
            'label': 'Low',
            'values': {
                'controls': {
                    'display/anisotropy': '2',
                    'latency/mode': 'auto'
                },
                'main': {
                    'am/operation_mode': 'docked',
                    'gfx/present_mode': 'mailbox',
                    'nvn/mirror_capture': 'auto',
                    'upscale/render_quality': 'performance',
                    'xc3/field_model_distance': '1',
                    'xc3/grass_dense_distance': '1',
                    'xc3/grass_distance': '1',
                    'xc3/pickup_distance': '1',
                    'xc3/scene_scaling': 'true',
                    'xc3/scenery_distance': '1',
                    'xc3/shadow_distance': '1',
                    'xc3/shadow_quality': '1'
                }
            }
        },
        {
            'id': 'medium',
            'label': 'Medium',
            'values': {
                'controls': {
                    'display/anisotropy': '8',
                    'latency/mode': 'auto'
                },
                'main': {
                    'am/operation_mode': 'docked',
                    'gfx/present_mode': 'mailbox',
                    'nvn/mirror_capture': 'auto',
                    'upscale/render_quality': 'quality',
                    'xc3/field_model_distance': '1',
                    'xc3/grass_dense_distance': '1',
                    'xc3/grass_distance': '1',
                    'xc3/pickup_distance': '1',
                    'xc3/scene_scaling': 'true',
                    'xc3/scenery_distance': '1',
                    'xc3/shadow_distance': '1',
                    'xc3/shadow_quality': '1'
                }
            }
        },
        {
            'id': 'high',
            'label': 'High',
            'values': {
                'controls': {
                    'display/anisotropy': '16',
                    'latency/mode': 'auto'
                },
                'main': {
                    'am/operation_mode': 'docked',
                    'gfx/present_mode': 'mailbox',
                    'nvn/mirror_capture': 'auto',
                    'upscale/render_quality': 'native',
                    'xc3/field_model_distance': '1',
                    'xc3/grass_dense_distance': '1',
                    'xc3/grass_distance': '1',
                    'xc3/pickup_distance': '1',
                    'xc3/scene_scaling': 'true',
                    'xc3/scenery_distance': '1',
                    'xc3/shadow_distance': '1',
                    'xc3/shadow_quality': '1'
                }
            }
        },
        {
            'id': 'ultra',
            'label': 'Ultra',
            'values': {
                'controls': {
                    'display/anisotropy': '16',
                    'latency/mode': 'auto'
                },
                'main': {
                    'am/operation_mode': 'docked',
                    'gfx/present_mode': 'mailbox',
                    'nvn/mirror_capture': 'auto',
                    'upscale/render_quality': 'native',
                    'xc3/field_model_distance': '2',
                    'xc3/grass_dense_distance': '2',
                    'xc3/grass_distance': '4',
                    'xc3/pickup_distance': '4',
                    'xc3/scene_scaling': 'false',
                    'xc3/scenery_distance': '2',
                    'xc3/shadow_distance': '2',
                    'xc3/shadow_quality': '4'
                }
            }
        },
        {
            'id': 'steam_deck',
            'label': 'Steam Deck',
            'values': {
                'controls': {
                    'display/anisotropy': '4',
                    'display/fps_limit': '30',
                    'latency/mode': 'auto'
                },
                'main': {
                    'am/operation_mode': 'handheld',
                    'am/resolution': '1280x720',
                    'gfx/present_mode': 'mailbox',
                    'nvn/mirror_capture': 'auto',
                    'upscale/render_quality': 'console',
                    'xc3/aspect': '16:10',
                    'xc3/field_model_distance': '1',
                    'xc3/grass_dense_distance': '1',
                    'xc3/grass_distance': '1',
                    'xc3/hud': 'fit',
                    'xc3/pickup_distance': '1',
                    'xc3/scene_scaling': 'true',
                    'xc3/scenery_distance': '1',
                    'xc3/shadow_distance': '1',
                    'xc3/shadow_quality': '1'
                }
            }
        },
        {
            'id': 'steam_machine',
            'label': 'Steam Machine',
            'values': {
                'controls': {
                    'display/anisotropy': '16',
                    'display/fps_limit': '60',
                    'latency/mode': 'auto'
                },
                'main': {
                    'am/operation_mode': 'docked',
                    'dlss/upscaler': 'fsr',
                    'gfx/present_mode': 'mailbox',
                    'nvn/mirror_capture': 'auto',
                    'upscale/render_quality': 'quality',
                    'xc3/field_model_distance': '1',
                    'xc3/grass_dense_distance': '1',
                    'xc3/grass_distance': '1',
                    'xc3/pickup_distance': '1',
                    'xc3/scene_scaling': 'true',
                    'xc3/scenery_distance': '1',
                    'xc3/shadow_distance': '1',
                    'xc3/shadow_quality': '1'
                }
            }
        }
    ]
}
# END GENERATED GRAPHICS PRESETS (tools/build/gen_graphics_presets.py)

PROGRAM_ID = "040074F013262001"        # Program 1 of the NS2 Edition: exefs + an almost empty romfs
APP_ID = 0x010074F013262000            # the application id add-on ids are counted from
SUPPORTED = {"d93b70bcb9347c11c815f29b6f18bda0c4acbef1": "3.0.0"}
MODULES = ["main", "sdk", "subsdk0", "subsdk1", "subsdk2", "subsdk3", "rtld"]
BASES = {"main": "0x7100000000", "sdk": "0x7500000000", "subsdk0": "0x7600000000", "subsdk1": "0x7640000000",
         "subsdk2": "0x7680000000", "subsdk3": "0x76C0000000", "rtld": "0x7700000000"}
SHADER_ARCHIVES = ["bf3.ard", "dlc01/bf3_dlc01.ard", "dlc02/bf3_dlc02.ard", "dlc03/bf3_dlc03.ard",
                   "dlc04/bf3_dlc04.ard"]
DATA_ADDON = "010074F013263009"        # bf3.ard, movie/, sound/ - the add-on the game reads its data from

# The compiler that builds the game on the player's PC. It is not shipped: prepare downloads this exact archive once
# (ensure_zig) and refuses anything with another hash. The same values are in tools/setup/deps.lock.json.
# Linux (ADR 0002): the target is the official x86_64-linux build; the lifted code links an ELF xc3_boot against
# libxc3_rt.so instead of xc3_boot.exe against xc3_rt.lib.
IS_WIN = os.name == "nt"
ZIG_VERSION = "0.17.1"
if IS_WIN:
    ZIG_URL = "https://ziglang.org/download/0.17.1/zig-x86_64-windows-0.17.1.zip"
    ZIG_SHA256 = "b03f477a1943673e02aca0f570e8030dffd536ce1f45cbc4d3326ec31159562e"
    ZIG_SIZE = 100343666
    ZIG_BIN = "zig.exe"
    RUNTIME_LINK = "xc3_rt.lib"
    RUNTIME_SO = "xc3_rt.dll"
    EXE_NAME = "xc3_boot.exe"
    HARNESS_BIN = "spirv_harness.exe"
    SPIRV_VAL_BIN = "spirv-val.exe"
    PYTHON_BIN = ("python.exe",)
else:
    ZIG_URL = "https://ziglang.org/download/0.17.1/zig-x86_64-linux-0.17.1.tar.xz"
    ZIG_SHA256 = "3581863e3cbcfd0fce0efc682ce7e9e93da96668a977791d356a26d2a7e9b17a"
    ZIG_SIZE = 57411036
    ZIG_BIN = "zig"
    RUNTIME_LINK = "libxc3_rt.so"
    RUNTIME_SO = "libxc3_rt.so"
    EXE_NAME = "xc3_boot"
    HARNESS_BIN = "spirv_harness"
    SPIRV_VAL_BIN = "spirv-val"
    PYTHON_BIN = ("bin", "python3")
ZIG_CPU = {"fma": "x86_64+cx16+fma", "compat": "x86_64+cx16+sse4_2+popcnt"}
ZIG_FLAGS = ["-std=c++20", "-O1", "-w", "-fno-exceptions", "-fno-rtti", "-fno-strict-aliasing", "-ffp-contract=off",
             "-fno-math-errno", "-fno-threadsafe-statics", "-fomit-frame-pointer", "-g0", "-DNX_INLINE_INDIRECT"]

# What the retail 3.0.0 build needs from the runtime. One list: play writes it into the game's environment, and the
# developer's tools/run/play.ps1 reads it with `emit-env`, so a dev run and a player's run cannot drift apart.
GAME_ENV = {
    "XC2_301_BOOTPARAM": "1",          # sdk-level fixes shared with XC2 NS2 3.0.1 (the sdk module is byte-identical)
    "XC2_301_VAMM": "1",
    "XC2_301_OPUS": "1",
    "XC2_301_AUDIO": "1",
    "NXRT_PROCESS_SYSTEM_RESOURCE_SIZE": "0x6000000",
    "NXRT_TITLE_DISPLAY_VERSION": "3.0.0",
    "NXRT_IPC_STUB_RESULT": "0",
    "NXRT_MEMORY_LIMIT_GB": "24",
    "NXRT_NVN_QUAD_SPLIT": "16",
    "NXRT_NVN_EARLYZ_FS": "auto",
    "NXRT_NVN_EARLYZ_MASK": "1",
    "NXRT_NVN_FRONT_FACE_MODE": "2",
    # XC3 ships no American English: it falls back to British English.
    "NXRT_TITLE_SUPPORTED_LANGUAGES": "Japanese,BritishEnglish,French,German,Italian,Spanish,Korean,"
                                       "SimplifiedChinese,TraditionalChinese",
}

EXIT_OK, EXIT_FAIL, EXIT_INPUT, EXIT_MISSING = 0, 1, 2, 4
RESTART_CODE = 82           # the game ended because the player chose Restart in the F1 menu: start it again


# ---- output -----------------------------------------------------------------------------------------------------

class Reporter:
    """Progress lines for RecompLauncher and the launcher window, a log file for everyone else.

    The whole prepare run is one bar: each stage owns a slice of it (STAGES) and reports 0..1 inside that slice."""

    STAGES = [("check", 0.01), ("tools", 0.03), ("extract", 0.24), ("lift", 0.10), ("compile", 0.34), ("link", 0.03),
              ("shaders", 0.20), ("config", 0.01), ("pipelines", 0.04)]

    def __init__(self, log_path=None):
        self.log_file = None
        if log_path:
            log_path.parent.mkdir(parents=True, exist_ok=True)
            self.log_file = open(log_path, "a", encoding="utf-8")
        self.stage = None
        self.last = 0.0
        self.last_t = 0.0

    def _emit(self, line):
        print(line, flush=True)
        if self.log_file:
            self.log_file.write("[%s] %s\n" % (time.strftime("%H:%M:%S"), line))
            self.log_file.flush()

    def log(self, text):
        self._emit(text)

    def begin(self, stage):
        self.stage = stage
        self.progress(0.0, {"check": "Checking your copy", "tools": "Checking the build tools",
                            "extract": "Unpacking the game",
                            "lift": "Translating the game code", "compile": "Compiling the game",
                            "link": "Linking the game", "shaders": "Translating shaders",
                            "config": "Writing settings",
                            "pipelines": "Preparing shaders for your graphics card"}[stage], force=True)

    def done(self, text):
        """The whole job's progress line at 1, whatever stage is current (RecompLauncher: 'progress 1 Already built')."""
        self.last, self.last_t = 1.0, time.time()
        self._emit("progress 1.0000 %s" % text)

    def progress(self, frac, text, force=False):
        start = 0.0
        width = 0.0
        for name, w in self.STAGES:
            if name == self.stage:
                width = w
                break
            start += w
        total = min(1.0, start + width * max(0.0, min(1.0, frac)))
        now = time.time()
        if force or total - self.last >= 0.002 or now - self.last_t >= 2.0:
            self.last, self.last_t = total, now
            self._emit("progress %.4f %s" % (total, text))

    def raw_progress(self, frac, text):
        """A progress line for a job outside prepare's stages (the DLSS or FSR download): frac is the whole job's."""
        now = time.time()
        if frac >= 1.0 or frac - self.last >= 0.01 or now - self.last_t >= 1.0:
            self.last, self.last_t = frac, now
            self._emit("progress %.4f %s" % (max(0.0, min(1.0, frac)), text))

    def wrong_input(self, input_id, reason):
        self._emit("wrong-input %s %s" % (input_id, reason))

    def fail(self, reason, code=EXIT_FAIL):
        self._emit("error: " + reason)
        return code


# ---- layout -----------------------------------------------------------------------------------------------------

class Layout:
    """Where the shipped tools are (app) and where everything built goes (data).

    The app folder is the unpacked release: Aionios.exe, engine/, runtime/, tools/. A developer checkout passes the
    tools one by one (--python, --zig, ...) instead."""

    def __init__(self, a):
        here = Path(__file__).resolve().parent
        self.app = Path(a.app).resolve() if getattr(a, "app", None) else here.parent
        self.data = Path(a.data).resolve()
        app = self.app
        self.python = Path(getattr(a, "python", None) or app / "tools" / "python" / Path(*PYTHON_BIN))
        # Zig is not in the release: prepare downloads it once into the data folder (ensure_zig). A copy inside the
        # release folder, or one named with --zig, is used as it is.
        bundled_zig = app / "tools" / "zig" / ZIG_BIN
        self.zig_dir = Path(a.data).resolve() / "cache" / "tools" / ("zig-" + ZIG_VERSION)
        self.zig = Path(getattr(a, "zig", None) or (bundled_zig if bundled_zig.is_file() else self.zig_dir / ZIG_BIN))
        self.harness = Path(getattr(a, "harness", None) or app / "tools" / "spirv_harness" / HARNESS_BIN)
        self.spirv_val = Path(getattr(a, "spirv_val", None) or app / "tools" / "spirv-val" / SPIRV_VAL_BIN)
        self.runtime = Path(getattr(a, "runtime", None) or app / "runtime")
        self.engine = here
        self.sites = Path(getattr(a, "sites", None) or here / "sites")
        self.stub_dir = Path(getattr(a, "stub", None) or here / "src")
        self.include = Path(getattr(a, "include", None) or here / "include")
        self.shader_tools = Path(getattr(a, "shader_tools", None) or here / "shader")
        self.nxrecomp = getattr(a, "nxrecomp", None)
        d = self.data
        self.game = d / "cache" / "game"
        self.exefs = self.game / "exefs"
        self.romfs = self.game / "romfs"
        self.dlc = self.game / "dlc"
        self.build = d / "cache" / "build"
        self.lift = self.build / "lift"
        self.exefs_patched = self.build / "exefs-patched"  # a copy of exefs with the mods' code patches (stage_patch)
        self.mods = d / "mods"
        self.mods_converted = d / "cache" / "mods"         # Switch 1 models of the mods, made usable (convert_mods)
        self.obj = self.build / "obj"
        self.shaders = d / "cache" / "shaders"
        self.spirv = self.shaders / "spirv"
        self.missing = self.shaders / "missing"
        self.programs = self.shaders / "programs"         # one program list per archive
        self.programs_file = self.shaders / "programs.bin"   # all of them: what the runtime's shader preparation reads
        self.bin = d / "bin"
        self.exe = self.bin / EXE_NAME
        self.save = d / "save"
        self.logs = d / "logs"
        self.ini = d / "nxrt.ini"
        self.state_file = d / "build.json"
        self.done_marker = d / "prepare.done"

    def code_exefs(self):
        """The folder the game's code is read from: the patched copy while a mod's code patch is in the build."""
        return self.exefs_patched if (self.exefs_patched / "main").is_file() else self.exefs

    def rtlib(self):
        return self.runtime / RUNTIME_LINK

    def load_state(self):
        try:
            return json.loads(self.state_file.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}

    def save_state(self, state):
        self.data.mkdir(parents=True, exist_ok=True)
        tmp = self.state_file.with_suffix(".tmp")
        tmp.write_text(json.dumps(state, indent=2, sort_keys=True), encoding="utf-8")
        replace_file(tmp, self.state_file)


def when_free(do, seconds=30.0):
    """Runs do() again for a while when Windows refuses it: a virus scanner or a sync program that is reading a file
    keeps it from being replaced, and lets go within seconds."""
    end = time.monotonic() + seconds
    while True:
        try:
            return do()
        except PermissionError:
            if time.monotonic() >= end:
                raise
            time.sleep(0.25)


def replace_file(src, dst):
    when_free(lambda: os.replace(src, dst))


def file_sig(p):
    try:
        st = Path(p).stat()
        return "%d:%d" % (st.st_size, int(st.st_mtime))
    except OSError:
        return None


def file_size(p):
    """A file's size, or None when it is not there."""
    try:
        return Path(p).stat().st_size
    except OSError:
        return None


def tree_hash(paths):
    """A short hash over files' names, sizes and times: enough to notice a release that changed them."""
    h = hashlib.sha1()
    for p in sorted(str(x) for x in paths):
        h.update(p.encode("utf-8"))
        h.update((file_sig(p) or "-").encode("ascii"))
    return h.hexdigest()[:16]


# ---- the .nup ---------------------------------------------------------------------------------------------------

class Nup:
    """Reader for a .nup (Switch 2 package, github.com/a55uka/nup): superblock, TOC, absolute file extents.

    Same layout as tools/analysis/nup_extract.py, kept here so the engine is one file the package can run."""

    def __init__(self, path):
        self.path = Path(path)
        self.f = open(self.path, "rb")
        sb = self.f.read(0x80)
        if sb[:4] != b"NUP\x01":
            raise ValueError("this is not a .nup file")
        toc_off, toc_size = struct.unpack_from("<QQ", sb, 0x08)
        self.f.seek(toc_off)
        t = self.f.read(toc_size)
        if t[:4] != b"TOC\x01":
            raise ValueError("the .nup has no table of contents (truncated?)")
        self.t = t
        self.pkgs = struct.unpack_from("<I", t, 4)[0]
        self.dirs, self.files = struct.unpack_from("<QQ", t, 8)
        self.pool_at = struct.unpack_from("<Q", t, 0x18)[0]
        self.dir_at = 0x30 + 0x40 * self.pkgs
        self.file_at = self.dir_at + 0x18 * self.dirs
        self.child_at = self.file_at + 0x50 * self.files

    def close(self):
        self.f.close()

    def _name(self, rec):
        off, ln = struct.unpack_from("<II", self.t, rec)
        return self.t[self.pool_at + off:self.pool_at + off + ln].decode("utf-8", "replace")

    def _kids(self, d):
        first, cnt = struct.unpack_from("<II", self.t, self.dir_at + 0x18 * d + 8)
        return [struct.unpack_from("<I", self.t, self.child_at + 4 * s)[0] for s in range(first, first + cnt)]

    def package(self, i):
        r = 0x30 + 0x40 * i
        lo, hi, root, _ctl, rom, ver = struct.unpack_from("<IIIIII", self.t, r)
        return {"index": i, "title": "%016X" % ((hi << 32) | lo), "root": root, "romfs": rom, "version": ver,
                "kind": self.t[r + 0x18]}

    def _subdir(self, root, want):
        if root == 0xFFFFFFFF:
            return None
        for k in self._kids(root):
            if k < self.dirs and self._name(self.dir_at + 0x18 * k) == want:
                return k
        return None

    def _find(self, d, want, depth=4):
        """Breadth-first: the first directory named `want` below d. XC3's program keeps its parts under
        program/1/{exefs,romfs}, an add-on directly under its root."""
        level = [d]
        for _ in range(depth):
            nxt = []
            for x in level:
                for k in self._kids(x):
                    if k < self.dirs:
                        if self._name(self.dir_at + 0x18 * k) == want:
                            return k
                        nxt.append(k)
            level = nxt
        return None

    def part(self, pkg, part):
        """The directory index of a package's exefs or romfs, or None."""
        if pkg["root"] == 0xFFFFFFFF:
            return None
        if part == "romfs" and pkg["romfs"] != 0xFFFFFFFF:
            return pkg["romfs"]
        return self._find(pkg["root"], part)

    def walk(self, d, prefix=""):
        out = []
        for k in self._kids(d):
            if k < self.dirs:
                out += self.walk(k, prefix + self._name(self.dir_at + 0x18 * k) + "/")
            else:
                fr = self.file_at + 0x50 * (k - self.dirs)
                size, off, stored = struct.unpack_from("<QQQ", self.t, fr + 8)
                out.append({"path": prefix + self._name(fr), "size": size, "off": off, "stored": stored,
                            "codec": self.t[fr + 0x40], "sha256": self.t[fr + 0x20:fr + 0x40]})
        return out

    def read_file(self, entry, limit=None):
        """A small file's content (the NSO header check reads main this way)."""
        self.f.seek(entry["off"])
        raw = self.f.read(entry["stored"])
        if entry["codec"] == 1:
            import zstandard
            return zstandard.ZstdDecompressor().decompress(raw, max_output_size=entry["size"] or (1 << 31))
        return raw

    def extract(self, entry, dst, on_bytes=None):
        """Stream one file out, checking its SHA-256. Written beside dst first, so a stopped run never leaves a
        full-sized but broken file behind (the resume check is the size)."""
        tmp = dst.with_name(dst.name + ".part")
        dst.parent.mkdir(parents=True, exist_ok=True)
        h = hashlib.sha256()
        self.f.seek(entry["off"])
        with open(tmp, "wb") as g:
            if entry["codec"] == 1:
                import zstandard
                reader = zstandard.ZstdDecompressor().stream_reader(_Limited(self.f, entry["stored"]))
                while True:
                    b = reader.read(8 << 20)
                    if not b:
                        break
                    h.update(b)
                    g.write(b)
                    if on_bytes:
                        on_bytes(len(b))
            elif entry["codec"] == 0:
                left = entry["size"]
                while left:
                    b = self.f.read(min(8 << 20, left))
                    if not b:
                        raise IOError("the .nup ends early (truncated download?)")
                    h.update(b)
                    g.write(b)
                    left -= len(b)
                    if on_bytes:
                        on_bytes(len(b))
            else:
                raise IOError("unknown codec %d in the .nup" % entry["codec"])
        if tmp.stat().st_size != entry["size"] or h.digest() != entry["sha256"]:
            tmp.unlink()
            raise IOError("%s does not match its checksum: the .nup is damaged" % entry["path"])
        replace_file(tmp, dst)


class _Limited:
    """A file object that ends after n bytes, for the zstd stream reader."""

    def __init__(self, f, n):
        self.f, self.left = f, n

    def read(self, n=-1):
        if self.left <= 0:
            return b""
        n = self.left if n is None or n < 0 else min(n, self.left)
        b = self.f.read(n)
        self.left -= len(b)
        return b


def nso_build_id(data):
    """The 0x20-byte module id of an NSO, as hex without the zero padding."""
    if data[:4] != b"NSO0":
        return None
    return data[0x40:0x60].hex().rstrip("0").ljust(40, "0")[:40]


def inspect_nup(path):
    """(nup, program package, add-on packages, build id) or raises ValueError with a reason for the player."""
    nup = Nup(path)
    program = None
    addons = []
    for i in range(nup.pkgs):
        p = nup.package(i)
        if p["title"] == PROGRAM_ID:
            program = p
        elif p["kind"] == 2:
            addons.append(p)
    if program is None:
        raise ValueError("this .nup is not Xenoblade Chronicles 3 - Nintendo Switch 2 Edition (no program %s)"
                         % PROGRAM_ID)
    d = nup.part(program, "exefs")
    files = {e["path"]: e for e in nup.walk(d)} if d is not None else {}
    if "main" not in files:
        raise ValueError("the .nup's program has no exefs/main")
    bid = nso_build_id(nup.read_file(files["main"]))
    if bid not in SUPPORTED:
        raise ValueError("this .nup holds an unsupported version of the game (main build %s); supported: %s"
                         % ((bid or "?")[:16], ", ".join(SUPPORTED.values())))
    if not any(a["title"] == DATA_ADDON for a in addons):
        raise ValueError("the .nup does not carry add-on %s (bf3.ard, movies, sound)" % DATA_ADDON)
    return nup, program, addons, bid


# ---- stages -----------------------------------------------------------------------------------------------------

def py_env(L):
    """The environment the bundled Python runs in; a developer's --nxrecomp checkout goes on PYTHONPATH."""
    env = dict(os.environ)
    if L.nxrecomp:
        env["PYTHONPATH"] = str(Path(L.nxrecomp).resolve())
    env["PYTHONUTF8"] = "1"
    return env


def run(cmd, r, cwd=None, on_line=None, env=None):
    """Run a tool, logging what it prints. Returns the exit code."""
    if compiler := proton_zig(cmd[0]):
        p = host_zig(compiler, cmd)
        if p.stderr:
            r.log(p.stderr)
        return p.returncode
    p = subprocess.Popen([str(c) for c in cmd], cwd=str(cwd) if cwd else None, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace", env=env,
                         creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    tail = []
    for line in p.stdout:
        line = line.rstrip()
        if not line:
            continue
        tail = (tail + [line])[-20:]
        if on_line and on_line(line):
            continue
        if r.log_file:
            r.log_file.write("    " + line + "\n")
    rc = p.wait()
    if rc != 0:
        for line in tail[-8:]:
            r.log("    " + line)
    return rc


UNPACKED = "unpacked.json"         # in cache/game: every file the setup unpacked there, with its size


def note_unpacked(L, files):
    tmp = L.game / (UNPACKED + ".tmp")
    tmp.write_text(json.dumps({"files": files}, indent=1, sort_keys=True), encoding="utf-8")
    replace_file(tmp, L.game / UNPACKED)


def kept_game(L, state):
    """The build id of the game an earlier setup unpacked into the data folder. With all of it there no stage needs the
    .nup. Raises ValueError with what is wrong; files are compared by size, as in stage_extract."""
    main = L.exefs / "main"
    if not main.is_file():
        raise ValueError("no .nup given")
    with open(main, "rb") as f:
        bid = nso_build_id(f.read(0x60))
    if bid not in SUPPORTED:
        raise ValueError("the game files unpacked earlier are not of a supported version: the .nup is needed again")
    try:
        files = json.loads((L.game / UNPACKED).read_text(encoding="utf-8"))["files"]
        gone = [n for n, size in files.items() if file_size(L.game / n) != size]
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        # Unpacked by a release before v0.1.97, which kept no list. `lift` in the build's state says that the unpacking
        # once came to its end: the translation starts after it.
        base = L.dlc / DATA_ADDON / "romfs"
        gone = [n for n in ("bf3.ard", "bf3.arh") if not file_size(base / n)]
        gone += [m for m in MODULES if not file_size(L.exefs / m)]
        gone += [p.name for p in L.game.rglob("*.part")]
        if not state.get("lift"):
            raise ValueError("the game was never unpacked to the end: the .nup is needed again")
        if not gone:
            note_unpacked(L, {p.relative_to(L.game).as_posix(): p.stat().st_size for p in L.game.rglob("*") if p.is_file()})
    if gone:
        raise ValueError("the .nup is needed again: %d of the game files unpacked earlier are missing or cut short (%s)"
                         % (len(gone), ", ".join(gone[:3]) + (", ..." if len(gone) > 3 else "")))
    return bid


def stage_extract(L, r, nup, program, addons):
    jobs = []      # (entry, destination)
    d = nup.part(program, "exefs")
    for e in nup.walk(d):
        jobs.append((e, L.exefs / e["path"]))
    d = nup.part(program, "romfs")
    if d is not None:
        for e in nup.walk(d):
            jobs.append((e, L.romfs / e["path"]))
    L.romfs.mkdir(parents=True, exist_ok=True)
    for a in addons:
        d = nup.part(a, "romfs")
        if d is None:
            continue
        for e in nup.walk(d):
            jobs.append((e, L.dlc / a["title"] / "romfs" / e["path"]))
    total = sum(e["size"] for e, _ in jobs) or 1
    todo = [(e, dst) for e, dst in jobs if not (dst.is_file() and dst.stat().st_size == e["size"])]
    done = [total - sum(e["size"] for e, _ in todo)]
    r.log("unpack: %d of %d file(s) to write, %.1f GB in all" % (len(todo), len(jobs), total / 1e9))
    free = shutil.disk_usage(str(L.data)).free
    need = sum(e["size"] for e, _ in todo)
    if need > free:
        raise IOError("not enough disk space: unpacking needs %.1f GB more, the drive has %.1f GB free"
                      % (need / 1e9, free / 1e9))

    def tick(n):
        done[0] += n
        r.progress(done[0] / total, "Unpacking the game (%.1f of %.1f GB)" % (done[0] / 1e9, total / 1e9))

    if todo:
        (L.game / UNPACKED).unlink(missing_ok=True)
    # One file at a time on purpose: with 4 or 8 writers the same 32 GB took longer (the drive is the limit).
    for e, dst in todo:
        nup.extract(e, dst, tick)
    note_unpacked(L, {dst.relative_to(L.game).as_posix(): e["size"] for e, dst in jobs})


def content_hash(paths, root=None):
    """A short hash over files' names and bytes. Unlike tree_hash it does not change when a release is unpacked again
    over the old one, only when a file's content does."""
    h = hashlib.sha1()
    for p in sorted(Path(x) for x in paths):
        try:
            data = p.read_bytes()
        except OSError:
            data = b"-"
        h.update((p.relative_to(root).as_posix() if root else p.name).encode("utf-8"))
        h.update(b"\0%d\0" % len(data))
        h.update(data)
    return h.hexdigest()[:16]


_nxrecomp_sig_cache = {}


def nxrecomp_signature(L):
    """The lifter's own sources (the hook site lists count per module, in stage_lift)."""
    key = (str(L.python), str(L.nxrecomp) if L.nxrecomp else "")
    if key in _nxrecomp_sig_cache:
        return _nxrecomp_sig_cache[key]
    try:
        probe = subprocess.run([str(L.python), "-c", "import nxrecomp, os; print(os.path.dirname(nxrecomp.__file__))"],
                               capture_output=True, text=True, env=py_env(L))
    except OSError:
        probe = None
    files = []
    if probe is not None and probe.returncode == 0:
        root = Path(probe.stdout.strip())
        files += list(root.rglob("*.py"))
        files += list((root.parent / "games" / "xc3ns2").glob("*.py"))
    sig = content_hash(files)
    _nxrecomp_sig_cache[key] = sig
    return sig


OBJ_MANIFEST = "sources.json"      # in cache/build/obj: which source bytes each object was compiled from

# XC3 3.0.0, 0xc000-byte lift units. Keep header changes local to each object.
UNIT_FLAGS = {
    "main/c_016c": ["-O3", "-include", "xc3_query.h"],
    "main/c_014d": ["-include", "xc3_vector.h"],
    "main/c_0150": ["-include", "xc3_occlusion.h"],
    "main/c_0158": ["-include", "xc3_grass_cells.h"],
    "main/c_0168": ["-O3"],  # recursive visibility traversal
}
# Calls in the 3.0.0 lift replaced by the header's version, which gets the lifted function as its fallback:
# (the guest return address before the call, the function, the replacement).
UNIT_CALLS = {
    "main/c_0158": [
        ("710102a654", "f_7101492ae0", "xc3_grass_trig<false>"),
        ("710102a664", "f_7101492af0", "xc3_grass_trig<true>"),
        ("710102a8a4", "f_7101492ae0", "xc3_grass_trig<false>"),
        ("710102a8b4", "f_7101492af0", "xc3_grass_trig<true>"),
        ("710102aa80", "f_7101492ae0", "xc3_grass_trig<false>"),
        ("710102aa90", "f_7101492af0", "xc3_grass_trig<true>"),
    ],
    "main/c_014d": [("7100fa03b8", "f_7100f9fff0", "xc3_planes"), ("7100fa05b8", "f_7100f9fff0", "xc3_planes")],
    "main/c_0150": [("7100fc6ab0", "f_7100fc6c20", "xc3_occluders"), ("7100fc7790", "f_7100fc77a0", "xc3_sightline")],
}


def buffer_write_hints(data):
    """XC3 3.0.0. These writers fill a contiguous range at x0. Only the last takes a signed word count in w2."""
    writers = (("7100fb6390", 68), ("7100fb6410", 48), ("7100fb6480", 64),
               ("7100fb6510", 48), ("7100fb6580", 64), ("7100fb67a0", None))
    entries = [(f"void f_{address}(Ctx *__restrict c) {{".encode(), size) for address, size in writers]
    if any(data.count(entry) != 1 for entry, _ in entries):
        return data
    for entry, size in entries:
        hint = (f"xc3_buffer_write_hint(c->x[0], {size});" if size else
                "xc3_buffer_word_hint(c->x[0], static_cast<int32_t>(c->x[2]));")
        data = data.replace(entry, entry + b"\n  " + hint.encode())
    return data


# Private edits that keep the lifted calls and stores intact.
UNIT_HINTS = {}
if sys.platform == "linux":
    UNIT_FLAGS["main/c_014f"] = ["-include", "xc3_buffer_write.h"]
    UNIT_HINTS["main/c_014f"] = buffer_write_hints


def unit_flags(L, source):
    flags = UNIT_FLAGS.get(f"{source.parent.name}/{source.stem}")
    if flags and "-include" in flags:
        return flags[:-1] + [str(L.stub_dir / flags[-1])]
    return flags or []


def unit_code(rel, data):
    """Specialise selected calls and add hints to hot loops and buffer writes in the 3.0.0 lift.

    Both build paths compile a private copy beside the object. Leave other
    callers and the original lift intact. An unfamiliar lift runs unchanged.
    """
    if rel in UNIT_HINTS:
        return UNIT_HINTS[rel](data)
    if rel == "main/c_0158":
        # Insert hints at the function entry and the top of its cell loop.
        # Keep the original instructions and labels, including all branches.
        entry = b"void f_7101025820(Ctx *__restrict c) {"
        loop = b"L_71010258ec:"
        if data.count(entry) != 1 or data.count(loop) != 1:
            return data
        start = data.index(entry) + len(entry)
        if not start < data.index(loop) < data.find(b"\n}", start):
            return data
        data = data.replace(entry, entry + b"\n  Xc3GrassPrefetch grass;")
        data = data.replace(loop, loop + b" grass.visit(c->x[22]);")
    calls = [(b"0x%s" % lr.encode() + b"ULL; %s(c);" % fn.encode(), fn.encode(), to.encode())
             for lr, fn, to in UNIT_CALLS.get(rel, [])]
    if all(data.count(call) == 1 for call, _, _ in calls):
        for call, fn, to in calls:
            data = data.replace(call, call.replace(fn + b"(c)", to + b"(c, " + fn + b")"))
    return data


def unit_source(rel, source, output):
    """The file to compile for a unit: the lifted source, or a specialised copy at `output`."""
    if rel not in UNIT_CALLS and rel not in UNIT_HINTS:
        return source
    output.write_bytes(unit_code(rel, source.read_bytes()))
    return output


def source_hashes(L):
    """{'main/c_0001': hash} for every translated source. A module's funcs.h is all declarations; what else it holds
    (a macro) goes into each of the module's hashes."""
    out = {}
    for d in sorted(x for x in L.lift.iterdir() if x.is_dir()) if L.lift.is_dir() else []:
        extra = b""
        fh = d / "funcs.h"
        if fh.is_file():
            extra = b"\n".join(l for l in fh.read_bytes().splitlines() if not (l.startswith(b"void f_") and l.endswith(b");")))
        for s in sorted(d.glob("*.cpp")):
            h = hashlib.blake2b(digest_size=12)
            h.update(extra)
            rel = "%s/%s" % (d.name, s.stem)
            data = s.read_bytes()
            h.update(unit_code(rel, data))
            if rel in UNIT_FLAGS:
                flags = UNIT_FLAGS[rel]
                h.update("\0".join(flags).encode())
                if "-include" in flags:
                    h.update((L.stub_dir / flags[-1]).read_bytes())
            out[rel] = h.hexdigest()
    return out


def zig_sig(L):
    """What identifies the compiler in the build keys. The downloaded copy is named by its version, so fetching it
    again does not look like another compiler; any other copy by its file."""
    return "zig-" + ZIG_VERSION if L.zig == L.zig_dir / ZIG_BIN else file_sig(L.zig)


def compile_key(L, cpu):
    # Proton runs Windows Python. Native Linux can use the same data folder, Zig version and source hashes.
    return {"platform": sys.platform, "cpu": cpu, "zig": zig_sig(L),
            "flags": hashlib.sha1(" ".join(ZIG_FLAGS).encode()).hexdigest()[:16],
            "include": content_hash(L.include.rglob("*.h"), L.include)}


def legacy_object_matches(path):
    """Only for caches without a platform stamp. Both compilers name their objects .o."""
    try:
        with path.open("rb") as f:
            header = f.read(20)
    except OSError:
        return False
    if sys.platform == "win32":
        return len(header) == 20 and header[:2] == b"\x64\x86"  # AMD64 COFF
    return (sys.platform == "linux" and header[:6] == b"\x7fELF\x02\x01"
            and header[16:20] == b"\x01\x00\x3e\x00")  # little-endian ELF64, relocatable, x86-64


def seed_obj_manifest(L, r, state):
    """A build made before objects were tracked by content: its objects are current when the old stamps say so. Write
    down what they were compiled from, so the next change recompiles only what it touched."""
    man = L.obj / OBJ_MANIFEST
    cpu = state.get("cpu")
    if man.is_file() or not cpu or not L.obj.is_dir():
        return
    if state.get("compile") != {"cpu": cpu, "zig": zig_sig(L), "lift": state.get("lift")}:
        return
    for s in L.lift.glob("*/*.cpp"):
        o = L.obj / s.parent.name / (s.stem + ".o")
        if not (o.is_file() and o.stat().st_mtime >= s.stat().st_mtime and legacy_object_matches(o)):
            return
    files = source_hashes(L)
    for unit in UNIT_FLAGS:  # legacy objects predate these headers
        files.pop(unit, None)
    man.write_text(json.dumps({"key": compile_key(L, cpu), "files": files}), encoding="utf-8")
    r.log("compile: the objects of the earlier build are kept (%s written)" % OBJ_MANIFEST)


def exefs_patch_tool(L):
    """tools/mods/exefs_patch.py: beside this file in a release (engine/), in tools/mods of a checkout."""
    import importlib.util
    here = Path(__file__).resolve().parent
    for p in (here / "exefs_patch.py", here.parent / "mods" / "exefs_patch.py"):
        if p.is_file():
            spec = importlib.util.spec_from_file_location("exefs_patch", p)
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
            return mod
    return None


def patch_plan(L):
    """What the mods folder asks to change in the game's code, without writing anything: {"modules": {name: hash},
    "applied": [...]}. Empty hashes everywhere when no enabled mod carries a code patch (.ips, .pchtxt) or a code
    cheat. A broken patch file raises ValueError."""
    tool = exefs_patch_tool(L)
    if tool is None or not L.mods.is_dir() or not (L.exefs / "main").is_file():
        return {"modules": {}, "applied": [], "unmatched": []}
    _, plan = tool.plan_exefs_patches(L.exefs, L.mods, ini_path=L.ini if L.ini.is_file() else None, app_id=PROGRAM_ID)
    return {"modules": {m: h for m, h in plan["modules"].items() if h}, "applied": plan["applied"],
            "unmatched": plan["unmatched"]}


def patches_changed(L, state):
    """True when the code patches of the mods folder are not the ones this build was made with."""
    try:
        return patch_plan(L)["modules"] != ((state.get("patches") or {}).get("modules") or {})
    except (ValueError, OSError):
        return True         # a broken patch file: the build stage says which one


def stage_patch(L, r, state):
    """Code patches of the mods folder. Recompiled code cannot be changed while the game runs, so a mod's .ips or
    .pchtxt (and a cheat that only rewrites code) is laid over a copy of the game's program here, and that copy is
    what gets translated, compiled and loaded. The dump in cache/game/exefs is never changed. Without such a mod the
    copy is removed and the game's own program is used."""
    tool = exefs_patch_tool(L)
    if tool is None:
        return
    if not L.mods.is_dir():
        shutil.rmtree(L.exefs_patched, ignore_errors=True)
        state["patches"] = {"modules": {}}
        return
    try:
        plan = tool.apply_exefs_patches(L.exefs, L.exefs_patched, L.mods, ini_path=L.ini if L.ini.is_file() else None,
                                        app_id=PROGRAM_ID)
    except ValueError as e:
        raise RuntimeError("a mod's code patch cannot be applied: %s. Remove or disable that mod and start again" % e)
    for p in plan["applied"]:
        r.log("mods: code patch %s: %d change(s) to %s" % (p["source"], p["records"], p["module"]))
    for p in plan["unmatched"]:
        r.log("mods: code patch %s is for another version of the game (build id %s): not used"
              % (p["source"], p["build_id"][:16]))
    state["patches"] = {"modules": {m: h for m, h in plan["modules"].items() if h}}


def ensure_game_config(L):
    """The lifter loads --game xc3ns2 from games/xc3ns2/config.py beside the nxrecomp package. A release packages it
    there; a checkout or an AppImage with a separate engine copies this repository's xc3/recomp/xc3ns2/config.py."""
    here = Path(__file__).resolve().parent
    cands = [here / "xc3ns2" / "config.py", here.parent / "xc3" / "recomp" / "xc3ns2" / "config.py",
             here.parent.parent / "xc3" / "recomp" / "xc3ns2" / "config.py"]
    src = next((p for p in cands if p.is_file()), None)
    if src is None:
        return
    probe = subprocess.run([str(L.python), "-c", "import nxrecomp, os; print(os.path.dirname(os.path.dirname(nxrecomp.__file__)))"],
                           capture_output=True, text=True, env=py_env(L))
    if probe.returncode != 0:
        return
    games = Path(probe.stdout.strip()) / "games" / "xc3ns2"
    try:
        if (games / "config.py").is_file() and (games / "config.py").read_bytes() == src.read_bytes():
            return
        games.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, games / "config.py")
        NXLOG_CONFIG = "nxrecomp: game config xc3ns2 installed in %s" % games
        _ = NXLOG_CONFIG
    except OSError:
        pass


def stage_lift(L, r, state, jobs):
    """Each module is translated again when the lifter, its own hook site list or its own code changed. The objects
    stay: stage_compile recompiles only the sources whose bytes changed."""
    seed_obj_manifest(L, r, state)
    ensure_game_config(L)
    tool = nxrecomp_signature(L)
    had = state.get("lift_mods") or {}
    now = {}
    L.lift.mkdir(parents=True, exist_ok=True)
    for i, m in enumerate(MODULES):
        out = L.lift / m
        s = L.sites / ("sites-%s.txt" % m)
        nso = L.code_exefs() / m
        now[m] = {"tool": tool, "sites": content_hash([s]) if s.is_file() else "", "exefs": file_sig(nso)}
        patch = (state.get("patches") or {}).get("modules", {}).get(m)
        if patch:                               # only a patched module carries the key: the others stay translated
            now[m]["patch"] = patch
        if had.get(m) == now[m] and (out / ("module_%s.cpp" % m)).is_file():
            continue
        r.progress(i / len(MODULES), "Translating the game code (%s)" % m)
        cmd = [L.python, "-m", "nxrecomp", "lift", nso, out, "--game", "xc3ns2", "--name", m,
               "--base", BASES[m], "--jobs", str(jobs)]
        if s.is_file():
            cmd += ["--sites", s]
        shutil.rmtree(out, ignore_errors=True)
        had.pop(m, None)
        state["lift_mods"] = dict(had)
        L.save_state(state)                     # a stop half way leaves this module marked as not translated
        if run(cmd, r, env=py_env(L)) != 0:
            raise RuntimeError("translating %s failed (see logs/setup.log)" % m)
        had[m] = now[m]
    state["lift_mods"] = now
    state["lift"] = {"tool": tool, "exefs": tree_hash(L.code_exefs() / m for m in MODULES)}


def linux_wine():
    if sys.platform != "win32":
        return False
    import ctypes
    try:
        host, version = ctypes.c_char_p(), ctypes.c_char_p()
        ctypes.windll.ntdll.wine_get_host_version(ctypes.byref(host), ctypes.byref(version))
        return host.value == b"Linux"
    except (AttributeError, OSError):
        return False


def proton_zig(path, fetch=False):
    """Only redirect the managed Windows compiler. Its target and build key
    stay Windows. Respect bundled tools, developer overrides and offline use."""
    p = Path(path)
    if (p.name != "zig.exe" or p.parent.name != "zig-" + ZIG_VERSION
            or p.parent.parent.name != "tools" or p.parent.parent.parent.name != "cache"
            or not linux_wine()):
        return None
    native = p.with_name("zig")
    if native.is_file():
        return native
    private = p.parent.with_name("zig-proton-" + ZIG_VERSION) / "zig"
    return private if fetch or private.is_file() or not p.is_file() else None


def unix_path(path):
    """Use Wine's mapping, including paths in a prefix or on another drive."""
    import ctypes as c
    k = c.windll.kernel32
    convert = k.wine_get_unix_file_name
    convert.argtypes = [c.c_wchar_p]
    convert.restype = c.c_void_p
    k.GetProcessHeap.restype = c.c_void_p
    ptr = convert(str(path))
    if not ptr:
        raise RuntimeError("Wine could not map %s to a Linux path" % path)
    try:
        return c.string_at(ptr).decode("utf-8")
    finally:
        k.HeapFree(c.c_void_p(k.GetProcessHeap()), 0, c.c_void_p(ptr))


def host_command(work, args, timeout):
    """Wine starts ELF programs detached with null handles. Wait for a private,
    atomically published exit status, never for a possibly stale output file."""
    import _winapi
    import tempfile
    work.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        # Only the constant script is shell code. All paths and flags are argv.
        script = ('d=$1; shift; unset TAR_OPTIONS XZ_DEFAULTS XZ_OPT ZIG_LIB_DIR; '
                  'export ZIG_GLOBAL_CACHE_DIR="${d%/*}/zig-cache-proton"; '
                  'export ZIG_LOCAL_CACHE_DIR="$ZIG_GLOBAL_CACHE_DIR"; '
                  '"$@" >"$d/output" 2>&1; printf "%d" "$?" >"$d/status.tmp"; '
                  '/bin/mv "$d/status.tmp" "$d/status"')
        shell = r"Z:\bin\sh"
        if unix_path("Z:\\") != "/":
            raise RuntimeError("Building under Wine needs its default Z: mapping to the Linux filesystem")
        argv = [shell, "-c", script, "aionios", unix_path(tmp), *args]
        hp, ht, _, _ = _winapi.CreateProcess(shell, subprocess.list2cmdline(argv), None, None, False,
                                             subprocess.CREATE_NO_WINDOW, None, None, subprocess.STARTUPINFO())
        for handle in (ht, hp):
            if handle:
                _winapi.CloseHandle(handle)
        status = Path(tmp) / "status"
        end = time.monotonic() + timeout
        while not status.exists():
            if time.monotonic() >= end:
                raise RuntimeError("Timed out waiting for the Linux compiler under Wine")
            time.sleep(0.05)
        output = (Path(tmp) / "output").read_text(encoding="utf-8", errors="replace")
        return subprocess.CompletedProcess(args, int(status.read_text()), output, output)


def host_zig(compiler, cmd):
    # Zig for Windows needs an NtLockFile operation unavailable under Proton.
    # Keep Zig's normal locking and the explicit Windows target on Linux.
    args = [unix_path(compiler)]
    for arg in map(str, cmd[1:]):
        prefix = next((p for p in ("-I", "-o", "@") if arg.startswith(p)), "")
        path = arg[len(prefix):]
        args.append(prefix + unix_path(path) if os.path.isabs(path) else arg)
    return host_command(compiler.parents[2] / "build", args, 900)


def zig_cpu(L):
    """'fma' when this processor has FMA3/AVX, else 'compat' (an older CPU dies on an FMA instruction)."""
    try:
        cmd = [str(L.zig), "targets"]
        compiler = proton_zig(L.zig)
        out = (host_zig(compiler, cmd) if compiler else
               subprocess.run(cmd, capture_output=True, text=True, timeout=60)).stdout
        i = out.index(".native")
        j = out.index(".features", i)
        feats = set(re.findall(r'"([^"]+)"', out[j:out.index("}", j)]))
    except Exception:
        return "fma"
    return "fma" if {"cx16", "sse4_2", "avx", "fma"} <= feats else "compat"


def stage_compile(L, r, state, jobs):
    """Compiles the sources whose bytes are not the ones their object was made from (cache/build/obj/sources.json).
    A changed hook site or a lifter fix touches a few files of 721; the rest keep their objects."""
    cpu = state.get("cpu") or zig_cpu(L)
    key = compile_key(L, cpu)
    if IS_WIN:
        flags = ["-target", "x86_64-windows-gnu", "-mcpu=" + ZIG_CPU[cpu]] + ZIG_FLAGS
    else:
        # Linux: glibc's optimized stdio.h and libc++ disagree about getline when a force-included unit header
        # reaches <array> before <cstdio>; including <cstdio> first settles the declaration order.
        flags = ["-include", "cstdio", "-mcpu=" + ZIG_CPU[cpu]] + ZIG_FLAGS
    srcs = sorted(L.lift.glob("*/*.cpp"))
    if not srcs:
        raise RuntimeError("nothing was translated")
    L.obj.mkdir(parents=True, exist_ok=True)
    man_path = L.obj / OBJ_MANIFEST
    try:
        man = json.loads(man_path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        man = {}
    legacy = man.get("key") == {k: v for k, v in key.items() if k != "platform"}
    made = dict(man.get("files") or {}) if legacy or man.get("key") == key else {}
    cur = source_hashes(L)
    todo = []
    for s in srcs:
        rel = "%s/%s" % (s.parent.name, s.stem)
        o = L.obj / s.parent.name / (s.stem + ".o")
        if not (made.get(rel) == cur[rel] and o.is_file() and o.stat().st_size > 0
                and (not legacy or legacy_object_matches(o))):
            made.pop(rel, None)
            todo.append((s, o))
    for o in L.obj.rglob("*.o"):                # an object whose source is gone must not be linked
        if "%s/%s" % (o.parent.name, o.stem) not in cur:
            o.unlink()
    made = {k: v for k, v in made.items() if k in cur}

    def save_manifest():
        man_path.write_text(json.dumps({"key": key, "files": made}), encoding="utf-8")

    save_manifest()
    # Biggest first, so one large shard does not finish alone at the end.
    todo.sort(key=lambda t: t[0].stat().st_size, reverse=True)
    r.log("compile: %d of %d file(s), %d at a time, cpu %s" % (len(todo), len(srcs), jobs, cpu))
    env = dict(os.environ)
    env["ZIG_GLOBAL_CACHE_DIR"] = str(L.build / "zig-cache")
    env["ZIG_LOCAL_CACHE_DIR"] = str(L.build / "zig-cache")

    compiler = proton_zig(L.zig)

    def one(item):
        s, o = item
        o.parent.mkdir(parents=True, exist_ok=True)
        src = unit_source("%s/%s" % (s.parent.name, s.stem), s, o.with_suffix(".cpp"))
        cmd = [str(L.zig), "c++"] + flags + unit_flags(L, s) + [
            "-I" + str(L.include), "-I" + str(s.parent), "-c", str(src), "-o" + str(o)]
        p = host_zig(compiler, cmd) if compiler else subprocess.run(
            cmd, capture_output=True, text=True, errors="replace", env=env,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        return s, p.returncode, (p.stderr or "")[-600:]

    done = 0
    with ThreadPoolExecutor(max_workers=jobs) as ex:
        futs = [ex.submit(one, t) for t in todo]
        for f in as_completed(futs):
            s, rc, err = f.result()
            done += 1
            r.progress(done / max(1, len(todo)), "Compiling the game (%d of %d)" % (done, len(todo)))
            if rc != 0:
                r.log("  %s/%s: %s" % (s.parent.name, s.name, err.strip()))
                for x in futs:
                    x.cancel()
                save_manifest()
                raise RuntimeError("compiling %s/%s failed" % (s.parent.name, s.name))
            rel = "%s/%s" % (s.parent.name, s.stem)
            made[rel] = cur[rel]
            if done % 50 == 0:
                save_manifest()                 # a stop half way keeps what is done
    save_manifest()
    h = hashlib.sha1(json.dumps(sorted(made.items())).encode()).hexdigest()[:16]
    state["compile"] = {"key": key, "objects": h}
    state["cpu"] = cpu


def clear_high_entropy_va(exe):
    """Zig's linker leaves high-entropy ASLR on, which can put host allocations inside the guest's address window."""
    with open(exe, "r+b") as f:
        f.seek(0x3C)
        pe = int.from_bytes(f.read(4), "little")
        f.seek(pe + 24)
        if f.read(2) != b"\x0b\x02":
            return
        off = pe + 24 + 70
        f.seek(off)
        dc = int.from_bytes(f.read(2), "little")
        if dc & 0x20:
            f.seek(off)
            f.write((dc & ~0x20).to_bytes(2, "little"))


def stage_link(L, r, state):
    want = {"compile": state.get("compile"), "runtime": file_sig(L.rtlib()),
            "stub": tree_hash(L.stub_dir.glob("*"))}
    L.bin.mkdir(parents=True, exist_ok=True)
    if state.get("link") != want or not L.exe.is_file():
        objs = sorted(L.obj.rglob("*.o"))
        if proton_zig(L.zig):
            objs = map(unix_path, objs)
        rsp = L.obj / "objects.rsp"
        rsp.write_text("".join('"%s"\n' % str(o).replace("\\", "/") for o in objs), encoding="utf-8")
        r.progress(0.1, "Linking the game")
        if IS_WIN:
            tmp = L.bin / "xc3_boot.new.exe"
            cmd = [L.zig, "c++", "-target", "x86_64-windows-gnu", "-O1", "-w", "-fno-exceptions", "-fno-rtti",
                   "-Wl,--strip-debug", "-DXC2_MODULES_7", "@" + str(rsp), L.stub_dir / "xc3_stub.cpp",
                   L.stub_dir / "xc3_boot.res",     # the icon
                   "-I" + str(L.include), "-I" + str(L.stub_dir), L.rtlib(), "-o", tmp]
            if run(cmd, r) != 0 or not tmp.is_file():
                raise RuntimeError("the game did not link")
            when_free(lambda: clear_high_entropy_va(tmp))
            replace_file(tmp, L.exe)
            for junk in L.bin.glob("xc3_boot*.pdb"):
                junk.unlink()
        else:
            tmp = L.bin / "xc3_boot.new"
            cmd = [L.zig, "c++", "-O1", "-w", "-fno-exceptions", "-fno-rtti", "-Wl,--strip-debug",
                   "-DXC2_MODULES_7", "@" + str(rsp), L.stub_dir / "xc3_stub.cpp",
                   "-I" + str(L.include), "-I" + str(L.stub_dir),
                   "-L" + str(L.runtime), "-l:" + RUNTIME_SO, "-Wl,-rpath,$ORIGIN", "-o", tmp]
            if run(cmd, r) != 0 or not tmp.is_file():
                raise RuntimeError("the game did not link")
            replace_file(tmp, L.exe)
    # The runtime goes beside the exe on every run: an update replaces it in the app folder.
    if IS_WIN:
        runtime_files = list(L.runtime.glob("*.dll")) + list(L.runtime.glob("*.map"))
    else:
        runtime_files = [f for f in (L.runtime / RUNTIME_SO, L.runtime / "xc3_rt.map") if f.is_file()]
    for f in runtime_files:
        dst = L.bin / f.name
        if file_sig(dst) != file_sig(f):
            when_free(lambda: shutil.copy2(f, dst))
    state["link"] = want


def shader_archives(L):
    base = L.dlc / DATA_ADDON / "romfs"
    return [(rel, base / rel) for rel in SHADER_ARCHIVES if (base / rel).is_file()]


def stage_shaders(L, r, state, jobs):
    """Index each archive, pull out the shader blocks, translate them. tools/shader/cache/README.md has the format."""
    st = state.setdefault("shaders", {})
    # A parser update can discover additional blocks in unchanged archives.
    # Invalidate the extraction stamp only. The installed shader cache stays append-only.
    want_tool = [file_sig(L.harness), file_sig(L.shader_tools / "extract_embedded.py")]
    if st.get("tool") != want_tool:
        st.clear()
        st["tool"] = want_tool
    archives = shader_archives(L)
    if not archives:
        raise RuntimeError("no shader archive (bf3.ard) in the unpacked game")
    n = len(archives)
    for i, (rel, ard) in enumerate(archives):
        name = Path(rel).stem
        idx = L.shaders / "index" / (name + ".tsv")
        blocks = L.shaders / "blocks" / name
        programs = L.programs / (name + ".bin")
        frac = i / n
        if st.get(name) == file_sig(ard):
            # Translated by an earlier release, which kept no list of the archive's programs: read the list alone.
            if not programs.is_file():
                r.progress(frac, "Translating shaders (%s: listing programs)" % name)
                if not idx.is_file() and run([L.python, L.shader_tools / "ard_index.py", "--ard", ard, "--out", idx], r) != 0:
                    raise RuntimeError("indexing %s failed" % rel)
                if run([L.python, L.shader_tools / "extract_embedded.py", "--ard", ard, "--tsv", idx, "--programs", programs,
                        "--programs-only", "--jobs", str(jobs)], r) != 0:
                    raise RuntimeError("listing the shader programs of %s failed" % rel)
            continue
        r.progress(frac, "Translating shaders (%s: reading)" % name)
        if run([L.python, L.shader_tools / "ard_index.py", "--ard", ard, "--out", idx], r) != 0:
            raise RuntimeError("indexing %s failed" % rel)
        shutil.rmtree(blocks, ignore_errors=True)
        if run([L.python, L.shader_tools / "extract_embedded.py", "--ard", ard, "--tsv", idx, "--out", blocks,
                "--programs", programs, "--jobs", str(jobs)], r) != 0:
            raise RuntimeError("extracting the shaders of %s failed" % rel)
        if not translate_blocks(L, r, blocks, name, frac, 1.0 / n, jobs):
            raise RuntimeError("translating the shaders of %s failed" % rel)
        st[name] = file_sig(ard)
        shutil.rmtree(blocks, ignore_errors=True)
    state["shaders"] = st
    merge_programs(L, r, [L.programs / (Path(rel).stem + ".bin") for rel, _ in archives])


PROGRAMS_MAGIC = b"MPRPRG01"     # extract_embedded.py write_programs_bin: magic, u32 count, u32 0, then (vs, fs, gs) u64 triples


def merge_programs(L, r, lists):
    """One list of every archive's shader programs (vertex + fragment [+ geometry] code hashes), where the runtime's
    shader preparation looks for it: programs.bin beside the shader cache folder. Rewritten only when it changes, so the
    preparation's state file beside it stays valid."""
    seen = {}
    for path in lists:
        try:
            data = path.read_bytes()
        except OSError:
            continue
        if len(data) < 16 or data[:8] != PROGRAMS_MAGIC:
            continue
        count = min(struct.unpack_from("<I", data, 8)[0], (len(data) - 16) // 24)
        for k in range(count):
            seen.setdefault(data[16 + 24 * k:40 + 24 * k], None)
    # Sorted: the extractor's order follows its worker threads, and the same set must give the same file.
    out = PROGRAMS_MAGIC + struct.pack("<II", len(seen), 0) + b"".join(sorted(seen))
    try:
        same = L.programs_file.read_bytes() == out
    except OSError:
        same = False
    if not same:
        L.programs_file.write_bytes(out)
    r.log("shaders: %d programs listed for the preparation" % len(seen))


def pipeline_tool():
    # The embedded Python uses an isolated ._pth without the script directory.
    import importlib.util
    spec = importlib.util.spec_from_file_location("pipeline_seed", Path(__file__).with_name("pipeline_seed.py"))
    tool = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(tool)
    return tool


def add_pipeline_list(L, r):
    """The combinations of shaders this release knows (pipelines.seed) join the player's own list, so the game builds
    them at the start instead of at the moment a place first shows them. Never fatal: without it the game notes them
    as it meets them, as before."""
    try:
        new, total = pipeline_tool().add_to_keys(L.data / "pipeline_keys.bin", L.spirv)
        r.log("shaders: %d known combinations added to this PC's list, %d in all" % (new, total))
    except Exception as exc:
        r.log("shaders: the list of known combinations was not added (%s: %s)" % (type(exc).__name__, exc))


def stage_pipelines(L, r):
    """Have the graphics driver compile every listed program once, before the first start (xc3_boot --prepare-shaders:
    the runtime keeps the result in the pipeline cache file and notes the GPU and driver in prepare.state). Play then
    finds the parts ready instead of compiling them in the background while the game already draws. A driver update
    changes the key; the runtime repeats the step at the next start. Never fatal: without it the game compiles as it
    goes, as it did before this step existed."""
    if not L.programs_file.is_file() or not L.exe.is_file() or not L.ini.is_file():
        return
    def on_line(line):
        m = re.match(r"shader prepare: (\d+) / (\d+)$", line.strip())
        if m:
            done, total = int(m.group(1)), max(1, int(m.group(2)))
            r.progress(done / total, "Preparing shaders for your graphics card (%d of %d)" % (done, total))
            return True
        return False
    L.logs.mkdir(parents=True, exist_ok=True)
    rc = run([L.exe, "--prepare-shaders", "--link", "host", "--log", L.logs / "prepare.log"], r, cwd=L.data,
             on_line=on_line, env=game_env(L, True))
    if rc != 0:
        r.log("shaders: the preparation did not finish (exit %d); the game compiles them as it runs instead" % rc)


def translate_blocks(L, r, blocks, name, start, width, jobs):
    """build_cache.py: translate what the cache is missing and install it (append-only)."""
    def on_line(line):
        s = line.strip()
        if "/" in s and s.split("/")[0].isdigit():
            try:
                a, b = s.split()[0].split("/")
                r.progress(start + width * int(a) / max(1, int(b)), "Translating shaders (%s: %s of %s)" % (name, a, b))
            except ValueError:
                pass
            return True
        return False

    cmd = [L.python, L.shader_tools / "build_cache.py", "--blocks", blocks, "--cache", L.spirv,
           "--stage", L.shaders / "stage" / name, "--harness", L.harness, "--jobs", str(jobs)]
    if L.spirv_val.is_file():
        cmd += ["--spirv-val", L.spirv_val]
    else:
        cmd += ["--no-val"]
    return run(cmd, r, on_line=on_line) == 0


def ini_text(L):
    rel = lambda p: os.path.relpath(p, L.data).replace("\\", "/")
    return """; nxrt.ini - settings of Aionios Native (the XC3 NS2 recompilation runtime).
; Written by the setup on the first run; the launcher changes values and leaves every other line alone.
; In-game settings (window size, HDR, controls) live in controls.ini and the F1 overlay.
[fs]
exefs = {exefs}
romfs = {romfs}
save_dir = save
[aoc]
dir = {dlc}
[nvn]
shader_cache = {spirv}
dump_missing = {missing}
[am]
operation_mode = docked
resolution = 1920x1080
[gfx]
present_mode = mailbox
[dlss]
upscaler = taau
frame_gen = 0
[upscale]
render_quality = native
lock_render_size = 1
[xc3]
graphics_preset = custom
graphics_preset_applied = custom
graphics_preset_saved =
[system]
language = auto
[media]
video_decoder = library
movie_timer_poke = 1
movie_pts_wallclock = 0
""".format(exefs=rel(L.exefs), romfs=rel(L.romfs), dlc=rel(L.dlc), spirv=rel(L.spirv), missing=rel(L.missing))


def detect_device_preset(env=None, dmi_root=None):
    """The graphics preset for this machine: steam_deck, steam_machine or "".

    Steam Deck sets SteamDeck=1 (SteamOS / Steam client) or reports Jupiter/Galileo in SMBIOS; Steam Machine reports
    "Fremont (Valve)". The DMI files are read directly so this works both in a native Linux shell and under Wine.
    """
    env = os.environ if env is None else env
    root = Path(dmi_root) if dmi_root is not None else Path("/sys/class/dmi/id")

    def dmi(name):
        try:
            return (root / name).read_text(encoding="utf-8", errors="ignore").strip().lower()
        except OSError:
            return ""

    if str(env.get("SteamDeck", "")).strip() == "1":
        return "steam_deck"
    product = dmi("product_name")
    if "fremont" in product:
        return "steam_machine"
    if product in ("jupiter", "galileo") or product.startswith(("jupiter", "galileo")):
        return "steam_deck"
    return ""


def preset_choice(preset_id):
    for choice in GRAPHICS_PRESETS.get("choices", []):
        if choice.get("id") == preset_id:
            return choice
    return None


def set_ini_values(path, updates, header=""):
    """Update or add section/key values in an ini file, keeping other lines in place."""
    path = Path(path)
    text = path.read_text(encoding="utf-8-sig", errors="replace") if path.is_file() else ""
    nl = "\r\n" if "\r\n" in text else "\n"
    lines = text.splitlines()
    if not lines and header:
        lines = header.splitlines()

    def section_bounds(name):
        cur = None
        start = None
        for i, line in enumerate(lines):
            t = line.strip()
            if t.startswith("[") and t.endswith("]"):
                if cur == name and start is not None:
                    return start, i
                cur = t[1:-1].strip().lower()
                start = i
        if cur == name and start is not None:
            return start, len(lines)
        return None

    for section, pairs in updates.items():
        sec_l = section.strip().lower()
        for key, value in pairs.items():
            key_l = key.strip().lower()
            b = section_bounds(sec_l)
            if b is None:
                if lines and lines[-1].strip():
                    lines.append("")
                lines.append("[%s]" % section)
                lines.append("%s = %s" % (key, value))
                continue
            start, end = b
            hit = None
            for i in range(start + 1, end):
                t = lines[i].strip()
                if not t or t.startswith(("#", ";")) or "=" not in t:
                    continue
                if t.split("=", 1)[0].strip().lower() == key_l:
                    hit = i
            if hit is not None:
                lines[hit] = "%s = %s" % (key, value)
            else:
                insert = end
                while insert > start + 1 and not lines[insert - 1].strip():
                    insert -= 1
                lines.insert(insert, "%s = %s" % (key, value))
    path.write_text(nl.join(lines) + nl, encoding="utf-8", newline="")
    return path


def seed_device_preset(L, log=None):
    """On a fresh install, apply the detected Steam Deck / Steam Machine preset (marker + values). Existing installs
    never reach here, so a player's settings are not overwritten."""
    preset_id = detect_device_preset()
    if not preset_id:
        return ""
    choice = preset_choice(preset_id)
    if not choice:
        return ""
    vals = choice.get("values") or {}
    main_updates = {"xc3": {"graphics_preset": preset_id, "graphics_preset_applied": preset_id}}
    for key, value in (vals.get("main") or {}).items():
        sec, name = key.split("/", 1)
        main_updates.setdefault(sec, {})[name] = value
    set_ini_values(L.ini, main_updates)
    controls_updates = {}
    for key, value in (vals.get("controls") or {}).items():
        sec, name = key.split("/", 1)
        controls_updates.setdefault(sec, {})[name] = value
    if controls_updates:
        controls = L.data / "controls.ini"
        header = "; controls.ini - play settings written by the setup for the detected device preset.\n"
        set_ini_values(controls, controls_updates, header=header if not controls.is_file() else "")
    if log:
        log("preset: detected %s, applied its graphics settings" % preset_id)
    return preset_id


def stage_config(L, r, seed_preset=False):
    for d in (L.save, L.logs, L.missing):
        d.mkdir(parents=True, exist_ok=True)
    ensure_ini(L, r.log)
    if seed_preset:
        seed_device_preset(L, r.log)


def ensure_ini(L, log=None):
    """nxrt.ini with every line the setup writes, the player's values kept.

    A launcher can make the file before the setup ever ran: RecompLauncher writes the player's choices into
    {data}/nxrt.ini (recomplauncher.json `config`), and the setup used to keep any file it found. Such a file has no
    [fs] romfs or [nvn] shader_cache, and the game stopped at boot unable to open its romfs (a player's report of
    2026-12-20, probably this; reproduced with a one-setting file). A file without [fs] romfs gets every key of
    ini_text it lacks, in its section or a new one at the end; nothing present is changed. A file with it is left
    alone."""
    if not L.ini.is_file():
        L.ini.write_text(ini_text(L), encoding="utf-8", newline="\n")
        return
    raw = L.ini.read_bytes()
    text = raw.decode("utf-8-sig", errors="replace")    # the runtime does not skip a byte order mark
    lines = text.splitlines(keepends=True)
    nl = "\r\n" if "\r\n" in text else "\n"

    def entries(lines_):
        cur = ""
        for i, line in enumerate(lines_):
            s = line.strip()
            if s.startswith("[") and s.endswith("]"):
                cur = s[1:-1].strip().lower()
                yield i, cur, None, s
            elif "=" in s and not s.startswith(("#", ";")):
                yield i, cur, s.split("=", 1)[0].strip().lower(), s

    have, end_of = set(), {}
    for i, sec, key, _ in entries(lines):
        end_of[sec] = i + 1                              # after the last line of the section's last occurrence
        if key is not None:
            have.add((sec, key))
    if ("fs", "romfs") in have:
        return      # the setup wrote it, or the player set the folder: a key left out on purpose stays out
    missing = {}
    for _, sec, key, s in entries(ini_text(L).splitlines()):
        if key is not None and (sec, key) not in have:
            missing.setdefault(sec, []).append(s)
    if lines and not lines[-1].endswith(("\n", "\r")):
        lines[-1] += nl
    for sec in sorted((s for s in missing if s in end_of), key=lambda s: -end_of[s]):
        lines[end_of[sec]:end_of[sec]] = [s + nl for s in missing[sec]]
    for sec in (s for s in missing if s not in end_of):
        lines += ["[%s]%s" % (sec, nl)] + [s + nl for s in missing[sec]]
    L.ini.write_bytes("".join(lines).encode("utf-8"))
    if log and missing:
        log("settings: added to nxrt.ini what it lacked: %s"
            % ", ".join("[%s] %s" % (sec, s.split("=", 1)[0].strip()) for sec in missing for s in missing[sec]))


def check_tools(L):
    """What the release itself must contain. Zig is not in this list: prepare fetches it (ensure_zig)."""
    missing = [str(p) for p in (L.python, L.harness, L.rtlib(), L.stub_dir / "xc3_stub.cpp", L.stub_dir / "xc3_boot.res",
                                *(L.stub_dir / flags[-1] for flags in UNIT_FLAGS.values() if "-include" in flags),
                                L.include / "nxrecomp" / "cxx.h", L.shader_tools / "build_cache.py")
               if not Path(p).exists()]
    return missing


def download_zig(part, r, url, size, checksum):
    import urllib.request
    h = hashlib.sha256()
    done = 0
    try:
        req = urllib.request.Request(url, headers={"User-Agent": "aionios-setup"})
        with urllib.request.urlopen(req, timeout=60) as resp, open(part, "wb") as fo:
            for chunk in iter(lambda: resp.read(1 << 20), b""):
                fo.write(chunk)
                h.update(chunk)
                done += len(chunk)
                r.progress(0.8 * min(1.0, done / size),
                           "Downloading the Zig compiler (%d of %d MB)" % (done >> 20, size >> 20))
    except OSError as e:
        part.unlink(missing_ok=True)
        raise RuntimeError("the Zig compiler could not be downloaded from ziglang.org (%s). Check the internet "
                           "connection and start the setup again" % e)
    if h.hexdigest() != checksum:
        part.unlink(missing_ok=True)
        raise RuntimeError("the downloaded Zig archive does not match its checksum (got %s); nothing was unpacked. "
                           "Start the setup again" % h.hexdigest())


def ensure_proton_zig(compiler, r, fetch):
    """Reuse the native build's Zig, or stage a separate verified Linux tool.
    Never replace a cached zig.exe or unpack over a native installation."""
    import tempfile
    if not compiler.is_file():
        if not fetch:
            raise RuntimeError("Building under Wine needs Zig for Linux. Run setup with --fetch-zig to allow it.")
        tools = compiler.parent.parent
        tools.mkdir(parents=True, exist_ok=True)
        url = f"https://ziglang.org/download/{ZIG_VERSION}/zig-x86_64-linux-{ZIG_VERSION}.tar.xz"
        sha = "3581863e3cbcfd0fce0efc682ce7e9e93da96668a977791d356a26d2a7e9b17a"
        with tempfile.TemporaryDirectory(dir=tools) as tmp:
            part = Path(tmp) / "zig.tar.xz"
            r.log("zig: downloading Linux Zig for Wine from " + url)
            download_zig(part, r, url, 57411036, sha)
            r.progress(0.8, "Unpacking the Zig compiler", force=True)
            dest = Path(tmp) / "unpacked"
            dest.mkdir()
            # Preserve the executable bit and case-sensitive host headers.
            result = host_command(tools, ["/usr/bin/tar", "-xJf", unix_path(part), "-C",
                                          unix_path(dest), "--strip-components=1", "--no-same-owner"], 180)
            if result.returncode or not (dest / "zig").is_file():
                raise RuntimeError("Could not unpack Linux Zig under Wine: " + result.stderr[-500:])
            replace_file(dest, compiler.parent)
    r.log("zig: building for Windows under Wine with " + str(compiler))


def ensure_zig(L, r, fetch):
    """The Zig compiler the build needs: there already, or downloaded from ziglang.org into the data folder.

    The download is the official x64 archive of ZIG_VERSION, checked against its pinned SHA-256 before anything is
    unpacked. It happens only with `fetch` (prepare --fetch-zig): the launchers pass it after telling the player."""
    import zipfile
    if compiler := proton_zig(L.zig, fetch):
        return ensure_proton_zig(compiler, r, fetch)
    if L.zig.is_file():
        return
    if L.zig != L.zig_dir / ZIG_BIN:
        raise RuntimeError("no Zig compiler at %s" % L.zig)
    if not fetch:
        raise RuntimeError("the Zig compiler (%s) is needed to build the game and is not on this PC yet. It is a "
                           "%d MB download from ziglang.org: start the setup again with --fetch-zig to allow it"
                           % (ZIG_VERSION, ZIG_SIZE >> 20))
    tools = L.zig_dir.parent
    tools.mkdir(parents=True, exist_ok=True)
    suffix = ".zip" if IS_WIN else ".tar.xz"
    part = tools / ("zig-%s%s.part" % (ZIG_VERSION, suffix))
    r.log("zig: downloading Zig %s from %s" % (ZIG_VERSION, ZIG_URL))
    download_zig(part, r, ZIG_URL, ZIG_SIZE, ZIG_SHA256)
    r.progress(0.8, "Unpacking the Zig compiler", force=True)
    tmp = tools / ("zig-%s.unpack" % ZIG_VERSION)
    shutil.rmtree(tmp, ignore_errors=True)
    shutil.rmtree(L.zig_dir, ignore_errors=True)
    try:
        if IS_WIN:
            with zipfile.ZipFile(part) as z:
                names = z.namelist()
                top = names[0].split("/", 1)[0] + "/"        # the archive holds one folder, zig-x86_64-windows-<ver>/
                if not all(n.startswith(top) for n in names):
                    raise RuntimeError("the Zig archive is not laid out as expected")
                for i, n in enumerate(names):
                    rel = n[len(top):]
                    if not rel or n.endswith("/"):
                        continue
                    dst = tmp / rel
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    with z.open(n) as fi, open(dst, "wb") as fo:
                        shutil.copyfileobj(fi, fo, 1 << 20)
                    if i % 500 == 0:
                        r.progress(0.8 + 0.2 * i / len(names), "Unpacking the Zig compiler")
        else:
            import tarfile
            tmp.mkdir(parents=True, exist_ok=True)
            with tarfile.open(part, "r:xz") as t:
                names = t.getnames()
                top = names[0].split("/", 1)[0] + "/"
                members = []
                for m in t.getmembers():
                    if not (m.name + "/").startswith(top) or m.name == top[:-1]:
                        continue
                    rel = m.name[len(top):]
                    if not rel or ".." in Path(rel).parts or rel.startswith("/"):
                        continue
                    if m.isfile() and m.size > 0 and m.name.endswith("/" + ZIG_BIN):
                        m.mode = 0o755
                    members.append((m, rel))
                for i, (m, rel) in enumerate(members):
                    dst = tmp / rel
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    if m.isdir():
                        dst.mkdir(parents=True, exist_ok=True)
                    elif m.isfile():
                        src = t.extractfile(m)
                        with open(dst, "wb") as fo:
                            shutil.copyfileobj(src, fo, 1 << 20)
                        if m.name.endswith("/" + ZIG_BIN):
                            dst.chmod(0o755)
                    if i % 500 == 0:
                        r.progress(0.8 + 0.2 * i / max(1, len(members)), "Unpacking the Zig compiler")
        if not (tmp / ZIG_BIN).is_file():
            raise RuntimeError("the Zig archive has no %s" % ZIG_BIN)
        replace_file(tmp, L.zig_dir)                        # appears only when it is whole
    except (OSError, zipfile.BadZipFile) as e:
        shutil.rmtree(tmp, ignore_errors=True)
        raise RuntimeError("the Zig compiler could not be unpacked: %s" % e)
    finally:
        part.unlink(missing_ok=True)
    r.log("zig: %s ready in %s" % (ZIG_VERSION, L.zig_dir))


def recipe_key(L):
    """What makes a finished build unusable without rebuilding: the recipe, the runtime and the lifter's own
    sources. The lifter is part of the build the same way the runtime is: shipping a patched nxrecomp (for example
    the sdk setjmp pointer-authentication fix) must re-translate and re-link an existing install on the next start,
    not leave it on the old lift."""
    return {"recipe": RECIPE, "runtime": file_sig(L.runtime / RUNTIME_SO), "lifter": nxrecomp_signature(L)}


def publish_prepare_done(L, state):
    """Write the cross-platform completion marker RecompLauncher watches (`prepare.done`) only once the prepared
    executable and configuration exist. The marker is removed before a build starts or a release changes, so an
    interrupted build never looks finished."""
    if not state.get("complete") or not L.exe.is_file() or not L.ini.is_file():
        raise RuntimeError("prepared outputs did not validate; completion marker was not written")
    game_key = state.get("game", {}).get("key", {})
    payload = {"schema": 1, "recipe": state["complete"], "build_id": game_key.get("build_id"), "size": game_key.get("size")}
    L.data.mkdir(parents=True, exist_ok=True)
    tmp = L.done_marker.with_name(L.done_marker.name + ".tmp")
    tmp.write_text(json.dumps(payload, sort_keys=True) + "\n", encoding="utf-8")
    replace_file(tmp, L.done_marker)


# ---- commands ---------------------------------------------------------------------------------------------------

def cmd_prepare(a):
    if getattr(a, "iris_zip", None) and cmd_install_iris(a) != EXIT_OK:
        return EXIT_FAIL
    L = Layout(a)
    L.data.mkdir(parents=True, exist_ok=True)
    (L.data / "amiibo").mkdir(exist_ok=True)       # where players put dumps of their figures
    r = Reporter(L.logs / "setup.log")
    r.log("Aionios Native setup (recipe %d) - data %s" % (RECIPE, L.data))
    missing = check_tools(L)
    if missing:
        return r.fail("the release is incomplete, these are missing: " + "; ".join(missing), EXIT_MISSING)
    jobs = a.jobs if a.jobs > 0 else max(2, (os.cpu_count() or 4) - 1)

    state = L.load_state()
    fresh_install = not L.state_file.exists() and not L.ini.exists() and not (L.data / "controls.ini").exists()
    if fresh_install:
        state["fresh_install"] = True
    game = Path(a.game) if a.game else None
    if not game and state.get("game", {}).get("path"):
        game = Path(state["game"]["path"])
    built = state.get("complete") == recipe_key(L) and L.exe.is_file()
    if not built:
        # RecompLauncher treats prepare.done as the ready marker; never leave a stale one from another release.
        try:
            L.done_marker.unlink(missing_ok=True)
        except OSError as e:
            return r.fail("could not invalidate stale prepare.done marker: %s" % e)
    if built and not a.force and patches_changed(L, state):
        # Only the mods' code patches differ from the build: no need for the .nup, the program is already unpacked.
        rc = rebuild_code(L, a)
        if rc == EXIT_OK:
            try:
                publish_prepare_done(L, L.load_state())
            except (OSError, RuntimeError) as e:
                return r.fail("could not publish prepare.done: %s" % e)
        return rc

    r.begin("check")
    nup = None
    if game is None or not game.is_file():
        if built and not a.force:
            try:
                publish_prepare_done(L, state)
            except (OSError, RuntimeError) as e:
                return r.fail("could not publish prepare.done: %s" % e)
            r.done("Already built")
            return EXIT_OK
        # The .nup was moved or deleted after the first build: everything after the unpacking works from cache/game.
        try:
            bid = kept_game(L, state)
        except (ValueError, OSError) as e:
            r.wrong_input("game", "choose your Xenoblade Chronicles 3 - Nintendo Switch 2 Edition .nup file")
            return r.fail(str(e), EXIT_INPUT)
        game_key = state.get("game", {}).get("key") or {}
        if game_key.get("build_id") != bid:
            game_key = {"build_id": bid, "size": 0}
        r.log("game: the files unpacked earlier (version %s, main %s), without the .nup" % (SUPPORTED[bid], bid[:16]))
    else:
        try:
            nup, program, addons, bid = inspect_nup(game)
        except (ValueError, OSError) as e:
            r.wrong_input("game", str(e))
            return r.fail(str(e), EXIT_INPUT)
        game_key = {"build_id": bid, "size": game.stat().st_size}
        if built and state.get("game", {}).get("key") == game_key and not a.force:
            try:
                publish_prepare_done(L, state)
            except (OSError, RuntimeError) as e:
                return r.fail("could not publish prepare.done: %s" % e)
            r.done("Already built")
            return EXIT_OK
        r.log("game: %s (version %s, main %s), %d add-on(s)" % (game.name, SUPPORTED[bid], bid[:16], len(addons)))

    # The build is only "done" once every stage has finished: drop the marker first.
    try:
        L.done_marker.unlink(missing_ok=True)
    except OSError as e:
        return r.fail("could not invalidate stale prepare.done marker: %s" % e)
    state.pop("complete", None)
    state["game"] = {"key": game_key, "path": str(game) if game else state.get("game", {}).get("path")}
    L.save_state(state)
    try:
        r.begin("tools")
        ensure_zig(L, r, a.fetch_zig)
        if nup:
            r.begin("extract")
            stage_extract(L, r, nup, program, addons)
            nup.close()
        stage_patch(L, r, state)
        L.save_state(state)
        r.begin("lift")
        stage_lift(L, r, state, jobs)
        L.save_state(state)
        r.begin("compile")
        stage_compile(L, r, state, jobs)
        L.save_state(state)
        r.begin("link")
        stage_link(L, r, state)
        L.save_state(state)
        r.begin("shaders")
        stage_shaders(L, r, state, jobs)
        L.save_state(state)
        r.begin("config")
        stage_config(L, r, seed_preset=bool(state.get("fresh_install", False)))
        state.pop("fresh_install", None)
        r.begin("pipelines")
        add_pipeline_list(L, r)
        stage_pipelines(L, r)
    except (RuntimeError, IOError, OSError) as e:
        L.save_state(state)
        return r.fail(str(e))
    state["complete"] = recipe_key(L)
    L.save_state(state)
    try:
        publish_prepare_done(L, state)
    except (OSError, RuntimeError) as e:
        return r.fail("could not publish prepare.done: %s" % e)
    r.progress(1.0, "Ready to play", force=True)
    return EXIT_OK


def cmd_shaders(a):
    """Translate the shaders the game asked for and the cache did not have (the runtime dumps them while it runs:
    about 400 of XC3's are built by the game at run time and exist in no file)."""
    L = Layout(a)
    r = Reporter(L.logs / "setup.log")
    if not (L.missing / "manifest.tsv").is_file():
        r.log("shaders: nothing new to translate")
        return EXIT_OK
    jobs = a.jobs if a.jobs > 0 else max(2, (os.cpu_count() or 4) - 1)
    r.stage = "shaders"
    ok = translate_blocks(L, r, L.missing, "dumped", 0.0, 1.0, jobs)
    r.log("shaders: %s" % ("translated the dumped shaders" if ok else "translation failed"))
    return EXIT_OK if ok else EXIT_FAIL


# ---- NVIDIA DLSS ------------------------------------------------------------------------------------------------
# XC3's Switch 2 Edition upscales with the console's DLSS (NVN2 nvnCommandBufferEvaluateDlss); the runtime hands those
# calls to NVIDIA DLSS on the PC through Streamline when [dlss] upscaler = dlss. NVIDIA's DLLs are not part of this
# project's release (nvngx_dlss.dll is under NVIDIA's own licence): they are read on demand, file by file, out of NVIDIA's
# official Streamline SDK release, and each one is checked against the checksum below. The runtime looks for them in
# upscalers\streamline next to xc3_boot.exe.
DLSS_URL = "https://github.com/NVIDIA-RTX/Streamline/releases/download/v2.14.16/streamline-sdk-v2.14.16.zip"
DLSS_DIR = "bin/x64/"
DLSS_FILES = {   # the SDK's production (signed) binaries; sl.pcl + NvLowLatencyVk carry the present markers DLSS needs
    "sl.interposer.dll": "b1d7395aebd7b9722841d64dcf7433680020b6a8e421f851c16d5ba0c2182edf",
    "sl.common.dll": "38eea3b4209afc455636ea372b5933d65fcc13becec6c84d101dcfc4d8648f75",
    "sl.dlss.dll": "18871eea87c90345da97d8109faa81ea7d5840e8d99b51b55b0e46cfa177f84e",
    "sl.pcl.dll": "5698c38e722318681f215c9fe68e45b9bedd51378acc699d8eee26e961e57770",
    "sl.reflex.dll": "443577e869352436ff7ec8f4d9c90418d3e95368436ce219261e0f4f07a38122",
    "NvLowLatencyVk.dll": "2a77dc3e1c724b7eea5755be0ae7423752e79a2459fae72181a9f00e3507e5d6",
    "nvngx_dlss.dll": "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e",
    "nvngx_dlss.license.txt": "3027f23ca5a46dd9cb8183fbd522983a86f64d7daac5982912bf9f214671f294",
}
DLSSG_FILES = {  # DLSS Frame Generation, fetched only when [dlss] frame_gen asks for it (same release, production binaries)
    "sl.dlss_g.dll": "3ed9538df724993bea8a050195a6a78b9c8c8a566d5b05ade477aab3c390e90f",
    "nvngx_dlssg.dll": "8d59d49b36410dd6b62fef2503a5871d347415bd85d943fa0848563a95dd50c7",
}

# ---- NVIDIA DLSS on Linux: NGX through the MIT sl-ngx interface -------------------------------------------------
# Linux has no NVIDIA Streamline runtime, but NVIDIA's DLSS SDK ships the Vulkan NGX libraries for Linux_x86_64.
# sl-ngx (MIT, third_party/sl-ngx) implements the Streamline interface over NGX and is built on the player's PC with Zig.
# The SDK headers, static NGX archive and DLSS/DLSS-G model libraries are downloaded from NVIDIA's own DLSS repository on
# demand (NVIDIA RTX SDKs License; not in this repository or the release package), checked against pinned SHA-256 values,
# and built into <data>/bin/upscalers/ngx/libsl_ngx.so together with the model libraries sl-ngx loads beside it.
NGX_TAG = "v310.9.16"
NGX_URL = "https://raw.githubusercontent.com/NVIDIA/DLSS/%s/" % NGX_TAG
SLNGX_COMMIT = "98a6421027b796405045d7510efba380c1059e82"
NGX_LINUX_SO = "libsl_ngx.so"
NGX_MODEL_FILE = "libnvidia-ngx-dlss.so.310.9.16"
NGX_FRAMEGEN_MODEL_FILE = "libnvidia-ngx-dlssg.so.310.9.16"
NGX_FILES = {
    "include/nvsdk_ngx.h": ("include/nvsdk_ngx.h", 40289, "dc38e7467cf415379c9d12ae1b6e4a494c453ed92720fb53e92aecb523e7b848"),
    "include/nvsdk_ngx_defs.h": ("include/nvsdk_ngx_defs.h", 44313, "ea23f33497cd274860d1c25a97644fce807dcb0037c594547203343103fad03e"),
    "include/nvsdk_ngx_defs_dlssd.h": ("include/nvsdk_ngx_defs_dlssd.h", 14693, "2e97fe1595b1334f71b51724f2cb67496e8c296a7a2eec5606da53055882e716"),
    "include/nvsdk_ngx_defs_dlssg.h": ("include/nvsdk_ngx_defs_dlssg.h", 23208, "c29765ab9e0125f9d724ae9811cc2abe03738d17486ec8eee80d78a1504549e1"),
    "include/nvsdk_ngx_defs_vk.h": ("include/nvsdk_ngx_defs_vk.h", 3196, "0a24d0861ace7d6b9362a67b7f08bea1b33ea123c5ce730b19133de8a891d031"),
    "include/nvsdk_ngx_helpers.h": ("include/nvsdk_ngx_helpers.h", 5317, "5bcbadfe7478b802cf6d3aca4dc5ddd7d0889b99726e69c63f9e9bd555f44471"),
    "include/nvsdk_ngx_helpers_cuda.h": ("include/nvsdk_ngx_helpers_cuda.h", 3593, "f2851a76107bdf4fbcb7b261f3c35573c312d8ecb4bc18fb02d9e2cec7705042"),
    "include/nvsdk_ngx_helpers_d3d.h": ("include/nvsdk_ngx_helpers_d3d.h", 31976, "ec75224f36ed6580baaf250fa83620405ad81a1d98c2c436654a0c9cf6a6b8ba"),
    "include/nvsdk_ngx_helpers_dlssd.h": ("include/nvsdk_ngx_helpers_dlssd.h", 732, "a25fdda925b479dfe869593aeba311ef08793da54e0391f2fe2fe756cbef5532"),
    "include/nvsdk_ngx_helpers_dlssd_cuda.h": ("include/nvsdk_ngx_helpers_dlssd_cuda.h", 29175, "7e35cde214d905346a487b9a28c05d35e1c55b480e237fe3de69580a7e332730"),
    "include/nvsdk_ngx_helpers_dlssd_d3d.h": ("include/nvsdk_ngx_helpers_dlssd_d3d.h", 72668, "6df9d02c6f47feee3afc8d12340a9f554a7ddce4ddacb1b6a13a42b26c2c6293"),
    "include/nvsdk_ngx_helpers_dlssd_vk.h": ("include/nvsdk_ngx_helpers_dlssd_vk.h", 38337, "11df8fbda532a97fe867c8ef2b40058b49b7898183710f3468e55b1eedb8f40b"),
    "include/nvsdk_ngx_helpers_dlssg.h": ("include/nvsdk_ngx_helpers_dlssg.h", 732, "6881d21419c40c78ec948b326902ece09fc112b0223144d51c4905f3fced7a1f"),
    "include/nvsdk_ngx_helpers_dlssg_d3d.h": ("include/nvsdk_ngx_helpers_dlssg_d3d.h", 17445, "6335ebcb95de39a361e87fe0257d6ce0723e5d8deaa15db3b35afacf2b3f4220"),
    "include/nvsdk_ngx_helpers_dlssg_vk.h": ("include/nvsdk_ngx_helpers_dlssg_vk.h", 17077, "b371d90b9f4372b9a415e68a0afbdc2f31b7b552e219a9637d848749bc965316"),
    "include/nvsdk_ngx_helpers_vk.h": ("include/nvsdk_ngx_helpers_vk.h", 19720, "c192bff72138f12f770db48e12c1d8f712dfc81ea0e8e055ebb27d8dd1b31623"),
    "include/nvsdk_ngx_loader.h": ("include/nvsdk_ngx_loader.h", 13252, "abdf5f66a692620538357d29fdf78e3e2a677ee8140b7a638962ecb766585e75"),
    "include/nvsdk_ngx_params.h": ("include/nvsdk_ngx_params.h", 7744, "943bc8cc5cdae03b6303016fbad3183636f2335ae27a2d18776798c3b4efabbc"),
    "include/nvsdk_ngx_params_dlssd.h": ("include/nvsdk_ngx_params_dlssd.h", 1199, "d41e3ba8f1d72583b55273092c99bf426dc4a0d46de827229e25d5b1325a370e"),
    "include/nvsdk_ngx_params_dlssg.h": ("include/nvsdk_ngx_params_dlssg.h", 6137, "c24fa5aa68ffa2808c828b75cfa32843f1606f80a145f84055ac450d7e6c74ad"),
    "include/nvsdk_ngx_standalone_common.h": ("include/nvsdk_ngx_standalone_common.h", 12985, "38413c3338b0aea0202c07da95d426bfee7080a42913823fa2d9dd585b087b53"),
    "include/nvsdk_ngx_standalone_cuda.h": ("include/nvsdk_ngx_standalone_cuda.h", 10906, "b23436ed5040051ac8e81554c9af080f2463c941435bbc3b82222e5431a09499"),
    "include/nvsdk_ngx_vk.h": ("include/nvsdk_ngx_vk.h", 38382, "2d364ce7132881eb669e9498fd570d74cba563b1fbebc82c235f8e1ad2dd8b6d"),
    "libnvsdk_ngx.a": ("lib/Linux_x86_64/libnvsdk_ngx.a", 89002, "d3c50bb0d9624fc35e502a8e929b8fc1e2b505017ebdb84c0d5b627e11a235df"),
    "libnvidia-ngx-dlss.so.310.9.16": ("lib/Linux_x86_64/rel/libnvidia-ngx-dlss.so.310.9.16", 59481944, "30982c937afed85c96b8d313323de9a650a2eec6de1bb0f714b21750f4ce98f6"),
    "libnvidia-ngx-dlssg.so.310.9.16": ("lib/Linux_x86_64/rel/libnvidia-ngx-dlssg.so.310.9.16", 7391232, "574839cae01c835de4d5845c36ca9cf75361f8160bd52397142c36a24e29e6f7"),
    "NVIDIA-DLSS-LICENSE.txt": ("LICENSE.txt", 26620, "d4216e39ebef5f9b50a6712ebb37beeb5379862a67733a9999c651f21592aaf0"),
}

def dlss_files(L):
    """The NVIDIA files this install needs: DLSS, plus Frame Generation's when it is turned on."""
    return dict(DLSS_FILES, **DLSSG_FILES) if wants_framegen(L) else DLSS_FILES


def ngx_dir(L):
    return L.bin / "upscalers" / "ngx"


def dlss_dir(L):
    return ngx_dir(L) if not IS_WIN else L.bin / "upscalers" / "streamline"


def sha256_file(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def dlss_ready(L):
    if not IS_WIN:
        d = ngx_dir(L)
        return _lib_ready(d / NGX_LINUX_SO, _slngx_stamp()) and (d / NGX_MODEL_FILE).is_file() and (d / NGX_FRAMEGEN_MODEL_FILE).is_file()
    d = dlss_dir(L)
    return all((d / n).is_file() for n in dlss_files(L))


class _HttpRange:
    """A read-only, seekable file over HTTP range requests, so zipfile can take single members out of a large release
    zip. Reads are served from 8 MB blocks: zipfile asks for a few KB at a time."""

    BLOCK = 8 << 20

    def __init__(self, url):
        import urllib.request
        self._req = urllib.request
        self.url = url
        self.pos = 0
        self.buf_start = 0
        self.buf = b""
        self.size = int(self._get(0, 0)[1])
        self.fetched = 0

    def _get(self, start, end):
        req = self._req.Request(self.url, headers={"Range": "bytes=%d-%d" % (start, end), "User-Agent": "aionios-setup"})
        with self._req.urlopen(req, timeout=60) as resp:
            if resp.status != 206:
                raise OSError("the server does not serve parts of the file (HTTP %d)" % resp.status)
            total = resp.headers.get("Content-Range", "").rsplit("/", 1)[-1]
            return resp.read(), total

    def seekable(self):
        return True

    def tell(self):
        return self.pos

    def seek(self, off, whence=0):
        self.pos = off if whence == 0 else self.pos + off if whence == 1 else self.size + off
        return self.pos

    def read(self, n=-1):
        if n is None or n < 0:
            n = self.size - self.pos
        n = max(0, min(n, self.size - self.pos))
        out = b""
        while n > 0:
            if not (self.buf_start <= self.pos < self.buf_start + len(self.buf)):
                start = self.pos
                end = min(self.size, start + max(self.BLOCK, n)) - 1
                self.buf, _ = self._get(start, end)
                self.buf_start = start
                self.fetched += len(self.buf)
            take = self.buf[self.pos - self.buf_start:self.pos - self.buf_start + n]
            out += take
            self.pos += len(take)
            n -= len(take)
        return out


def _sl_ngx_source():
    """The vendored sl-ngx source: beside the engine in a release, under third_party in a checkout."""
    here = Path(__file__).resolve().parent
    for p in (here / "sl-ngx", here.parent.parent / "third_party" / "sl-ngx"):
        if (p / "src" / "sl_ngx.cpp").is_file():
            return p
    return None


def _slngx_stamp():
    model = NGX_FILES.get(NGX_MODEL_FILE, ("", 0, ""))[2]
    fg_model = NGX_FILES.get(NGX_FRAMEGEN_MODEL_FILE, ("", 0, ""))[2]
    return NGX_TAG + "\n" + SLNGX_COMMIT + "\n" + model + "\n" + fg_model + "\n"


def _dlss_dll_override(L):
    """A player-provided NGX provider folder in [upscale] dlss_dll; setup prepares none for it."""
    return ini_get(L.ini, "upscale", "dlss_dll").strip()


def _fetch_ngx_file(L, local, dest, r, done0, total):
    import urllib.request
    remote, size, sha = NGX_FILES[local]
    if dest.is_file() and sha256_file(dest) == sha:
        return True
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_name(dest.name + ".part")
    h, got = hashlib.sha256(), 0
    try:
        req = urllib.request.Request(NGX_URL + remote, headers={"User-Agent": "aionios-setup"})
        with urllib.request.urlopen(req, timeout=120) as resp, open(tmp, "wb") as fo:
            while got <= size:
                chunk = resp.read(1 << 20)
                if not chunk:
                    break
                fo.write(chunk)
                h.update(chunk)
                got += len(chunk)
                r.raw_progress(min(1.0, (done0 + got) / total),
                               "Downloading NVIDIA DLSS (%d of %d MB)" % ((done0 + got) >> 20, total >> 20))
        if got != size or h.hexdigest() != sha:
            tmp.unlink(missing_ok=True)
            r.log("error: NVIDIA DLSS could not be downloaded: %s does not match its checksum" % local)
            return False
        replace_file(tmp, dest)
        return True
    except OSError as e:
        tmp.unlink(missing_ok=True)
        r.log("error: NVIDIA DLSS could not be downloaded: %s" % e)
        return False


def _ngx_add_source_line(L, line):
    path = ngx_dir(L) / "SOURCE.txt"
    try:
        old = path.read_text(encoding="utf-8")
    except OSError:
        old = ""
    if line in old:
        return
    ngx_dir(L).mkdir(parents=True, exist_ok=True)
    path.write_text(old + ("" if not old or old.endswith("\n") else "\n") + line + "\n", encoding="utf-8")


def _find_libstdcxx():
    """Path of the host C++ runtime (libstdc++.so.6) needed by NVIDIA's static NGX archive."""
    candidates = []
    for d in ("/usr/lib64", "/usr/lib/x86_64-linux-gnu", "/usr/lib", "/lib64", "/lib/x86_64-linux-gnu", "/lib"):
        candidates.append(Path(d) / "libstdc++.so.6")
    try:
        p = subprocess.run(["ldconfig", "-p"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, timeout=10)
        for line in p.stdout.splitlines():
            if "libstdc++.so.6" in line and "x86-64" in line and "=>" in line:
                candidates.append(Path(line.rsplit("=>", 1)[1].strip()))
    except (OSError, subprocess.SubprocessError):
        pass
    for p in candidates:
        try:
            if p.is_file():
                return p
        except OSError:
            pass
    return None


def _build_sl_ngx(L, r):
    """Download NVIDIA's DLSS SDK files and build the Linux sl-ngx provider on the player's PC with Zig."""
    src = _sl_ngx_source()
    if not src:
        r.log("error: DLSS on Linux has no sl-ngx source (engine/sl-ngx or third_party/sl-ngx)")
        return False
    zig = Path(getattr(L, "zig", ""))
    if not zig.is_file():
        r.log("error: DLSS on Linux needs the Zig compiler: run prepare with --fetch-zig first")
        return False
    vk = _fsr4up_source() or _fsr4fg_source()
    if not vk or not (vk / "third_party" / "vulkan-headers" / "include" / "vulkan" / "vulkan.h").is_file():
        r.log("error: DLSS on Linux needs the bundled Vulkan headers (fsr4up-vk/third_party/vulkan-headers)")
        return False
    work = L.data / "cache" / "ngx"
    r.log("dlss: preparing NVIDIA DLSS on Linux from DLSS SDK %s (sl-ngx %s)" % (NGX_TAG, SLNGX_COMMIT[:8]))
    total = sum(v[1] for v in NGX_FILES.values())
    done = 0
    for local in NGX_FILES:
        if not _fetch_ngx_file(L, local, work / local, r, done, total):
            return False
        done += NGX_FILES[local][1]
    r.raw_progress(0.5, "Building NVIDIA DLSS for Linux (about 10 s)")
    objs = []
    common = ["-target", FSR_LINUX_TARGET]
    flags = ["-std=c++17", "-O2", "-fPIC", "-fvisibility=hidden", "-pthread", "-DNDEBUG", "-w",
             "-I" + str(src / "include"), "-isystem", str(work / "include"),
             "-isystem", str(vk / "third_party" / "vulkan-headers" / "include")]
    for cpp in ("sl_ngx.cpp", "presenter.cpp"):
        obj = work / (cpp.replace(".cpp", ".o"))
        if not _run_fsr_build([zig, "c++", *common, *flags, "-c", src / "src" / cpp, "-o", obj],
                              r, "compiling sl-ngx for Linux (%s)" % cpp, tag="dlss"):
            return False
        objs.append(obj)
    libstdcxx = _find_libstdcxx()
    if not libstdcxx:
        r.log("error: NVIDIA DLSS for Linux needs libstdc++.so.6 (the C++ runtime of the static NGX archive) and it was not found")
        return False
    tmp_lib = work / (NGX_LINUX_SO + ".part")
    if not _run_fsr_build([zig, "c++", *common, "-shared", "-pthread", *objs, work / "libnvsdk_ngx.a", libstdcxx,
                           "-Wl,--allow-shlib-undefined",
                           "-Wl,--version-script=" + str(src / "exports.map"), "-ldl", "-o", tmp_lib],
                          r, "linking NVIDIA DLSS for Linux", tag="dlss"):
        return False
    if not _fsr_library_magic_ok(tmp_lib, r, "NVIDIA DLSS Linux build"):
        return False
    d = ngx_dir(L)
    d.mkdir(parents=True, exist_ok=True)
    os.replace(tmp_lib, d / NGX_LINUX_SO)
    for model_file in (NGX_MODEL_FILE, NGX_FRAMEGEN_MODEL_FILE):
        shutil.copy2(work / model_file, d / model_file)
    for source, dst_name in ((work / "NVIDIA-DLSS-LICENSE.txt", "NVIDIA-DLSS-LICENSE.txt"),
                             (src / "LICENSE", "sl-ngx.LICENSE"),
                             (src / "include" / "sl" / "LICENSE-Streamline.txt", "LICENSE-Streamline.txt")):
        try:
            shutil.copy2(source, d / dst_name)
        except OSError:
            pass
    _ngx_add_source_line(L, "NVIDIA DLSS SDK %s, Linux_x86_64 NGX core and DLSS/DLSS-G models, taken unmodified from %s (NVIDIA RTX SDKs License; see NVIDIA-DLSS-LICENSE.txt)" % (NGX_TAG, NGX_URL))
    _ngx_add_source_line(L, "sl-ngx (MIT) at commit %s: https://github.com/Aurora-Viewer/sl-ngx (see sl-ngx.LICENSE, LICENSE-Streamline.txt)" % SLNGX_COMMIT)
    (d / (NGX_LINUX_SO + ".stamp")).write_text(_slngx_stamp(), encoding="utf-8")
    r.raw_progress(1.0, "NVIDIA DLSS ready")
    return True


def _ensure_dlss_linux(L, r):
    if _dlss_dll_override(L):
        r.log("dlss: [upscale] dlss_dll is set; using the configured DLSS provider and preparing none")
        return True
    if dlss_ready(L):
        return True
    return _build_sl_ngx(L, r)


def ensure_dlss(L, r):
    """Fetch NVIDIA's DLSS DLLs into upscalers\\streamline (Windows) or build the Linux NGX provider. True when ready."""
    import zipfile
    if not IS_WIN:
        return _ensure_dlss_linux(L, r)
    d = dlss_dir(L)
    files = dlss_files(L)
    todo = [n for n, sha in files.items() if not (d / n).is_file() or sha256_file(d / n) != sha]
    if not todo:
        return True
    d.mkdir(parents=True, exist_ok=True)
    r.log("dlss: reading %d file(s) from NVIDIA's Streamline SDK release: %s" % (len(todo), DLSS_URL))
    try:
        src = _HttpRange(DLSS_URL)
        with zipfile.ZipFile(src) as z:
            sizes = {n: z.getinfo(DLSS_DIR + n).file_size for n in todo}
            total, done = sum(sizes.values()), 0
            for n in todo:
                tmp = d / (n + ".part")
                h = hashlib.sha256()
                with z.open(DLSS_DIR + n) as fi, open(tmp, "wb") as fo:
                    for chunk in iter(lambda: fi.read(1 << 20), b""):
                        fo.write(chunk)
                        h.update(chunk)
                        done += len(chunk)
                        r.raw_progress(done / total, "Downloading NVIDIA DLSS (%d of %d MB)" % (done >> 20, total >> 20))
                if h.hexdigest() != files[n]:
                    tmp.unlink()
                    raise OSError("%s does not match its checksum" % n)
                replace_file(tmp, d / n)
    except (OSError, KeyError, zipfile.BadZipFile) as e:
        r.log("error: NVIDIA DLSS could not be downloaded: %s" % e)
        return False
    (d / "SOURCE.txt").write_text(
        "NVIDIA Streamline SDK v2.14.16 (MIT, see NVIDIA's release) and NVIDIA DLSS (nvngx_dlss.dll and, with Frame\n"
        "Generation on, nvngx_dlssg.dll; NVIDIA RTX SDK licence: nvngx_dlss.license.txt), taken unmodified from %s\n"
        % DLSS_URL, encoding="utf-8")
    r.raw_progress(1.0, "NVIDIA DLSS ready")
    return True


# ---- AMD FSR ----------------------------------------------------------------------------------------------------
# One FSR choice ([dlss] upscaler = fsr, [dlss] frame_gen = fsr; legacy fsr3/fsr4 are accepted as the same choice) uses
# AMD's FidelityFX SDK (MIT). The runtime requests FSR 4 when the device/provider offers it and falls back to FSR 3.1/3
# automatically, so Linux prepares the FSR 4 providers by default. Windows downloads the signed Vulkan DLLs the selected
# features need from the pinned SDK tag; Linux has no Vulkan DLLs, so FSR 3.1 upscaling and FSR 3 frame generation are
# built into the runtime from the SDK v2.4.0 sources, FSR 4.1.2 upscaling is built on the player's PC with fsr4up-vk and
# FSR 4.0.2 frame generation with fsr4fg-vk from AMD's pinned v2.4.0 DLLs. Files live in
# <data>/bin/upscalers/fsr3, where the runtime looks.
FSR_TAG = "v2.4.0"
FSR_URL = "https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/%s/Kits/FidelityFX/" % FSR_TAG
FSR_FILES = {   # the name here: (the file in AMD's repository, its size, its checksum)
    "amd_fidelityfx_loader_vk.dll": (
        "signedbin/amd_fidelityfx_loader_vk.dll", 39184,
        "38a56a01fb3565c0757d9f5c1e4e69de4b65e5f2e5769b323b200dc1f142bab9"),
    "amd_fidelityfx_upscaler_vk.dll": (
        "signedbin/amd_fidelityfx_upscaler_vk.dll", 36135696,
        "4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7"),
    "amd_fidelityfx_framegeneration_vk.dll": (
        "signedbin/amd_fidelityfx_framegeneration_vk.dll", 36806928,
        "d002dabff8c5e71eaa715fc99438cd4dc81230262a7897b16bc402efec3498b4"),
    "amd_fidelityfx.license.md": (
        "docs/license.md", 65770,
        "32357259b965d6a8001e9e508ba60eda6034027c5923a7d226ffbaff813c2bfb"),
}
FSR4UP_COMMIT = "bef010431d775de1d07e1145d387798ecf84c47b"
FSR4FG_COMMIT = "d61d9bb748bf7c9bcbe4cd8ddee15f11a9ba8ddc"
FSR_LINUX_SO = "amd_fidelityfx_upscaler_vk.so"
FSR_FRAMEGEN_LINUX_SO = "amd_fidelityfx_framegeneration_vk.so"
FSR_LINUX_TARGET = "x86_64-linux-gnu.2.28"


def fsr_dir(L):
    return L.bin / "upscalers" / "fsr3"


def fsr_linux_library(L):
    return fsr_dir(L) / FSR_LINUX_SO


def fsr_framegen_linux_library(L):
    return fsr_dir(L) / FSR_FRAMEGEN_LINUX_SO


def _fsr4up_source():
    """The vendored fsr4up-vk source: beside the engine in a release, under third_party in a checkout."""
    here = Path(__file__).resolve().parent
    for p in (here / "fsr4up-vk", here.parent.parent / "third_party" / "fsr4up-vk"):
        if (p / "src" / "fsr4up.cpp").is_file():
            return p
    return None


def _fsr4fg_source():
    """The vendored fsr4fg-vk source: beside the engine in a release, under third_party in a checkout."""
    here = Path(__file__).resolve().parent
    for p in (here / "fsr4fg-vk", here.parent.parent / "third_party" / "fsr4fg-vk"):
        if (p / "src" / "fsr4fg.cpp").is_file():
            return p
    return None


def _fsr4up_stamp():
    sha = FSR_FILES.get("amd_fidelityfx_upscaler_vk.dll", ("", 0, ""))[2]
    return FSR4UP_COMMIT + "\n" + sha + "\n"


def _fsr4fg_stamp():
    sha = FSR_FILES.get("amd_fidelityfx_framegeneration_vk.dll", ("", 0, ""))[2]
    return FSR4FG_COMMIT + "\n" + sha + "\n"


def _lib_ready(lib, stamp_text):
    if not lib.is_file():
        return False
    stamp = lib.with_name(lib.name + ".stamp")
    if stamp.is_file():
        try:
            return stamp.read_text(encoding="utf-8") == stamp_text
        except OSError:
            return False
    return True   # a library the player prepared by hand


def _fsr4_linux_ready(L):
    return _lib_ready(fsr_linux_library(L), _fsr4up_stamp())


def _fsr4fg_linux_ready(L):
    return _lib_ready(fsr_framegen_linux_library(L), _fsr4fg_stamp())


def _fsr_dll_override(L):
    """A player-provided FSR upscaler library in [upscale] fsr_dll; setup prepares none for it."""
    return ini_get(L.ini, "upscale", "fsr_dll").strip()


def _fsr_framegen_override(L):
    """A player-provided FSR frame-generation provider in [dlss] frame_gen_dll; setup prepares none for it."""
    return ini_get(L.ini, "dlss", "frame_gen_dll").strip()


def _fsr_component_names(table, upscale, framegen):
    """Files in table for the requested components, plus the licence when anything is needed."""
    names = []
    for n in table:
        low = n.lower()
        if "license" in low:
            continue
        if "framegeneration" in low:
            if framegen:
                names.append(n)
        elif upscale:
            names.append(n)
    if names:
        names += [n for n in table if "license" in n.lower()]
    return names


def _fsr_upscale_available(L):
    """The upscaler's files/library are ready independent of the current selection."""
    if _fsr_dll_override(L):
        return True
    if not IS_WIN:
        return _fsr4_linux_ready(L)
    d = fsr_dir(L)
    return all((d / n).is_file() for n in _fsr_component_names(FSR_FILES, True, False))


def _fsr_framegen_available(L):
    """The frame-generation provider's files/library are ready independent of the current selection."""
    if _fsr_framegen_override(L):
        return True
    if not IS_WIN:
        return _fsr4fg_linux_ready(L)
    d = fsr_dir(L)
    return all((d / n).is_file() for n in _fsr_component_names(FSR_FILES, False, True))


def _fsr_upscale_selected_ready(L):
    if not wants_fsr(L):
        return True
    # Unified fsr (and legacy fsr4) wants the FSR 4 provider beside the built-in FSR 3.1 fallback; the legacy
    # explicit fsr3 choice needs only the FSR 3.1 that is linked into the Linux runtime.
    if not IS_WIN and ini_get(L.ini, "dlss", "upscaler").lower() in ("fsr3",):
        return True    # FSR 3.1 upscaling is linked into the Linux runtime
    return _fsr_upscale_available(L)


def _fsr_framegen_selected_ready(L):
    if not wants_fsr_framegen(L):
        return True
    if not IS_WIN and ini_get(L.ini, "dlss", "frame_gen").lower() in ("fsr3", "3"):
        return True    # FSR 3 frame generation is linked into the Linux runtime
    return _fsr_framegen_available(L)


def fsr_ready(L):
    """True when every selected FSR feature has its files/library (or needs none)."""
    if not wants_fsr(L) and not wants_fsr_framegen(L):
        return _fsr_upscale_available(L) and _fsr_framegen_available(L)
    return _fsr_upscale_selected_ready(L) and _fsr_framegen_selected_ready(L)


def _run_fsr_build(cmd, r, what, timeout=1800, tag="fsr"):
    cmd = [str(c) for c in cmd]
    r.log(tag + ": " + " ".join(cmd))
    try:
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
                           timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as e:
        r.log("error: %s failed: %s" % (what, e))
        return False
    if p.stdout:
        for line in p.stdout.splitlines():
            r.log("  " + line)
    if p.returncode != 0:
        r.log("error: %s failed (exit code %d)" % (what, p.returncode))
        return False
    return True


def _fetch_fsr_file(name, dest, r, done0, total):
    import urllib.request
    path, size, sha = FSR_FILES[name]
    if dest.is_file() and sha256_file(dest) == sha:
        return True
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_name(dest.name + ".part")
    h, got = hashlib.sha256(), 0
    try:
        req = urllib.request.Request(FSR_URL + path, headers={"User-Agent": "aionios-setup"})
        with urllib.request.urlopen(req, timeout=60) as resp, open(tmp, "wb") as fo:
            while got <= size:   # never more than the file that is meant
                chunk = resp.read(1 << 20)
                if not chunk:
                    break
                fo.write(chunk)
                h.update(chunk)
                got += len(chunk)
                r.raw_progress(min(1.0, (done0 + got) / total),
                               "Downloading AMD FSR (%d of %d MB)" % ((done0 + got) >> 20, total >> 20))
        if got != size or h.hexdigest() != sha:
            tmp.unlink(missing_ok=True)
            r.log("error: AMD FSR could not be downloaded: %s does not match its checksum" % name)
            return False
        replace_file(tmp, dest)
        return True
    except OSError as e:
        tmp.unlink(missing_ok=True)
        r.log("error: AMD FSR could not be downloaded: %s" % e)
        return False


def _fsr_add_source_line(L, line):
    path = fsr_dir(L) / "SOURCE.txt"
    try:
        old = path.read_text(encoding="utf-8")
    except OSError:
        old = ""
    if line in old:
        return
    fsr_dir(L).mkdir(parents=True, exist_ok=True)
    path.write_text(old + ("" if not old or old.endswith("\n") else "\n") + line + "\n", encoding="utf-8")


def _fsr_library_magic_ok(tmp_lib, r, what):
    try:
        magic = tmp_lib.read_bytes()[:4]
    except OSError as e:
        r.log("error: %s produced no library: %s" % (what, e))
        return False
    if magic != b"\x7fELF":
        tmp_lib.unlink(missing_ok=True)
        r.log("error: %s did not produce an ELF library" % what)
        return False
    return True


def _build_fsr4up(L, r):
    """Build the native Linux FSR 4.1.2 upscaler library from AMD's v2.4.0 DLL with fsr4up-vk."""
    src = _fsr4up_source()
    if not src:
        r.log("error: AMD FSR 4 for Linux has no fsr4up-vk source (engine/fsr4up-vk or third_party/fsr4up-vk)")
        return False
    zig = Path(getattr(L, "zig", ""))
    if not zig.is_file():
        r.log("error: AMD FSR 4 for Linux needs the Zig compiler: run prepare with --fetch-zig first")
        return False
    work = L.data / "cache" / "fsr4-vk"
    gen = work / "gen"
    dll = work / "amd_fidelityfx_upscaler_vk.dll"
    lic = fsr_dir(L) / "amd_fidelityfx.license.md"
    total = FSR_FILES["amd_fidelityfx_upscaler_vk.dll"][1] + FSR_FILES["amd_fidelityfx.license.md"][1]
    r.log("fsr: preparing AMD FSR 4.1.2 upscaling for Linux from AMD's FidelityFX SDK %s (fsr4up-vk %s)"
          % (FSR_TAG, FSR4UP_COMMIT[:8]))
    if not _fetch_fsr_file("amd_fidelityfx_upscaler_vk.dll", dll, r, 0, total):
        return False
    if not _fetch_fsr_file("amd_fidelityfx.license.md", lic, r, FSR_FILES["amd_fidelityfx_upscaler_vk.dll"][1], total):
        return False
    shutil.rmtree(gen, ignore_errors=True)
    if not _run_fsr_build([sys.executable, "-I", src / "tools" / "setup.py", "--dll", dll, "--out", gen],
                          r, "reading AMD's FSR 4 upscaler shaders"):
        return False
    work.mkdir(parents=True, exist_ok=True)
    obj, asm_obj = work / "fsr4up.o", work / "assets.o"
    tmp_lib = work / (FSR_LINUX_SO + ".part")
    r.raw_progress(0.5, "Building AMD FSR 4 upscaling for Linux (about 25 s)")
    common = ["-target", FSR_LINUX_TARGET]
    if not _run_fsr_build([zig, "c++", *common, "-std=c++20", "-O2", "-fPIC", "-fvisibility=hidden",
                           "-ffp-contract=off", "-w", "-DNDEBUG",
                           "-I" + str(src / "third_party" / "amd-fidelityfx-api"), "-I" + str(gen),
                           "-isystem", str(src / "third_party" / "vulkan-headers" / "include"),
                           "-c", src / "src" / "fsr4up.cpp", "-o", obj], r, "compiling FSR 4 upscaling for Linux"):
        return False
    if not _run_fsr_build([zig, "cc", *common, "-c", src / "src" / "assets.S", "-Wa,-I," + str(gen), "-o", asm_obj],
                          r, "packing AMD's FSR 4 upscaler data"):
        return False
    if not _run_fsr_build([zig, "c++", *common, "-shared", obj, asm_obj, "-o", tmp_lib, "-lm", "-ldl"],
                          r, "linking FSR 4 upscaling for Linux"):
        return False
    if not _fsr_library_magic_ok(tmp_lib, r, "AMD FSR 4 upscaling build"):
        return False
    fsr_dir(L).mkdir(parents=True, exist_ok=True)
    os.replace(tmp_lib, fsr_linux_library(L))
    _fsr_add_source_line(L, "AMD FidelityFX SDK %s (MIT, see amd_fidelityfx.license.md): amd_fidelityfx_upscaler_vk.dll taken unmodified from %s" % (FSR_TAG, FSR_URL))
    _fsr_add_source_line(L, "FSR 4.1.2 Linux upscaler library built from fsr4up-vk (MIT) at commit %s: https://github.com/auz466/fsr4up-vk" % FSR4UP_COMMIT)
    fsr_linux_library(L).with_name(FSR_LINUX_SO + ".stamp").write_text(_fsr4up_stamp(), encoding="utf-8")
    return True


def _build_fsr4fg(L, r):
    """Build the native Linux FSR 4.0.2 frame-generation provider from AMD's v2.4.0 DLL with fsr4fg-vk."""
    src = _fsr4fg_source()
    if not src:
        r.log("error: AMD FSR 4 frame generation for Linux has no fsr4fg-vk source (engine/fsr4fg-vk or third_party/fsr4fg-vk)")
        return False
    zig = Path(getattr(L, "zig", ""))
    if not zig.is_file():
        r.log("error: AMD FSR 4 frame generation for Linux needs the Zig compiler: run prepare with --fetch-zig first")
        return False
    work = L.data / "cache" / "fsr4fg-vk"
    gen = work / "gen"
    dll = work / "amd_fidelityfx_framegeneration_vk.dll"
    lic = fsr_dir(L) / "amd_fidelityfx.license.md"
    dll_name = "amd_fidelityfx_framegeneration_vk.dll"
    lic_name = "amd_fidelityfx.license.md"
    total = FSR_FILES[dll_name][1] + FSR_FILES[lic_name][1]
    r.log("fsr: preparing AMD FSR 4 frame generation for Linux from AMD's FidelityFX SDK %s (fsr4fg-vk %s)"
          % (FSR_TAG, FSR4FG_COMMIT[:8]))
    if not _fetch_fsr_file(dll_name, dll, r, 0, total):
        return False
    if not _fetch_fsr_file(lic_name, lic, r, FSR_FILES[dll_name][1], total):
        return False
    shutil.rmtree(gen, ignore_errors=True)
    if not _run_fsr_build([sys.executable, "-I", src / "tools" / "setup.py", "--dll", dll, "--out", gen],
                          r, "reading AMD's frame-generation shaders"):
        return False
    work.mkdir(parents=True, exist_ok=True)
    obj, asm_obj = work / "fsr4fg.o", work / "assets.o"
    tmp_lib = work / (FSR_FRAMEGEN_LINUX_SO + ".part")
    r.raw_progress(0.5, "Building AMD FSR 4 frame generation for Linux (about 25 s)")
    common = ["-target", FSR_LINUX_TARGET]
    if not _run_fsr_build([zig, "c++", *common, "-std=c++20", "-O2", "-fPIC", "-fvisibility=hidden",
                           "-ffp-contract=off", "-w", "-DNDEBUG",
                           "-I" + str(src / "third_party" / "amd-fidelityfx-api"),
                           "-I" + str(gen),
                           "-isystem", str(src / "third_party" / "vulkan-headers" / "include"),
                           "-c", src / "src" / "fsr4fg.cpp", "-o", obj],
                          r, "compiling FSR 4 frame generation for Linux"):
        return False
    if not _run_fsr_build([zig, "cc", *common, "-c", src / "src" / "assets.S", "-Wa,-I," + str(gen), "-o", asm_obj],
                          r, "packing AMD's frame-generation data"):
        return False
    if not _run_fsr_build([zig, "c++", *common, "-shared", obj, asm_obj, "-o", tmp_lib, "-lm", "-ldl"],
                          r, "linking FSR 4 frame generation for Linux"):
        return False
    if not _fsr_library_magic_ok(tmp_lib, r, "AMD FSR 4 frame-generation build"):
        return False
    fsr_dir(L).mkdir(parents=True, exist_ok=True)
    os.replace(tmp_lib, fsr_framegen_linux_library(L))
    try:
        shutil.copy2(src / "THIRD_PARTY_NOTICES.md", fsr_dir(L) / "amd_fidelityfx_framegen.notices.md")
    except OSError:
        pass
    _fsr_add_source_line(L, "AMD FidelityFX SDK %s (MIT, see amd_fidelityfx.license.md): amd_fidelityfx_framegeneration_vk.dll taken unmodified from %s" % (FSR_TAG, FSR_URL))
    _fsr_add_source_line(L, "FSR 4.0.2 Linux frame generation library built from fsr4fg-vk (MIT) at commit %s: https://github.com/auz466/fsr4fg-vk" % FSR4FG_COMMIT)
    fsr_framegen_linux_library(L).with_name(FSR_FRAMEGEN_LINUX_SO + ".stamp").write_text(_fsr4fg_stamp(), encoding="utf-8")
    return True


def _ensure_fsr_linux(L, r):
    """Prepare the Linux FSR 4 upscaler and/or frame-generation libraries selected, independently."""
    ok = True
    up4 = wants_fsr4(L) and not _fsr_dll_override(L)
    fg4 = wants_fsr4_framegen(L) and not _fsr_framegen_override(L)
    if not up4 and not fg4:
        if wants_fsr(L) and not _fsr_dll_override(L):
            r.log("fsr: AMD FSR 3.1 upscaling is built into the Linux runtime; no files to download")
        elif wants_fsr(L) and _fsr_dll_override(L):
            r.log("fsr: [upscale] fsr_dll is set; using the configured FSR library and preparing none")
        if wants_fsr_framegen(L) and not _fsr_framegen_override(L):
            r.log("fsr: AMD FSR 3 frame generation is built into the Linux runtime; no files to download")
        elif wants_fsr_framegen(L) and _fsr_framegen_override(L):
            r.log("fsr: [dlss] frame_gen_dll is set; using the configured FSR frame-generation provider and preparing none")
        if not wants_fsr(L) and not wants_fsr_framegen(L):
            r.log("fsr: nothing selected; no files to download")
        return True
    if up4:
        if not _fsr4_linux_ready(L) and not _build_fsr4up(L, r):
            ok = False
    if fg4:
        if not _fsr4fg_linux_ready(L) and not _build_fsr4fg(L, r):
            ok = False
    return ok


def _fsr_needed_names(L, table=None):
    """Windows files needed by the current settings, respecting per-feature custom overrides.
    With nothing selected (manual fsr command, or the empty test config), all non-overridden files."""
    table = FSR_FILES if table is None else table
    up, fg = wants_fsr(L), wants_fsr_framegen(L)
    if not up and not fg:
        up = fg = True
    if _fsr_dll_override(L):
        up = False
    if _fsr_framegen_override(L):
        fg = False
    return _fsr_component_names(table, up, fg)


def ensure_fsr(L, r):
    """Fetch/prepare AMD's FSR files or Linux libraries for the selected features. True when ready."""
    if not IS_WIN:
        return _ensure_fsr_linux(L, r)
    if _fsr_dll_override(L) and _fsr_framegen_override(L):
        r.log("fsr: [upscale] fsr_dll and [dlss] frame_gen_dll are set; preparing none")
        return True
    d = fsr_dir(L)
    names = _fsr_needed_names(L)
    if not names:
        if _fsr_dll_override(L):
            r.log("fsr: [upscale] fsr_dll is set; using the configured FSR DLL and preparing none")
        elif _fsr_framegen_override(L):
            r.log("fsr: [dlss] frame_gen_dll is set; using the configured FSR frame-generation provider and preparing none")
        else:
            r.log("fsr: no files are needed")
        return True
    todo = [n for n in names if not (d / n).is_file() or sha256_file(d / n) != FSR_FILES[n][2]]
    if not todo:
        return True
    d.mkdir(parents=True, exist_ok=True)
    r.log("fsr: reading %d file(s) from AMD's FidelityFX SDK %s: %s" % (len(todo), FSR_TAG, FSR_URL))
    total, done = sum(FSR_FILES[n][1] for n in todo), 0
    for n in todo:
        if not _fetch_fsr_file(n, d / n, r, done, total):
            return False
        done += FSR_FILES[n][1]
    (d / "SOURCE.txt").write_text(
        "AMD FidelityFX SDK %s (MIT, see amd_fidelityfx.license.md): signed Vulkan DLLs taken unmodified from %s\n"
        % (FSR_TAG, FSR_URL), encoding="utf-8")
    r.raw_progress(1.0, "AMD FSR ready")
    return True


def ini_get(path, section, key, default=""):
    """One value from nxrt.ini (the last occurrence wins, like the runtime)."""
    val, cur = default, ""
    try:
        text = Path(path).read_text(encoding="utf-8")
    except OSError:
        return default
    for line in text.splitlines():
        s = line.strip()
        if s.startswith("[") and s.endswith("]"):
            cur = s[1:-1].strip().lower()
        elif "=" in s and not s.startswith(("#", ";")) and cur == section:
            k, v = s.split("=", 1)
            if k.strip().lower() == key:
                val = v.split(";")[0].split("#")[0].strip()
    return val


def wants_dlss(L):
    return (ini_get(L.ini, "dlss", "upscaler").lower() == "dlss"
            or ini_get(L.ini, "upscale", "mode").lower() in ("dlss", "dlaa"))


def wants_fsr(L):
    return ini_get(L.ini, "dlss", "upscaler").lower() in ("fsr3", "fsr4", "fsr")


def wants_fsr4(L):
    # fsr is the single FSR choice: prepare the FSR 4 provider it prefers (runtime falls back to FSR 3.1 on other cards).
    return ini_get(L.ini, "dlss", "upscaler").lower() in ("fsr", "fsr4")


def wants_fsr_framegen(L):
    return ini_get(L.ini, "dlss", "frame_gen").lower() in ("fsr", "fsr3", "fsr4", "3", "5")


def wants_fsr4_framegen(L):
    return ini_get(L.ini, "dlss", "frame_gen").lower() in ("fsr", "fsr4", "5")


def wants_framegen(L):
    return ini_get(L.ini, "dlss", "frame_gen").lower() in ("1", "dlss", "dlssg", "on", "4", "dynamic")


def cmd_dlss(a):
    L = Layout(a)
    r = Reporter(L.logs / "setup.log")
    return EXIT_OK if ensure_dlss(L, r) else EXIT_FAIL


def cmd_fsr(a):
    L = Layout(a)
    r = Reporter(L.logs / "setup.log")
    return EXIT_OK if ensure_fsr(L, r) else EXIT_FAIL


def update_tool():
    """self_update.py beside this file, by its path: the packaged Python does not look in the script's own folder."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("self_update", Path(__file__).with_name("self_update.py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def cmd_update_check(a):
    """One JSON object: is there a newer release? {"error": ...} when that could not be found out."""
    self_update = update_tool()
    try:
        out = self_update.check(Layout(a).app)
    except self_update.UpdateError as e:
        out = {"error": str(e)}
    print(json.dumps(out))
    return EXIT_FAIL if "error" in out else EXIT_OK


def cmd_update_fetch(a):
    """Gets a newer release ready in <app>/.aionios-update; the launcher puts it in place afterwards."""
    self_update = update_tool()
    L = Layout(a)
    r = Reporter(L.logs / "setup.log")
    try:
        version = self_update.fetch(L.app, r.raw_progress)
    except self_update.UpdateError as e:
        return r.fail(str(e))
    r.raw_progress(1.0, "Version %s is ready" % version if version else "This is the latest version")
    return EXIT_OK


IRIS_LIMIT = 16 * 1024 * 1024


def iris_package(source):
    """Read only the four v1 members. Never extract paths supplied by a ZIP."""
    import io
    import zipfile
    import zlib
    with Path(source).open("rb") as stream:
        raw = stream.read(IRIS_LIMIT + 1)
    if len(raw) > IRIS_LIMIT:
        raise ValueError("Iris package exceeds 16 MiB")
    names = {"mods/Iris/" + n for n in ("manifest.json", "Iris.dll", "README.md", "assets/iris.svg")}
    try:
        with zipfile.ZipFile(io.BytesIO(raw)) as z:
            files = [e for e in z.infolist() if not e.is_dir()]
            if len(files) != len(names) or {e.filename for e in files} != names:
                raise ValueError("choose the standalone Iris mod ZIP")
            if sum(e.file_size for e in files) > IRIS_LIMIT or z.getinfo("mods/Iris/manifest.json").file_size > 16384:
                raise ValueError("oversized Iris package")
            spec = json.loads(z.read("mods/Iris/manifest.json").decode("utf-8-sig"))
            required = {"schema": 1, "id": "Iris", "platform": "windows-x64", "library": "Iris.dll",
                        "entry": "IrisOpenV1", "interfaces": {"combat": 1, "canvas": 1, "input": 1}}
            if not isinstance(spec, dict) or any(json.dumps(spec.get(k), sort_keys=True) != json.dumps(v, sort_keys=True)
                                                 for k, v in required.items()):
                raise ValueError("incompatible Iris package (requires Windows x64, API v1)")
            dll = z.read("mods/Iris/Iris.dll")
            if not dll.startswith(b"MZ") or z.testzip() is not None:
                raise ValueError("invalid Iris package")
    except (zipfile.BadZipFile, RuntimeError, EOFError, zlib.error) as exc:
        raise ValueError("corrupt or unsupported Iris ZIP") from exc
    return raw, dll


def write_iris_file(data, relative, payload):
    import tempfile
    dest = data / relative
    if dest.resolve() != data.resolve() / relative:
        raise ValueError("linked Iris destination")
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=dest.parent, delete=False) as tmp:
        name = Path(tmp.name)
    try:
        name.write_bytes(payload)
        os.replace(name, dest)
    finally:
        name.unlink(missing_ok=True)
    return dest


def cmd_install_iris(a):
    try:
        raw, _ = iris_package(a.iris_zip)
        write_iris_file(Path(a.data).resolve(), "mods/Iris.zip", raw)
    except (OSError, ValueError) as exc:
        print("Iris installation failed:", exc, flush=True)
        return EXIT_FAIL
    print("Installed Iris.zip. Enable Iris combat analytics and restart to play.", flush=True)
    return EXIT_OK


def combat_environment(L, env):
    """Only opt-in combat v1, on a supported game. Keep history outside the replaceable ZIP."""
    for name in ("NXRT_COMBAT_PACKAGE", "NXRT_COMBAT_DATA", "NXRT_COMBAT_BUILD"):
        env.pop(name, None)
    if ini_get(L.ini, "xc3", "iris").lower() not in ("1", "on", "yes", "true"):
        return
    try:
        build = L.load_state().get("game", {}).get("key", {}).get("build_id")
        if build not in SUPPORTED:
            return
        package = L.data / "mods" / "Iris.zip"
        if package.resolve() != L.data.resolve() / "mods" / "Iris.zip" or not package.is_file():
            raise ValueError("missing or linked Iris package")
        _, dll = iris_package(package)
        path = write_iris_file(L.data, "cache/iris/" + hashlib.sha256(dll).hexdigest() + "/Iris.dll", dll)
    except (OSError, ValueError) as exc:
        print("Iris skipped:", exc, flush=True)
        return
    env["NXRT_COMBAT_PACKAGE"] = str(path)
    env["NXRT_COMBAT_DATA"] = str(L.data / "mods" / "Iris")
    env["NXRT_COMBAT_BUILD"] = build


def game_env(L, headless=False):
    env = dict(os.environ)
    env.update(GAME_ENV)
    for key in ("NXRT_COMBAT_PACKAGE", "NXRT_COMBAT_DATA", "NXRT_COMBAT_BUILD"):
        env.pop(key, None)
    env["NXRT_INI"] = str(L.ini)
    return env


def convert_mods(L, env, log, vault=False):
    """Models that mods bring for the Switch 1 version get this version's shaders before the game starts
    (tools/mods/model_convert.py: beside this file in a release, in tools/mods of a checkout). The runtime reads the
    results in place of the mod's files. Whatever goes wrong here, the game starts."""
    env.pop("NXRT_MODS_CONVERTED", None)
    env.pop("AIONIOS_HERO_MOTIONS", None)
    heroes = not vault and env.get("NXRT_XC3_HERO_LEADER", ini_get(L.ini, "xc3", "hero_leader")).lower() in (
        "true", "1", "on", "yes")
    mods = L.mods.is_dir() or L.mods_converted.is_dir()
    if not heroes and not mods:
        return
    try:
        import importlib.util
        here = Path(__file__).resolve().parent
        p = next(p for p in (here / "model_convert.py", here.parent / "mods" / "model_convert.py") if p.is_file())
        spec = importlib.util.spec_from_file_location("model_convert", p)
        tool = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(tool)
        if heroes:
            try:
                # model_convert puts its own directory first on the embedded interpreter's search path.
                import hero_motion
                directory = hero_motion.prepare(tool.Game(L.dlc), L.data / "cache" / "hero-motion", log)
                env["AIONIOS_HERO_MOTIONS"] = str(directory.resolve())
            except Exception as exc:
                log("Play as heroes: extra field actions unavailable (%s)" % exc)
        if mods and tool.prepare(L.mods, L.dlc, L.mods_converted, L.ini if L.ini.is_file() else None, PROGRAM_ID, log):
            env["NXRT_MODS_CONVERTED"] = str(L.mods_converted)
    except Exception as exc:
        log("mods: Switch 1 models could not be converted (%s: %s)" % (type(exc).__name__, exc))


def configure_ffmpeg(L, env, log):
    # An inherited search path must never bypass verification or the user's choice.
    env.pop("XC3_FFMPEG_DIR", None)
    if not IS_WIN:
        # The pinned FFmpeg hardware-decode build is Windows-only; Linux decodes films on the CPU (dav1d, libvpx).
        if ini_get(L.ini, "media", "hwdec").lower() in ("1", "on", "yes", "true"):
            log("Optional FFmpeg hardware decode is Windows-only: using CPU video decoding")
        return
    if ini_get(L.ini, "media", "hwdec").lower() not in ("1", "on", "yes", "true"):
        return
    try:
        # The embedded Python uses an isolated ._pth without the script directory.
        import importlib.util
        spec = importlib.util.spec_from_file_location("ffmpeg_cache", Path(__file__).with_name("ffmpeg_cache.py"))
        cache = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cache)
        directory = L.data / "cache" / "ffmpeg" / cache.BUILD
        cache.install(directory, log)
        env["XC3_FFMPEG_DIR"] = str(directory)
    except Exception as exc:
        log("Optional FFmpeg unavailable (%s). Using CPU video decoding." % exc)


def rebuild_code(L, a):
    """Patch, translate, compile and link again from the program already unpacked in the data folder: what a changed
    code patch needs. The .nup is not read and nothing is downloaded."""
    r = Reporter(L.logs / "setup.log")
    r.log("Aionios Native: building the game's code again for the mods' code patches")
    if not (proton_zig(L.zig) or L.zig).is_file():
        return r.fail("the compiler is not in %s: run the setup again" % L.zig_dir, EXIT_MISSING)
    jobs = a.jobs if getattr(a, "jobs", 0) > 0 else max(2, (os.cpu_count() or 4) - 1)
    state = L.load_state()
    complete = state.pop("complete", None)
    L.save_state(state)
    try:
        stage_patch(L, r, state)
        L.save_state(state)
        r.begin("lift")
        stage_lift(L, r, state, jobs)
        L.save_state(state)
        r.begin("compile")
        stage_compile(L, r, state, jobs)
        L.save_state(state)
        r.begin("link")
        stage_link(L, r, state)
    except (RuntimeError, IOError, OSError) as e:
        L.save_state(state)
        return r.fail(str(e))
    if complete is not None:
        state["complete"] = complete
    L.save_state(state)
    r.progress(1.0, "Ready to play", force=True)
    return EXIT_OK


def cmd_play(a):
    """Plays until the player quits. Restart in the F1 menu ends the game with RESTART_CODE; everything before a start is
    then done again, so what was changed meanwhile (settings, mods, an upscaler's files) counts as after any other start."""
    left = a.seconds            # how long the game may run in all (tests); 0: no limit
    while True:
        rc, started = play_once(a, left)
        if rc != RESTART_CODE:
            return rc
        if a.seconds > 0:
            left -= time.monotonic() - started
            if left <= 0:
                return EXIT_OK
        print("restarting the game", flush=True)


# The graphics driver gave up on the game ("device lost"): the picture is gone while the game may run on, so nothing but the log says it.
# The runtime writes what the card was doing beside its program; the next loss would write over it and the logs go after 20 runs, so what is
# known about a loss is kept in a folder of its own, for a bug report and for whoever looks for the cause.
DEVICE_LOST = "VK_ERROR_DEVICE_LOST observed at"
LOSSES_KEPT = 10


def keep_device_loss(L, log, since):
    """When `log` tells of a lost device: the folder its log, settings and the card's own data were copied to, else None."""
    try:
        with open(log, encoding="utf-8", errors="replace") as f:
            if not any(DEVICE_LOST in line for line in f):
                return None
        to = L.data / "device-lost" / log.stem.replace("play-", "")
        to.mkdir(parents=True, exist_ok=True)
        found = [log, L.ini, L.data / "controls.ini"]
        found += [f for f in L.bin.glob("xc3_boot_devicelost.*") if f.stat().st_mtime >= since - 2]    # not an older loss's
        for f in found:
            if f.is_file():
                shutil.copy2(f, to / f.name)
        for old in sorted(d for d in to.parent.iterdir() if d.is_dir())[:-LOSSES_KEPT]:
            shutil.rmtree(old, ignore_errors=True)
    except OSError as e:
        print("the graphics device was lost, but keeping what is known about it failed: %s" % e.__class__.__name__, flush=True)
        return None
    print("the graphics device was lost: log, settings and the card's data are kept in %s" % to, flush=True)
    return to


# A driver or a DLL can end the game with an instruction no handler in the game gets to see (exit code 0xc0000409 and its like).
# Windows notes in its event log which file did it: read that note, so the log and a bug report name it.
STOP_REASONS = {2: "a damaged stack (buffer overrun)", 3: "a damaged list", 5: "an invalid argument", 7: "its own abort()",
                10: "a guarded call check", 13: "a damaged list of exception handlers"}


def windows_version(text):
    """"32.0.32029.2010" as "32.0 build 32029.2010": a bug report drops a line that holds four short numbers with dots."""
    parts = text.split(".")
    return "%s.%s build %s.%s" % tuple(parts) if len(parts) == 4 and all(p.isdigit() for p in parts) else "?"


def read_windows_note(text, pid):
    """What Windows' event log says about process `pid`, from wevtutil's XML: (line, its report's id), or None.
    File names, versions and numbers only: the folders in it say who the player is."""
    import xml.etree.ElementTree as ET
    ns = "{http://schemas.microsoft.com/win/2004/08/events/event}"
    for event in ET.fromstring("<e>" + text + "</e>").iter(ns + "Event"):
        v = [(d.text or "").strip() for d in event.iter(ns + "Data")]       # Windows 10 gives no names: the order is the same
        if len(v) < 13 or not re.fullmatch(r"(0x)?[0-9a-fA-F]+", v[8]) or int(v[8], 16) != pid:
            continue
        module = re.sub(r"[^\w.+-]", "_", re.split(r"[\\/]", v[3])[-1])[:80]
        if re.fullmatch(r"[0-9a-fA-F]{1,16}", v[6]) and re.fullmatch(r"[0-9a-fA-F]{1,16}", v[7]):
            return "Windows names the file that failed: %s (version %s), exception 0x%08x at offset 0x%x" % (
                module, windows_version(v[4]), int(v[6], 16), int(v[7], 16)), v[12]
    return None


def read_windows_reason(text, report):
    """Why the file stopped the process (the number given to the instruction), from the second note, or None."""
    import xml.etree.ElementTree as ET
    ns = "{http://schemas.microsoft.com/win/2004/08/events/event}"
    for event in ET.fromstring("<e>" + text + "</e>").iter(ns + "Event"):
        v = [(d.text or "").strip() for d in event.iter(ns + "Data")]       # 5 to 14: P1 to P10 of the report, 19: its id
        if len(v) > 19 and report and v[19] == report and v[12].lower() == "c0000409" and re.fullmatch(r"[0-9a-fA-F]{1,16}", v[13]):
            code = int(v[13], 16)
            return "the reason it gave: %d, %s" % (code, STOP_REASONS.get(code, "not one we have a name for"))
    return None


def windows_notes(rc, pid, wait=8.0):
    """Lines about an end that passed the game's own crash report, from Windows' event log (local, nothing is sent). Windows writes
    its first note as the process goes and the second a few seconds later."""
    if not IS_WIN or rc < 0xC0000000 or rc == 0xC000013A or linux_wine():       # 0xC000013A: its console was closed
        return []

    def query(provider, number):
        q = "*[System[Provider[@Name='%s'] and EventID=%d and TimeCreated[timediff(@SystemTime) <= 60000]]]" % (provider, number)
        p = subprocess.run(["wevtutil", "qe", "Application", "/q:" + q, "/f:xml", "/rd:true", "/c:10"], capture_output=True, timeout=10,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        return p.stdout.decode("utf-8", "replace")

    lines, until = [], time.monotonic() + wait
    try:
        while True:
            if not lines:
                note = read_windows_note(query("Application Error", 1000), pid)
                if note:
                    lines.append(note[0])
                    if rc != 0xC0000409:
                        break
            if lines:
                reason = read_windows_reason(query("Windows Error Reporting", 1001), note[1])
                if reason:
                    lines.append(reason)
                    break
            if time.monotonic() >= until:
                break
            time.sleep(0.4)
    except (OSError, ValueError, SyntaxError, subprocess.SubprocessError) as e:      # SyntaxError: XML that cannot be read
        lines.append("Windows' event log could not be read (%s)" % e.__class__.__name__)
    return lines or ["Windows' event log has no note about it"]


def play_once(a, seconds):
    """One start of the game: its exit code (or the setup's, when it could not start) and when it began."""
    L = Layout(a)
    if not L.exe.is_file() or not L.ini.is_file():
        print("error: the game is not built yet: run setup first", flush=True)
        return EXIT_MISSING, 0.0
    L.logs.mkdir(parents=True, exist_ok=True)
    # A release unpacked over this folder by hand, with no setup run after it: the build in <data> is still the old
    # release's, and the game would start with the old runtime. RecompLauncher runs the setup itself after an update
    # it installs; a copied-over folder (its Developer tools, or no launcher at all) gets it here. Only what the new
    # release changed is built again. Nothing is downloaded: without the compiler, or with neither the .nup nor the files
    # unpacked from it, this stops and says so.
    if L.load_state().get("complete") != recipe_key(L):
        print("this release is newer than the build: building again before the game starts", flush=True)
        a.game, a.force, a.fetch_zig = None, False, False
        if cmd_prepare(a) != EXIT_OK:
            print("error: the game needs a new build for this release: run the setup again", flush=True)
            return EXIT_MISSING, 0.0
    # A data folder whose nxrt.ini a launcher made before the setup ran (ensure_ini): mended here too, since a finished
    # build does not run the setup's stages again.
    ensure_ini(L, Reporter(L.logs / "setup.log").log)
    # A mod with a code patch was added, removed, switched or changed since the build: the game's code is translated
    # and compiled again with it before the game starts (the changed parts only; about a minute).
    state = L.load_state()
    if patches_changed(L, state):
        print("the mods' code patches changed: building the game's code again before it starts", flush=True)
        if rebuild_code(L, a) != EXIT_OK:
            print("error: the game could not be built with the mods' code patches (see logs/setup.log)", flush=True)
            return EXIT_FAIL, 0.0
    if state.get("complete") == recipe_key(L) and not L.done_marker.is_file():
        try:
            publish_prepare_done(L, state)
        except (OSError, RuntimeError) as e:
            print("warning: could not write prepare.done: %s" % e, flush=True)
    # DLSS chosen (in the launcher, or in the F1 page last time) but NVIDIA's DLLs not here yet: fetch them first. On failure
    # the runtime says so in its log and upscales with the built-in temporal upscaler instead.
    if (wants_dlss(L) or wants_framegen(L)) and not dlss_ready(L):
        ensure_dlss(L, Reporter(L.logs / "setup.log"))
    if (wants_fsr(L) or wants_fsr_framegen(L)) and not fsr_ready(L):
        ensure_fsr(L, Reporter(L.logs / "setup.log"))
    # Do not overwrite the failed launch if restarted in the same second.
    stamp = int(time.time())
    log = L.logs / ("play-%s.log" % time.strftime("%Y%m%d-%H%M%S", time.localtime(stamp)))
    while os.path.lexists(log):
        stamp += 1
        log = L.logs / ("play-%s.log" % time.strftime("%Y%m%d-%H%M%S", time.localtime(stamp)))
    argv = [str(L.exe), "--exefs", str(L.code_exefs()), "--link", "host", "--gfx", "headless" if a.headless else "window",
            "--log", str(log)]
    env = game_env(L, a.headless)
    env["NXRT_PLAY_RESTART_CODE"] = str(RESTART_CODE)
    # Pin the two launch names before the game starts, even if another instance starts later.
    previous = []
    for path in L.logs.glob("play-*.log"):
        if re.fullmatch(r"play-[0-9]{8}-[0-9]{6}\.log", path.name):
            try:
                previous.append((path.lstat().st_mtime_ns, path.name))
            except OSError:
                pass
    env["AIONIOS_LOG_NOW"] = log.name
    env["AIONIOS_LOG_PREV"] = max(previous)[1] if previous else ""
    env["AIONIOS_REPORT_PYTHON"] = str(L.python.resolve())
    env["AIONIOS_REPORT_HELPER"] = str(Path(__file__).with_name("game_report.py").resolve())
    if not a.vault:
        combat_environment(L, env)
    configure_ffmpeg(L, env, Reporter(L.logs / "setup.log").log)
    convert_mods(L, env, Reporter(L.logs / "setup.log").log, vault=a.vault)
    if not a.no_shaders:
        # A shader the game builds at run time is in no archive, so the runtime meets it untranslated. It runs this
        # command in the background when that happens and links the shader's program as soon as the result is there.
        cmd = [str(L.python), str(Path(__file__).resolve()), "shaders", "--data", str(L.data), "--app", str(L.app),
               "--jobs", "2"]
        for opt in ("python", "harness", "spirv_val", "shader_tools"):
            if getattr(a, opt, None):
                cmd += ["--" + opt.replace("_", "-"), str(getattr(a, opt))]
        env["NXRT_NVN_TRANSLATE_CMD"] = subprocess.list2cmdline(cmd)
    if a.vault:
        # The standalone Heroes' Vault: the runtime starts the Vault's own menu and keeps its saves in <save_dir>-vault.
        env["NXRT_XC3_VAULT"] = "1"
        env["NXRT_XC3_IRIS"] = "0"  # Vault has no combat package. Leave the main game preference intact.
    print("starting %s%s (log %s)" % (L.exe.name, " as the standalone Heroes' Vault" if a.vault else "", log), flush=True)
    started, wall = time.monotonic(), time.time()
    p = subprocess.Popen(argv, cwd=str(L.data), env=env)
    try:
        rc = p.wait(timeout=seconds if seconds > 0 else None)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()
        rc = 0
    # A native signal may bypass the game's crash handler. Record it while the launcher survives.
    if rc not in (0, RESTART_CODE) and log.is_file() and not log.is_symlink():
        try:
            reason = "signal %d" % -rc if rc < 0 and os.name == "posix" else "exit code %d (0x%08x)" % (rc, rc & 0xffffffff)
            with log.open("ab") as stream:
                stream.write(("\nlauncher: game process ended with " + reason + "\n").encode())
                stream.flush()
                for line in windows_notes(rc, p.pid):
                    stream.write(("launcher: " + line + "\n").encode("utf-8", "replace"))
                    print(line, flush=True)
        except OSError:
            pass
    keep_device_loss(L, log, wall)
    # Logs are kept for the last 20 runs.
    runs = sorted(L.logs.glob("play-*.log"))
    for old in runs[:-20]:
        try:
            old.unlink()
        except OSError:
            pass
    if not a.no_shaders:
        cmd_shaders(a)
    return rc, started


def cmd_status(a):
    L = Layout(a)
    state = L.load_state()
    out = {
        "data": str(L.data),
        "built": state.get("complete") == recipe_key(L) and L.exe.is_file(),
        "game": state.get("game", {}).get("path"),
        "exe": L.exe.is_file(),
        "patches_changed": L.exe.is_file() and patches_changed(L, state),     # the next start builds the game's code again
        "shaders": sum(1 for _ in L.spirv.glob("*.spv")) if L.spirv.is_dir() else 0,
        "missing_tools": check_tools(L),
        "dlss": dlss_ready(L),
        "fsr": _fsr_upscale_available(L),
        "fsr3": True if not IS_WIN else _fsr_upscale_available(L),
        "frame_gen_fsr3": True if not IS_WIN else _fsr_framegen_available(L),
        "frame_gen_fsr4": _fsr_framegen_available(L),
    }
    print(json.dumps(out))
    return EXIT_OK


# ---- bug reports ----------------------------------------------------------------------------------------------------
# A recompiled game cannot be frozen and thawed like an emulated one (its threads live in host stacks and its graphics
# objects in the driver), so what travels instead is everything needed to stand in the same place again: the saves, the
# settings, the last runs' logs, crash and freeze reports, and what F8 marked in the game (a screenshot and every
# thread's state). `report` packs that into one zip; `load-report` puts a zip's saves and settings into a data folder.

REPORT_TEXT = (".log", ".txt", ".ini", ".json")


def _scrub(text, L):
    """The install folder and the Windows profile name say who made the report; neither helps find a bug."""
    subs = [(str(L.data), "<data>"), (str(L.app), "<app>")]
    home = os.environ.get("USERPROFILE") or os.environ.get("HOME") or ""
    if home:
        subs.append((home, "<home>"))
    user = os.environ.get("USERNAME") or os.environ.get("USER") or ""
    for old, new in subs:
        for form in {old, old.replace("\\", "/"), old.replace("\\", "\\\\")}:
            if len(form) > 3:
                text = re.sub(re.escape(form), lambda m: new, text, flags=re.I)
    if len(user) > 2:
        text = re.sub(r"(?i)(\\\\?|/)Users(\\\\?|/)" + re.escape(user), r"\1Users\2<user>", text)
    return text


def machine_lines():
    """What the machine is, for a report about speed: the logs name the GPU but not the processor, its clock or the power plan."""
    out = []
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as k:
            out.append("processor: %s, %d logical, %s MHz nominal" % (winreg.QueryValueEx(k, "ProcessorNameString")[0].strip(), os.cpu_count() or 0,
                                                                       winreg.QueryValueEx(k, "~MHz")[0]))
    except (ImportError, OSError):
        out.append("processor: ? (%d logical)" % (os.cpu_count() or 0))
    try:
        import ctypes

        class MS(ctypes.Structure):
            _fields_ = [("n", ctypes.c_ulong), ("load", ctypes.c_ulong)] + [(x, ctypes.c_ulonglong) for x in "abcdefg"]
        m = MS()
        m.n = ctypes.sizeof(MS)
        ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
        out.append("memory: %.0f GB, %.0f GB free" % (m.a / 2**30, m.b / 2**30))
    except (ImportError, AttributeError, OSError):
        pass
    try:
        p = subprocess.run(["powercfg", "/getactivescheme"], capture_output=True, text=True, timeout=10,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        m = re.search(r"\(([^)]*)\)\s*$", p.stdout.strip())
        if m:
            out.append("power plan: " + m.group(1))
    except (OSError, subprocess.SubprocessError):
        pass
    # One thread, a fixed amount of work, best of three: the same number on two machines compares their single-thread speed as this
    # setup sees it.
    best = None
    for _ in range(3):
        t = time.perf_counter()
        x = 0
        for i in range(2000000):
            x = (x * 31 + i) & 0xFFFFFFFF
        dt = time.perf_counter() - t
        best = dt if best is None else min(best, dt)
    out.append("single-thread check: %.0f ms" % (best * 1000))
    return out


def cmd_report(a):
    import zipfile
    L = Layout(a)
    out_dir = L.data / "reports"
    out_dir.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y%m%d-%H%M%S")
    out = Path(a.out) if a.out else out_dir / ("Aionios-report-%s.zip" % stamp)
    files = []                                      # (path on disk, name in the zip)
    if L.logs.is_dir():
        for f in sorted(L.logs.glob("play-*.log"))[-3:]:
            files.append((f, "logs/" + f.name))
        if (L.logs / "setup.log").is_file():
            files.append((L.logs / "setup.log", "logs/setup.log"))
    for d in (L.data, L.bin):                       # crash, freeze and device-lost reports the runtime wrote
        for f in sorted(d.glob("xc3_boot_*.txt")):
            files.append((f, "reports/" + f.name))
    losses = L.data / "device-lost"
    if losses.is_dir():                             # the last lost graphics devices, each with its own log
        for d in sorted(x for x in losses.iterdir() if x.is_dir())[-3:]:
            files += [(f, "device-lost/%s/%s" % (d.name, f.name)) for f in sorted(d.iterdir()) if f.is_file()]
    for name in ("nxrt.ini", "controls.ini"):
        if (L.data / name).is_file():
            files.append((L.data / name, "settings/" + name))
    if L.save.is_dir():
        for f in sorted(L.save.rglob("*")):
            rel = f.relative_to(L.save)
            if f.is_file() and not rel.parts[0].startswith("backup-"):
                files.append((f, "save/" + rel.as_posix()))
    marks = out_dir / "marks"
    if marks.is_dir():
        # the last dozen F8 marks (a picture and a text each); the raw HDR picture (.pfm, 44 MB a mark) stays out
        for f in sorted(x for x in marks.iterdir() if x.suffix.lower() in (".png", ".txt"))[-36:]:
            if f.is_file():
                files.append((f, "marks/" + f.name))
    # The shader combinations this game met and the shipped list lacks: they can join it for everyone (docs/BUG-REPORTS.md).
    combos, combos_name = b"", ""
    try:
        tool = pipeline_tool()
        combos, combos_name = tool.not_in_seed(L.data / "pipeline_keys.bin"), tool.REPORT_NAME
    except Exception:
        pass                                        # no list yet, or one of another layout: the report goes without it
    version = "?"
    try:
        version = (L.app / "version.txt").read_text(encoding="ascii").strip() or "?"
    except (OSError, ValueError):
        pass
    state = L.load_state()
    info = ["Aionios Native bug report", "made: " + time.strftime("%Y-%m-%d %H:%M:%S"), "version: %s" % version,
            "game build: %s" % state.get("game", {}).get("key", {}).get("build_id", "?"),
            "cpu level: %s" % state.get("cpu", "?")] + machine_lines() + ["", "what is inside:"]
    info += ["  " + n for _, n in files]
    if combos:
        info += ["  " + combos_name, "", "about %s: shader combinations your game met that the shipped list lacks." % combos_name,
                 "They may be added to that list, so other players do not freeze there. Hashes and drawing settings only,",
                 "nothing about you or your PC. To keep them out, delete that file from the zip."]
    if a.note:
        info += ["", "note from the player:", a.note]
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        z.writestr("report.txt", "\n".join(info) + "\n")
        if combos:
            z.writestr(combos_name, combos)
        for f, name in files:
            try:
                if f.suffix.lower() in REPORT_TEXT:
                    z.writestr(name, _scrub(f.read_text(encoding="utf-8", errors="replace"), L))
                else:
                    z.write(f, name)
            except OSError as e:
                z.writestr(name + ".missing.txt", "could not be read: %s\n" % e.__class__.__name__)
    print("report: %s (%d files, %.1f MB)" % (out, len(files) + bool(combos), out.stat().st_size / 1e6), flush=True)
    return EXIT_OK


def cmd_load_report(a):
    """Puts a report's saves and settings into this data folder; what was there goes to reports/before-<time>."""
    import zipfile
    L = Layout(a)
    if not zipfile.is_zipfile(a.zip):
        print("error: not a zip file: %s" % a.zip, flush=True)
        return EXIT_INPUT
    keep = L.data / "reports" / ("before-%s" % time.strftime("%Y%m%d-%H%M%S"))
    keep.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(a.zip) as z:
        names = [n for n in z.namelist() if not n.endswith("/")]
        if "report.txt" not in names:
            print("error: not an Aionios Native bug report (no report.txt)", flush=True)
            return EXIT_INPUT
        if L.save.is_dir():
            shutil.move(str(L.save), str(keep / "save"))
        n_save = n_set = 0
        for n in names:
            parts = Path(n).parts
            if ".." in parts or Path(n).is_absolute():
                continue
            if parts[0] == "save":
                dst = L.save.joinpath(*parts[1:])
                n_save += 1
            elif parts[0] == "settings" and len(parts) == 2 and parts[1] in ("nxrt.ini", "controls.ini") and not a.keep_settings:
                dst = L.data / parts[1]
                if dst.is_file():
                    shutil.copy2(dst, keep / parts[1])
                n_set += 1
            else:
                continue
            dst.parent.mkdir(parents=True, exist_ok=True)
            data = z.read(n)
            if parts[0] == "settings":              # the report's <data>/<app> placeholders become this install's folders
                data = data.decode("utf-8", "replace").replace("<data>", str(L.data)).replace("<app>", str(L.app)).encode("utf-8")
            dst.write_bytes(data)
        print(z.read("report.txt").decode("utf-8", "replace"), flush=True)
    print("loaded: %d save file(s), %d settings file(s); what was here is in %s" % (n_save, n_set, keep), flush=True)
    return EXIT_OK



def cmd_emit_env(a):
    for k in sorted(GAME_ENV):
        print("%s=%s" % (k, GAME_ENV[k]))
    return EXIT_OK


def main(argv=None):
    ap = argparse.ArgumentParser(description="Aionios Native setup engine")
    sub = ap.add_subparsers(dest="cmd", required=True)

    def common(p):
        p.add_argument("--data", required=True, help="the folder everything built goes into")
        p.add_argument("--app", help="the unpacked release (default: the folder above engine/)")
        p.add_argument("--jobs", type=int, default=0)
        for opt in ("python", "zig", "harness", "spirv-val", "runtime", "sites", "stub", "include", "shader-tools",
                    "nxrecomp"):
            p.add_argument("--" + opt, help="developer override: where this tool is")

    p = sub.add_parser("install-iris")
    common(p)
    p.add_argument("--iris-zip", required=True)
    p = sub.add_parser("prepare")
    p.add_argument("--iris-zip", help="optional trusted Iris ZIP from RecompLauncher")
    common(p)
    p.add_argument("--game", help="the .nup (remembered after the first run)")
    p.add_argument("--force", action="store_true", help="rebuild even when everything is current")
    p.add_argument("--fetch-zig", action="store_true",
                   help="allow downloading the Zig compiler from ziglang.org when it is not on this PC yet")
    p = sub.add_parser("play")
    common(p)
    p.add_argument("--headless", action="store_true")
    p.add_argument("--seconds", type=int, default=0)
    p.add_argument("--no-shaders", action="store_true", help="skip translating the dumped shaders afterwards")
    p.add_argument("--vault", action="store_true", help="start the standalone Heroes' Vault instead of the game")
    p = sub.add_parser("shaders")
    common(p)
    p = sub.add_parser("status")
    common(p)
    p = sub.add_parser("dlss", help="download NVIDIA's DLSS DLLs (from NVIDIA's own release) into the data folder")
    common(p)
    p = sub.add_parser("fsr", help="prepare AMD's FSR files (Windows DLLs, or the Linux FSR 4 library) in the data folder")
    common(p)
    p = sub.add_parser("update-check", help="ask GitHub whether there is a newer release")
    common(p)
    p = sub.add_parser("update-fetch", help="download and check a newer release; the launcher puts it in place")
    common(p)
    p = sub.add_parser("report", help="pack saves, settings, logs and F8 marks into one zip for a bug report")
    common(p)
    p.add_argument("--out", help="the zip to write (default: <data>/reports/Aionios-report-<time>.zip)")
    p.add_argument("--note", default="", help="what went wrong, in the player's words")
    p = sub.add_parser("load-report", help="put a bug report's saves and settings into this data folder")
    common(p)
    p.add_argument("zip")
    p.add_argument("--keep-settings", action="store_true", help="take the saves only")
    sub.add_parser("emit-env")
    # RecompLauncher passes --game={input:game} as one argument; argparse already accepts that form.
    a = ap.parse_args(argv)
    return {"install-iris": cmd_install_iris, "prepare": cmd_prepare, "play": cmd_play, "shaders": cmd_shaders, "status": cmd_status,
            "dlss": cmd_dlss, "fsr": cmd_fsr, "emit-env": cmd_emit_env, "report": cmd_report, "load-report": cmd_load_report,
            "update-check": cmd_update_check, "update-fetch": cmd_update_fetch}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
