"""Payload codec for xbc1 archive records.

XC2 (bf2.ard) records carry a zlib stream; XC3 (bf3.ard, record version 3) carry a zstd frame. The payload's
own magic says which, so callers never need to know the game.
"""
import zlib

ZSTD_MAGIC = b"\x28\xb5\x2f\xfd"

try:
    import zstandard as _zstd
except ImportError:  # only needed for XC3 archives
    _zstd = None


def is_zstd(raw):
    return raw[:4] == ZSTD_MAGIC


def decompress(raw, unc_size=0):
    """Inflate a whole record payload."""
    if is_zstd(raw):
        if _zstd is None:
            raise RuntimeError("zstandard is not installed: pip install zstandard (needed for XC3 archives)")
        return _zstd.ZstdDecompressor().decompress(raw, max_output_size=max(unc_size, 1 << 30))
    return zlib.decompress(raw)


def probe(raw, unc_size=0, want=64):
    """True when a payload's start is a real stream, which tells a record from a chance magic match.

    A zstd block can be up to 128 KB, so a short prefix often decodes to nothing yet; zstd records are
    checked by their frame header instead (and its content size, when present, must match the record's).
    """
    try:
        if is_zstd(raw):
            if _zstd is None:
                return False
            fp = _zstd.get_frame_parameters(raw)
            return fp.content_size in (0, -1, _zstd.CONTENTSIZE_UNKNOWN) or not unc_size or fp.content_size == unc_size
        return bool(zlib.decompressobj().decompress(raw, want))
    except Exception:
        return False
