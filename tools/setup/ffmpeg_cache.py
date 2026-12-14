# SPDX-License-Identifier: GPL-3.0-or-later
"""Pinned FFmpeg-Builds Windows x64 shared LGPL build. Clients need only three DLLs."""
import hashlib
import os
from pathlib import Path
import shutil
import sys
import tempfile
import urllib.request
import zipfile

BUILD = "ffmpeg-n8.1.3-1018-g945159fc5b-win64-lgpl-shared-8.1"
URL = ("https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/"
       "autobuild-2026-11-30-12-45/" + BUILD + ".zip")
SIZE = 81589449
SHA256 = "ee25bbe9f737686b2184ff119cada3f3db3371e73d9a5839c63feaee84537d4e"
DLLS = {
    "avcodec-62.dll": "20c9273f71fd94bb9b55b6f57493101c1bf211a02a4b987e77e4707d9eef0da0",
    "avutil-60.dll": "0b1870622b21d574c1a3a47e4d3f8cd60a01f699c2eefb8ed6a1798e641e107d",
    "swresample-6.dll": "a2678653b0111da64b1514a995265ce0f7b055c7b71aade6d293d1c8fd38fa16",
}


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def verified(directory):
    return all((directory / name).is_file() and digest(directory / name) == sha
               for name, sha in DLLS.items())


def download(path):
    with urllib.request.urlopen(URL, timeout=15) as response, path.open("wb") as out:
        while chunk := response.read(1024 * 1024):
            if out.tell() + len(chunk) > SIZE:
                raise ValueError("unexpected FFmpeg archive size")
            out.write(chunk)
    if path.stat().st_size != SIZE or digest(path) != SHA256:
        raise ValueError("FFmpeg archive checksum mismatch")


def install(directory, log):
    if verified(directory) and (directory / "LICENSE.txt").is_file():
        return
    log("Downloading optional FFmpeg hardware video decoding (78 MiB) from FFmpeg-Builds")
    directory.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=directory) as tmp:
        stage = Path(tmp)
        download(stage / "ffmpeg.zip")
        with zipfile.ZipFile(stage / "ffmpeg.zip") as archive:
            for name in [*DLLS, "LICENSE.txt"]:
                member = BUILD + ("/bin/" if name in DLLS else "/") + name
                with archive.open(member) as src, (stage / name).open("wb") as dst:
                    shutil.copyfileobj(src, dst)
        if not verified(stage):
            raise ValueError("FFmpeg library checksum mismatch")
        for name in [*DLLS, "LICENSE.txt"]:
            os.replace(stage / name, directory / name)


def headers(directory):
    """Build machine only. Reuse a verified archive and extract its headers."""
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / "headers.zip"
    if not path.is_file() or digest(path) != SHA256:
        download(path)
    with zipfile.ZipFile(path) as archive:
        for member in archive.namelist():
            if member.startswith(BUILD + "/include/") and member.endswith(".h"):
                dest = directory / member[len(BUILD) + 1:]
                data = archive.read(member)
                if not dest.is_file() or dest.read_bytes() != data:
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    dest.write_bytes(data)


if __name__ == "__main__":
    headers(Path(sys.argv[1]))
