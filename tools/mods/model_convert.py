#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes model mods for the Switch 1 version of Xenoblade Chronicles 3 usable with the Switch 2 Edition.

A model is a pair of files, <name>.wimdo and <name>.wismt. The second one carries the model's compiled shaders, and
those are for the console's graphics chip: a Switch 1 file has Maxwell code, the Switch 2 Edition's has Ampere code. A
model from a Switch 1 mod therefore loads and then draws nothing. Everything else in the pair (the shape, the bones, the
materials, the textures) has the same layout in both versions, and so do the lists of shaders: mods are exported from the
game's own model and keep them. So the converted model is the mod's with one part exchanged: the shaders come from the
player's own copy of the game, from the model with the same path (or, for a mod that puts one outfit in another's place,
from the model whose shader list and materials fit).

The setup runs this before the game starts (`convert_mods` in xc3_setup.py). The mod's folder is not touched: the
results go to <data>/cache/mods/<mod>/<path>, which the runtime reads in place of the mod's files ([mods] converted, see
fs_romfs.cpp). A file of zero bytes there says that a file cannot be used, and the game's own stays.

It also says in the log what else a mod holds that may not do what its player expects: files this version of the game
does not have, and data tables (.bdat) with less in them than the game's own, which are for an older version.

    python tools/mods/model_convert.py --mods <data>/mods --dlc <data>/cache/game/dlc --out <folder> [--ini nxrt.ini]

File layouts: https://github.com/ScanMountGoat/xc3_lib (MIT) describes them; nothing of it is used here.
"""
import argparse
import configparser
import json
import os
import re
import struct
import sys
import zlib
from pathlib import Path

# The embedded Python in a release does not put the script's folder on sys.path.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import arh_index  # noqa: E402

MANIFEST = "manifest.json"
MAXWELL = 0x12345678    # first word of a Switch 1 shader; the Switch 2's start with 0x..0c0481
PAGE = 0x1000
XBC1_HEADER = 0x30
FAMILY = 0x00FFFFFFFFFFE000     # title ids: see is_this_games_id in fs_romfs.cpp

VERTEX, SHADER, LOW_TEXTURES = 0, 1, 2      # stream entry types


class ModelError(Exception):
    """Why a model cannot be converted, in words for the player."""


def u32(b, at, n=1):
    r = struct.unpack_from("<%dI" % n, b, at)
    return r if n > 1 else r[0]


def align(n, a):
    return -(-n // a) * a


# ---- xbc1 records ----------------------------------------------------------------------------------------------------

def unpack_xbc1(b, at=0):
    """(content, name) of the xbc1 record at `at`."""
    if b[at:at + 4] != b"xbc1":
        raise ModelError("a compressed part has no header")
    kind, size, packed = u32(b, at + 4, 3)
    raw = b[at + XBC1_HEADER:at + XBC1_HEADER + packed]
    if len(raw) != packed:
        raise ModelError("the file is cut short")
    if kind == 0:
        out = raw
    elif kind == 1:
        out = zlib.decompress(raw)
    elif kind == 3:
        import zstandard
        out = zstandard.ZstdDecompressor().decompress(raw, max_output_size=size)
    else:
        raise ModelError("unknown compression %d" % kind)
    if len(out) != size:
        raise ModelError("a compressed part has the wrong size")
    return out, b[at + 0x14:at + XBC1_HEADER]


def pack_xbc1(content, name):
    """A record as the Switch 2 Edition's own (zstd; the game reads zlib as well), padded to 16 bytes."""
    try:
        import zstandard
        kind, raw = 3, zstandard.ZstdCompressor(level=6).compress(content)
    except ImportError:
        kind, raw = 1, zlib.compress(content)
    out = struct.pack("<4sIIII", b"xbc1", kind, len(content), len(raw), 0) + name.ljust(28, b"\0")[:28] + raw
    return out + bytes(-len(out) % 16)


# ---- the two files of a model ----------------------------------------------------------------------------------------

class Model:
    """The parts of a .wismt this needs. `head` is the streaming header, which the .wimdo repeats byte for byte."""

    def __init__(self, wismt):
        if wismt[:4] != b"DRSM" or len(wismt) < 0x60:
            raise ModelError("not a model file")
        self.data = wismt
        _, _, self.at = u32(wismt, 4, 3)
        tag, self.flags, entries, entries_at, streams, streams_at = u32(wismt, self.at, 6)
        if tag != 4097 or not streams:
            raise ModelError("an unknown kind of model file")
        self.entries_at, self.streams_at = entries_at, streams_at
        self.entries = [struct.unpack_from("<IIHHII", wismt, self.at + entries_at + 20 * i) for i in range(entries)]
        self.streams = [u32(wismt, self.at + streams_at + 12 * i, 3) for i in range(streams)]
        self.head = wismt[self.at:self.streams[0][2]]
        self.first, self.first_name = unpack_xbc1(wismt, self.streams[0][2])
        self.shaders = Shaders(self.part(SHADER))

    def part(self, kind):
        for off, size, _, k, _, _ in self.entries:
            if k == kind:
                return self.first[off:off + size]
        raise ModelError("the model has no part of kind %d" % kind)

    def with_shaders(self, spch):
        """(wismt, head) with the shader part exchanged."""
        order = sorted((i for i, e in enumerate(self.entries) if e[3] in (VERTEX, SHADER, LOW_TEXTURES)),
                       key=lambda i: self.entries[i][0])
        first, entries = bytearray(), list(self.entries)
        for i in order:
            off, size, base, kind, a, b = self.entries[i]
            part = spch if kind == SHADER else self.first[off:off + size]
            first += bytes(-len(first) % PAGE)
            entries[i] = (len(first), len(part), base, kind, a, b)
            first += part
        first += bytes(-len(first) % PAGE)
        record = pack_xbc1(bytes(first), self.first_name)
        head = bytearray(self.head)
        for i, e in enumerate(entries):
            struct.pack_into("<IIHHII", head, self.entries_at + 20 * i, *e)
        start = self.streams[0][2]
        body = bytearray(record)
        struct.pack_into("<III", head, self.streams_at, len(record), len(first), start)
        for i, (packed, size, off) in enumerate(self.streams[1:], 1):
            struct.pack_into("<III", head, self.streams_at + 12 * i, packed, size, start + len(body))
            body += self.data[off:off + packed]
            body += bytes(-len(body) % 16)
        return self.data[:self.at] + bytes(head) + bytes(body), bytes(head)


class Shaders:
    """A model's shader part (spch): which chip it is for, and what each shader takes in."""

    def __init__(self, b):
        self.raw = b
        if b[:4] != b"HCPS":
            raise ModelError("the model's shader part is unknown")
        _, list_at, count, _, _, slct_at, _, code_at, code_len = u32(b, 4, 9)
        self.switch1 = code_len >= 4 and u32(b, code_at) == MAXWELL
        self.techniques = [self._technique(slct_at + u32(b, list_at + 8 * i)) for i in range(count)]

    def _text(self, at):
        return self.raw[at:self.raw.index(b"\0", at)].decode("utf-8", "replace")

    def _technique(self, at):
        b = self.raw
        if b[at:at + 4] != b"SLCT":
            raise ModelError("the model's shader list is damaged")
        out = []
        programs, programs_at = u32(b, at + 4 + 12, 2)
        for j in range(programs):
            n = at + u32(b, at + programs_at + 8 * j)
            buffers, _, buffers_at, _, _, _, _, _, samplers, _, samplers_at, _ = struct.unpack_from("<HHIIHHIIHHII", b, n + 32)
            attributes, attributes_at = u32(b, n + 32 + 48, 2)
            p = {"attributes": {}, "buffers": {}, "samplers": {}}
            for k in range(attributes):
                name, where = u32(b, n + attributes_at + 8 * k, 2)
                p["attributes"][self._text(n + name)] = where
            for k in range(buffers):
                name, _, _, _, handle, size = struct.unpack_from("<IHHIHH", b, n + buffers_at + 16 * k)
                p["buffers"][self._text(n + name)] = (handle, size)
            for k in range(samplers):
                name, _, handle, _ = struct.unpack_from("<IIHH", b, n + samplers_at + 12 * k)
                p["samplers"][self._text(n + name)] = handle
            out.append(p)
        return out

    def fits(self, other):
        """True when `other`, a list of the Switch 2 Edition, can stand in for this one: as many shaders, and each takes
        the vertex data, the buffers and the material's textures (s0, s1, ...) this one takes, in the same places. The
        Switch 2's tables name more than the shader uses, and place the engine's own textures and a buffer's stage
        differently; the game reads those places from the table that comes with the shader."""
        if len(self.techniques) != len(other.techniques):
            return False
        for mine, theirs in zip(self.techniques, other.techniques):
            if len(mine) != len(theirs):
                return False
            for a, b in zip(mine, theirs):
                if any(b["attributes"].get(k) != v for k, v in a["attributes"].items()):
                    return False
                if any(k not in b["buffers"] or b["buffers"][k][1] != size for k, (_, size) in a["buffers"].items()):
                    return False
                for k, handle in a["samplers"].items():
                    if k not in b["samplers"] or (re.fullmatch(r"s\d+", k) and b["samplers"][k] != handle):
                        return False
        return True


def head_offset(wimdo):
    if wimdo[:4] != b"DMXM" or len(wimdo) < 0x30:
        raise ModelError("the .wimdo is not a model file")
    at = u32(wimdo, 0x24)
    if not 0x28 <= at <= len(wimdo) - 0x20:
        raise ModelError("the .wimdo has no streaming header")
    return at


def head_len(head):
    """The header without its padding: the .wimdo's next part may start inside that."""
    return align(len(head.rstrip(b"\0")), 4)


def same_head(wimdo, head):
    at, n = head_offset(wimdo), head_len(head)
    return wimdo[at:at + n] == head[:n]


def replace_head(wimdo, old, new):
    """The .wimdo with its copy of the streaming header (`old`) replaced. Only numbers in it may differ, not its size or
    the places of its tables."""
    at, n = head_offset(wimdo), max(head_len(old), head_len(new))
    if len(old) != len(new) or u32(old, 0, 6)[2:] != u32(new, 0, 6)[2:] or not same_head(wimdo, old) or at + n > len(wimdo):
        raise ModelError("its .wimdo and .wismt do not belong together")
    return wimdo[:at] + new[:n] + wimdo[at + n:]


def material_names(wimdo):
    """The materials' names: what tells one outfit from another with the same kinds of shaders."""
    try:
        base = u32(wimdo, 12)
        at, count = u32(wimdo, base, 2)
        out = []
        for i in range(count):
            name = base + u32(wimdo, base + at + 0x74 * i)
            out.append(wimdo[name:wimdo.index(b"\0", name)].decode("utf-8", "replace"))
        return out
    except (struct.error, ValueError, IndexError):
        return []


# ---- the game's archives ---------------------------------------------------------------------------------------------

class Game:
    """The files inside the archives of the game's add-ons, by lower-case path. Read only when a mod needs it."""

    def __init__(self, dlc):
        self.dlc, self.index = Path(dlc), None

    def _load(self):
        self.index = {}
        for arh in self.archives():
            ard = arh.with_suffix(".ard")
            if not ard.is_file():
                continue
            for e in arh_index.load_arh_entries(arh):
                self.index[e["path"].lstrip("/").lower()] = (ard, e["offset"], e["comp"], e["flags"])
        for romfs in self.dlc.glob("*/romfs"):
            for f in romfs.rglob("*"):
                if f.is_file() and f.suffix not in (".arh", ".ard"):
                    self.index[f.relative_to(romfs).as_posix().lower()] = (f, 0, f.stat().st_size, 0)

    def archives(self):
        """The archives' indexes, the ones the game prefers last: the main archive, the other add-ons by number, then the
        main add-on's dlc01 to dlc04, which hold this version's copies of the other add-ons' files."""
        def order(p):
            return p.parent.name != "romfs", p.stem != "bf3", p.stem
        return sorted([*self.dlc.glob("*/romfs/*.arh"), *self.dlc.glob("*/romfs/*/*.arh")], key=order)

    def stamp(self):
        return [[p.relative_to(self.dlc).as_posix(), p.stat().st_size, p.with_suffix(".ard").stat().st_size]
                for p in self.archives() if p.with_suffix(".ard").is_file()]

    def paths(self):
        if self.index is None:
            self._load()
        return self.index

    def get(self, path):
        hit = self.paths().get(path)
        if hit is None:
            return None
        ard, off, packed, flags = hit
        with open(ard, "rb") as f:
            f.seek(off)
            raw = f.read(packed + (XBC1_HEADER if flags == 2 else 0))
        return unpack_xbc1(raw)[0] if flags == 2 else raw


# ---- one model -------------------------------------------------------------------------------------------------------

def find_shaders(stem, model, wimdo, game):
    """(shader part, path it is from) for a Switch 1 model that sits at `stem` ("chr/ch/ch01011013")."""
    def load(path):
        raw = game.get(path + ".wismt")
        if raw is None or raw[:4] != b"DRSM":
            return None
        try:
            m = Model(raw)
        except ModelError:
            return None
        return m if not m.shaders.switch1 and model.shaders.fits(m.shaders) else None

    hit = load(stem)
    if hit:
        return hit.shaders.raw, stem
    # Another model in this place (an outfit swap): the game's own model it was made from. Materials keep their names.
    want, best = set(material_names(wimdo)), None
    folder = stem.rsplit("/", 1)[0] + "/"
    for path in sorted(game.paths()):
        if not path.startswith(folder) or not path.endswith(".wimdo") or path[:-6] == stem or not want:
            continue
        names = set(material_names(game.get(path) or b""))
        score = len(want & names) / len(want | names)
        if score >= 0.5 and (best is None or score > best[0]):
            m = load(path[:-6])
            if m:
                best = (score, m.shaders.raw, path[:-6])
    if best:
        return best[1], best[2]
    if game.get(stem + ".wismt") is None:
        raise ModelError("the game has no such model")
    raise ModelError("its shaders are not those of any model in this version of the game")


def convert_model(stem, wimdo, wismt, game):
    """(wimdo, wismt, path the shaders are from), or None when the model needs no conversion. Either input may be None:
    then the mod leaves that file as the game has it."""
    own = game.get(stem + ".wismt")
    own = Model(own) if own is not None and own[:4] == b"DRSM" else None
    if wismt is None:
        # Materials only. Its copy of the header has to describe the .wismt that is really there, the game's own.
        if own is None:
            raise ModelError("the game has no such model")
        if same_head(wimdo, own.head):
            return None
        at = head_offset(wimdo)
        theirs = wimdo[at:at + len(own.head)]
        if len(theirs) < head_len(own.head) or u32(theirs, 0, 6)[2:] != u32(own.head, 0, 6)[2:]:
            raise ModelError("it needs a .wismt beside it")
        n = head_len(own.head)
        return wimdo[:at] + own.head[:n] + wimdo[at + n:], None, stem
    model = Model(wismt)
    if not model.shaders.switch1:
        return None
    if own is not None and own.shaders.switch1:
        return None         # some of the Switch 2 Edition's own models still have Switch 1 shaders: the mod's is no worse
    if wimdo is None:
        raise ModelError("it needs a .wimdo beside it")
    spch, source = find_shaders(stem, model, wimdo, game)
    out, head = model.with_shaders(spch)
    return replace_head(wimdo, model.head, head), out, source


# ---- the mods folder: the same rules as the runtime's (mod_romfs_roots, apply_mods in fs_romfs.cpp) ----------------------

def _is_id(name):
    return re.fullmatch(r"[0-9a-fA-F]{16}", name) is not None


def romfs_roots(mod, app_id, depth=0):
    out, other = [], []
    if (mod / "romfs").is_dir():
        out.append(mod / "romfs")
    for base in ("", "contents", "atmosphere/contents"):
        root = mod / base
        if not root.is_dir():
            continue
        for d in sorted(root.iterdir()):
            if d.is_dir() and _is_id(d.name) and (d / "romfs").is_dir():
                same = app_id and (int(d.name, 16) & FAMILY) == (int(app_id, 16) & FAMILY)
                (out if same else other).append(d / "romfs")
    if not out and len(other) == 1:
        out = other
    if out or depth >= 3:
        return out
    below = [r for r in (romfs_roots(d, app_id, depth + 1) for d in sorted(mod.iterdir()) if d.is_dir() and not d.is_symlink()) if r]
    return below[0] if len(below) == 1 else []


def variants(mod, app_id):
    """How many romfs folders a mod holds that nothing tells apart: a download with several versions to choose from."""
    return 0 if romfs_roots(mod, app_id) else sum(1 for _ in mod.rglob("romfs") if _.is_dir())


def enabled_mods(mods, ini):
    off = set()
    if ini and Path(ini).is_file():
        cp = configparser.ConfigParser(interpolation=None, strict=False)
        try:
            cp.read(ini, encoding="utf-8-sig")
            for key in ("disabled", "pending_rebuild"):
                off |= {x.strip() for x in cp.get("mods", key, fallback="").split(",") if x.strip()}
        except (configparser.Error, UnicodeDecodeError):
            pass
    return [d for d in sorted(Path(mods).iterdir()) if d.is_dir() and not d.is_symlink() and not d.name.startswith(".")
            and d.name not in off]


def option_layers(mods, name):
    """mods/.mod_layers.tsv: a mod's chosen options, laid over its own files in this order."""
    tsv = Path(mods) / ".mod_layers.tsv"
    if not tsv.is_file():
        return []
    out = []
    for line in tsv.read_text(encoding="utf-8", errors="replace").splitlines():
        mod, _, rel = line.partition("\t")
        parts = re.split(r"[/\\]", rel)
        if mod == name and rel and ":" not in rel and not any(p in ("", ".", "..") for p in parts):
            d = Path(mods) / name / rel
            out.append(d / "romfs" if (d / "romfs").is_dir() else d)
    return [d for d in out if d.is_dir()]


def mod_files(mods, mod, app_id):
    """{lower-case path: file} of everything a mod lays over the game's files."""
    out = {}
    for root in romfs_roots(mod, app_id) + option_layers(mods, mod.name):
        for f in sorted(root.rglob("*")):
            if f.is_file() and f.suffix.lower() not in (".arh", ".ard"):
                out[f.relative_to(root).as_posix().lower()] = f
    return out


def read_mod_file(path):
    b = Path(path).read_bytes()
    return unpack_xbc1(b)[0] if b[:4] == b"xbc1" else b


def bdat_tables(b):
    """{name hash: (columns, rows)} of a .bdat file."""
    out = {}
    if b[:4] != b"BDAT" or u32(b, 4) != 0x01001004:
        return out
    for i in range(u32(b, 8)):
        at = u32(b, 16 + 4 * i)
        if b[at:at + 4] == b"BDAT":
            columns, rows = u32(b, at + 8, 2)
            out[u32(b, at + u32(b, at + 40) + 1)] = (columns, rows)
    return out


def older_tables(mine, own):
    """How many of the game's tables a mod's file lacks, or has with fewer rows or columns."""
    a, b = bdat_tables(mine), bdat_tables(own)
    return sum(1 for k, (c, r) in b.items() if k not in a or a[k][0] < c or a[k][1] < r) if a else len(b)


def work_on(name, files, game, out, say):
    """One mod: writes its converted files below out/<name>, returns their paths."""
    made = []
    for stem in sorted({p.rsplit(".", 1)[0] for p in files if p.startswith("chr/") and p.endswith((".wimdo", ".wismt"))
                        and not p.startswith("chr/tex/")}):
        pair = [files.get(stem + ext) for ext in (".wimdo", ".wismt")]
        try:
            got = convert_model(stem, *[read_mod_file(p) if p else None for p in pair], game)
            if got:
                say("%s is a Switch 1 model: converted%s" % (stem, "" if got[2] == stem else " with the shaders of " + got[2]))
        except Exception as e:      # whatever is wrong with one model, the game and the other models go on
            why = str(e) if isinstance(e, ModelError) else "the file is damaged or of an unknown kind"
            say("%s cannot be used (%s): the game's own model stays" % (stem, why))
            got = tuple(b"" if p else None for p in pair)
        for ext, data in zip((".wimdo", ".wismt"), got or ()):
            if data is None:
                continue
            dst = out / name / (stem + ext)
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(data)
            made.append(dst.relative_to(out).as_posix())
    new = [p for p in sorted(files) if p not in game.paths()]
    if new:
        say("%d of its %d files are not in this version of the game: %s%s"
            % (len(new), len(files), ", ".join(new[:3]), ", ..." if len(new) > 3 else ""))
    for p in sorted(files):
        if p.endswith(".bdat") and p in game.paths():
            try:
                n = older_tables(read_mod_file(files[p]), game.get(p))
            except (ModelError, struct.error, zlib.error, OSError):
                n = 0
            if n:
                say("%s is for an older version of the game (%d of its tables have less in them than the game's own): "
                    "the game may stop working with it" % (p, n))
    return made


def prepare(mods, dlc, out, ini=None, app_id="", log=print):
    """Looks through the enabled mods and converts what needs it. Returns the number of converted files. A mod that did
    not change since the last time is not read again; what belongs to a mod that is gone or off is removed."""
    mods, out, game = Path(mods), Path(out), Game(dlc)
    if out.is_dir() and any(out.iterdir()) and not (out / MANIFEST).is_file():
        raise ValueError("%s holds other files" % out)      # everything in it is this tool's to delete
    try:
        done = json.loads((out / MANIFEST).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        done = {}
    stamp = [zlib.crc32(Path(__file__).read_bytes()), game.stamp()]     # another version of this file starts over
    before = done.get("mods", {}) if done.get("stamp") == stamp else {}
    now, keep = {}, set()
    for mod in enabled_mods(mods, ini) if mods.is_dir() else []:
        files = mod_files(mods, mod, app_id)
        if not files:
            n = variants(mod, app_id)
            if n > 1:
                log("mods: %s: holds %d variants and is not used: keep the folder of the one you want and remove the others"
                    % (mod.name, n))
            continue
        key = [[p, f.stat().st_size, f.stat().st_mtime_ns] for p, f in sorted(files.items())]
        old = before.get(mod.name)
        if not (old and old["key"] == key and all((out / f).is_file() for f in old["made"])):
            notes = []
            if not (out / MANIFEST).is_file():
                out.mkdir(parents=True, exist_ok=True)
                (out / MANIFEST).write_text("{}", encoding="utf-8")
            old = {"key": key, "made": work_on(mod.name, files, game, out, notes.append), "notes": notes}
        for line in old["notes"]:
            log("mods: %s: %s" % (mod.name, line))
        now[mod.name] = old
        keep.update(old["made"])
    if out.is_dir():
        for f in sorted(out.rglob("*"), reverse=True):
            if f.is_file() and f != out / MANIFEST and f.relative_to(out).as_posix() not in keep:
                f.unlink()
            elif f.is_dir() and not any(f.iterdir()):
                f.rmdir()
    if now != done.get("mods") or done.get("stamp") != stamp:
        if now or out.is_dir():
            out.mkdir(parents=True, exist_ok=True)
            tmp = out / (MANIFEST + ".part")
            tmp.write_text(json.dumps({"stamp": stamp, "mods": now}), encoding="utf-8")
            os.replace(tmp, out / MANIFEST)
    return len(keep)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--mods", required=True)
    ap.add_argument("--dlc", required=True, help="the folder of unpacked add-ons: <id>/romfs/bf3.arh, bf3.ard, ...")
    ap.add_argument("--out", required=True)
    ap.add_argument("--ini")
    ap.add_argument("--app-id", default="040074F013262001")
    a = ap.parse_args(argv)
    print("%d converted file(s)" % prepare(a.mods, a.dlc, a.out, a.ini, a.app_id))
    return 0


if __name__ == "__main__":
    sys.exit(main())
