# SPDX-License-Identifier: GPL-3.0-or-later
"""The shipped pipeline list (pipelines.seed): which shaders are drawn together, and with which drawing state.

The game notes every graphics pipeline it needed in <data>/pipeline_keys.bin and builds those ahead at the next start
(runtime/src/gfx/nvn/nvn_prewarm.cpp). A new player has no such list, so each place froze for a moment the first time.
The seed is the merged list of the project's own play. A record holds the hashes of up to three shaders and plain
Vulkan state (formats, blend factors, vertex layout, topology). It holds no shader code, picture, sound or text, and it
does nothing without the player's own game files, which the setup translates the shaders from.

    python tools/setup/pipeline_seed.py build <pipeline_keys.bin> [...] --shaders <data>/cache/shaders
    python tools/setup/pipeline_seed.py info

A bug report's zip can be given in place of a key file. build adds what the seed does not have yet (--fresh: starts
over). It keeps a record only when the install given has a translation of every shader in it and every field is in
range, so a damaged list adds nothing. The setup calls add_to_keys().
"""
import argparse
import os
import struct
import sys
import zipfile
import zlib
from pathlib import Path

MAGIC = b"XC3PSEED"
VERSION = 1
KEYS_MAGIC = b"NXPKEYS2"
STATE_BYTES = 280                       # kRestBytes in nvn_prewarm.cpp (a static_assert there names this file)
RECORD = 32 + STATE_BYTES               # three shader hashes, the integer-sampler mask, the state
KEYS_HEADER = KEYS_MAGIC + struct.pack("<II", STATE_BYTES, 0)
SEED_HEAD = struct.Struct("<8sIIII")    # magic, version, state bytes, records, crc32 of the records
REPORT_NAME = "shaders/pipeline_keys.bin"  # in a bug report's zip (xc3_setup.py cmd_report)
MAX_KEYS = 128 << 20
SEED = Path(__file__).resolve().parent / "pipelines.seed"

# GraphicsKey after its shader pointers (nvn_pipeline.h)
STATE = struct.Struct("<8I I I I I I 128s 16s 8s 8s 8s 8s 8s 8s 8s 8s 13B 7s")
SPLIT = 0x80                            # kAttrSplit: only cards that cannot read unaligned attributes


def records(data):
    """The records of a key file; ValueError when it is not one of this layout. A cut-off last record is left out."""
    if len(data) < 16 or data[:16] != KEYS_HEADER:
        raise ValueError("not a pipeline key file of this layout")
    return [data[i:i + RECORD] for i in range(16, len(data) - RECORD + 1, RECORD)]


def hashes(rec):
    return [h for h in struct.unpack_from("<3Q", rec) if h]


def fault(rec):
    """Why a record does not belong in the seed, or None."""
    f = STATE.unpack_from(rec, 32)
    colour, (count, depth, stencil, samples, attrs), attr, inst = f[:8], f[8:13], f[13], f[14]
    enable, src, dst, src_a, dst_a, op, op_a, mask = f[15:23]
    logic, logic_op, topology, polygon, clamp, a2c, neg_one, patch, dummy, xfb, dual, no_out, hdr = f[23:36]
    vs, fs, _ = struct.unpack_from("<3Q", rec)
    if not vs:
        return "no vertex shader"
    if xfb and fs:
        return "old stream-out form"        # no draw asks for it any more (stub_key)
    if hdr:
        return "HDR variant"
    if any(attr[8 * i] & SPLIT for i in range(16)):
        return "split attributes"
    fits = (count <= 8 and attrs <= 16 and samples in (1, 2, 4, 8) and all(c <= 184 for c in colour)
            and depth in (0, *range(124, 131)) and stencil in (0, *range(124, 131))
            and all(attr[8 * i] < 32 and attr[8 * i + 1] < 16 and struct.unpack_from("<I", attr, 8 * i + 4)[0] <= 184
                    for i in range(16))
            and max(inst) <= 1 and max(enable) <= 1 and max(src + dst + src_a + dst_a) <= 18 and max(op + op_a) <= 4
            and max(mask) <= 15 and logic_op <= 15 and topology <= 10 and polygon <= 2 and patch <= 32 and dummy <= 16
            and max(logic, clamp, a2c, neg_one, xfb, dual, no_out) <= 1 and not any(f[36]))
    return None if fits else "a field out of range"


def read_seed(path=SEED):
    data = Path(path).read_bytes()
    magic, version, state, count, crc = SEED_HEAD.unpack_from(data)
    if magic != MAGIC or version != VERSION or state != STATE_BYTES:
        raise ValueError("not a pipeline seed of this layout")
    d = zlib.decompressobj()
    body = d.decompress(data[SEED_HEAD.size:], count * RECORD + 1)
    if len(body) != count * RECORD or zlib.crc32(body) != crc:
        raise ValueError("the pipeline seed is damaged")
    return [body[i:i + RECORD] for i in range(0, len(body), RECORD)]


def write_seed(recs, path=SEED):
    body = b"".join(recs)
    Path(path).write_bytes(SEED_HEAD.pack(MAGIC, VERSION, STATE_BYTES, len(recs), zlib.crc32(body)) + zlib.compress(body, 9))


def add_to_keys(keys, spirv, seed=SEED):
    """Adds the seed's records to a player's key file, after their own; returns (added, records in the file).
    Left out: what the file has already, and records with a shader this install has no translation of."""
    keys = Path(keys)
    try:
        own = records(keys.read_bytes())
    except (FileNotFoundError, ValueError):     # the runtime drops a file of another layout too
        own = []
    have = {f.name[:-4] for f in os.scandir(spirv) if f.name.endswith(".spv")}
    seen = set(own)
    new = [r for r in read_seed(seed) if r not in seen and all("%016x" % h in have for h in hashes(r))]
    if new:
        tmp = keys.with_name(keys.name + ".new")
        tmp.write_bytes(KEYS_HEADER + b"".join(own + new))
        os.replace(tmp, keys)
    return len(new), len(own) + len(new)


def not_in_seed(keys, seed=SEED):
    """A key file with only the records of the player's that the seed does not have, for a bug report; b"" when none."""
    known = set(read_seed(seed))
    new = [r for r in records(Path(keys).read_bytes()) if r not in known]
    return KEYS_HEADER + b"".join(new) if new else b""


def key_data(name):
    """The key file itself, or the one inside a bug report's zip."""
    if not zipfile.is_zipfile(name):
        return Path(name).read_bytes()
    with zipfile.ZipFile(name) as z:
        if z.getinfo(REPORT_NAME).file_size > MAX_KEYS:
            raise ValueError("%s: the list is too large" % name)
        return z.read(REPORT_NAME)


def translated_shaders(shaders):
    """Every shader this install has a translation of. The dumps in its folder "missing" do not count against one: a
    shader dumped before the setup could read it (it learned to on 2026-12-16) is in the game's archives like any other.
    The few that the game really makes while it runs do no harm, add_to_keys() leaves them out where they are unknown."""
    return {int(f.name[:-4], 16) for f in os.scandir(Path(shaders) / "spirv") if f.name.endswith(".spv")}


def build(files, shaders, out, fresh):
    known = translated_shaders(shaders)
    recs = [] if fresh or not Path(out).is_file() else read_seed(out)
    seen = set(recs)
    for name in files:
        added, left = 0, {}
        for r in records(key_data(name)):
            if r in seen:
                continue
            why = fault(r) or (None if all(h in known for h in hashes(r)) else "a shader without a translation")
            if why:
                left[why] = left.get(why, 0) + 1
                continue
            seen.add(r)
            recs.append(r)
            added += 1
        print("%s: %d added; left out: %s" % (Path(name).name, added, left or "none"))
    write_seed(recs, out)
    print("%d records, %d bytes" % (len(recs), Path(out).stat().st_size))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build")
    b.add_argument("keys", nargs="+")
    b.add_argument("--shaders", required=True, help="<data>/cache/shaders of an install that is set up")
    b.add_argument("--out", default=str(SEED))
    b.add_argument("--fresh", action="store_true")
    sub.add_parser("info")
    a = ap.parse_args()
    if a.cmd == "build":
        build(a.keys, a.shaders, a.out, a.fresh)
    else:
        recs = read_seed()
        print("%d records, %d shaders" % (len(recs), len({h for r in recs for h in hashes(r)})))
    return 0


if __name__ == "__main__":
    sys.exit(main())
