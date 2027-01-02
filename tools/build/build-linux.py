#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the portable Linux release: AppDir and AppImage (ADR 0002, docs/LINUX.md).

    python tools/build/build-linux.py [--runtime xc3/build/linux-release] [--harness work/harness]
                                      [--launcher PATH] [--out xc3/build/package] [--cache work/linux-cache]
                                      [--no-appimage]

Inputs (built beforehand, like the Windows make-package.ps1 inputs):
    <runtime>/libxc3_rt.so, <runtime>/xc3_rt.map      xc3/release configured for Linux (CMake + clang)
    <harness>/spirv_harness ...                       dotnet publish tools/shaders/harness -r linux-x64 --self-contained
    third_party/nxrecomp (or fetched from the pinned release)  the lifter package
    third_party/fefw-recomp/recomp/include            the nxrecomp ABI headers
    recomplauncher.json                               copied to the AppDir root for RecompLauncher Easy Setup

Fetched once into --cache with pinned SHA-256 (deps.lock.json `linux` entries):
    python-build-standalone (Python 3.12 for x86_64-linux, bundled as tools/python, pip packages installed into it)
    spirv-tools (Debian bookworm spirv-val: static SPIRV-Tools, needs glibc 2.34, bundled as tools/spirv-val)
    appimagetool (only to pack the final .AppImage)

Nothing from the game goes in the package: the player's own .nup is read by the engine on first prepare.
"""
import argparse
import hashlib
import lzma
import os
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]

# Pinned sources for the Linux package (kept next to deps.lock.json's entries; print with --print-sha256).
PY_URL = ("https://github.com/astral-sh/python-build-standalone/releases/download/20261215/"
          "cpython-3.12.16%2B20261215-x86_64-unknown-linux-gnu-install_only.tar.gz")
PY_SHA256 = "bcf13b51a5db1de95ae4e72498c0d46f14dd79a7fee55b58cb7f4166687b9093"
PY_PIP = ("capstone==5.0.9", "lz4==4.4.5", "zstandard==0.26.0")

SPIRV_DEB_URL = "https://deb.debian.org/debian/pool/main/s/spirv-tools/spirv-tools_2023.1-2_amd64.deb"
SPIRV_DEB_SHA256 = "51b1e7352dc84471623d7be38547009bd7b71ffaa1900e512060f8a22503f2dd"

APPIMAGETOOL_URL = "https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage"
APPIMAGETOOL_SHA256 = "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0"

NXRECOMP_URL = "https://github.com/weile10000/xc2-ns2-recomp/releases/download/v0.1.0/nxrecomp-e7a5a54-xc2.tar.gz"
NXRECOMP_SHA256 = "6b140959ada4d74b1843783736569db03ab307d8b84fb376da9c77cdc0729419"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(4 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def fetch(url, dest, sha, size=None):
    dest = Path(dest)
    if dest.is_file() and sha256(dest) == sha:
        return dest
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_name(dest.name + ".part")
    print("fetch: %s" % url)
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "aionios-build"}), timeout=120) as r, open(tmp, "wb") as f:
        while True:
            chunk = r.read(1 << 20)
            if not chunk:
                break
            f.write(chunk)
    if sha256(tmp) != sha:
        tmp.unlink()
        raise SystemExit("checksum mismatch for %s (expected %s)" % (url, sha))
    os.replace(tmp, dest)
    return dest


def prepare_python(cache):
    """A relocatable Python 3.12 with capstone/lz4/zstandard and the nxrecomp package (like tools/python on Windows)."""
    pyroot = cache / "python"
    py = pyroot / "bin" / "python3"
    if not py.is_file():
        tar = fetch(PY_URL, cache / "cpython-linux.tar.gz", PY_SHA256)
        if pyroot.exists():
            shutil.rmtree(pyroot)
        with tempfile.TemporaryDirectory(dir=str(cache)) as tmp:
            with tarfile.open(tar, "r:gz") as t:
                t.extractall(tmp)
            top = Path(tmp) / "python"
            if not (top / "bin" / "python3").is_file():
                raise SystemExit("the Python archive is not laid out as expected")
            shutil.move(str(top), str(pyroot))
    # Install/repair the pinned packages when the bundle does not carry exactly them.
    want = {}
    for spec in PY_PIP:
        want[spec.split("==")[0].lower().replace("-", "_")] = spec.split("==")[1]
    ok = True
    try:
        import importlib.metadata as md  # noqa: F401  (only used inside the bundled interpreter below)
    except Exception:
        pass
    probe = subprocess.run([str(py), "-c",
                            "import importlib.metadata as m,json;"
                            "print(json.dumps({d.metadata['Name'].lower().replace('-','_'):d.version for d in m.distributions()}))"],
                           capture_output=True, text=True)
    have = {}
    if probe.returncode == 0:
        import json
        try:
            have = json.loads(probe.stdout.strip().splitlines()[-1])
        except ValueError:
            have = {}
    for name, ver in want.items():
        if have.get(name) != ver:
            ok = False
    if not ok:
        print("python: installing %s into the bundle" % ", ".join(PY_PIP))
        env = dict(os.environ, PYTHONNOUSERSITE="1", PIP_NO_CACHE_DIR="1")
        r = subprocess.run([str(py), "-m", "pip", "install", "-q", "--no-warn-script-location", "--disable-pip-version-check", *PY_PIP],
                           env=env)
        if r.returncode != 0:
            raise SystemExit("pip install into the bundled Python failed")
    # nxrecomp package (pinned tarball; third_party/nxrecomp is git-ignored).
    nx_root = REPO / "third_party" / "nxrecomp" / "recomp" / "nxrecomp"
    if not (nx_root / "__main__.py").is_file():
        tar = fetch(NXRECOMP_URL, cache / "nxrecomp-e7a5a54-xc2.tar.gz", NXRECOMP_SHA256)
        target = REPO / "third_party" / "nxrecomp"
        if target.exists():
            shutil.rmtree(target)
        with tarfile.open(tar, "r:gz") as t:
            t.extractall(REPO / "third_party")
    # The pinned archive is upstream e7a5a54 plus 0001 only; apply the rest of this project's recompiler patches
    # (setjmp pointer authentication, MOD0 function discovery, hand-written calls, one-store scalar) before bundling it.
    r = subprocess.run([sys.executable, str(REPO / "tools" / "lifter" / "apply_patches.py"),
                        "--nx", str(REPO / "third_party" / "nxrecomp")],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit("applying the nxrecomp patches failed:\n" + (r.stdout + r.stderr))
    site = pyroot / "lib" / "python3.12" / "site-packages"
    dst = site / "nxrecomp"
    if dst.exists():
        shutil.rmtree(dst)
    shutil.copytree(nx_root, dst, ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))
    games = site / "games" / "xc3ns2"
    if games.exists():
        shutil.rmtree(site / "games")
    games.mkdir(parents=True, exist_ok=True)
    shutil.copy2(REPO / "xc3" / "recomp" / "xc3ns2" / "config.py", games / "config.py")
    r = subprocess.run([str(py), "-c", "import capstone, lz4, zstandard, nxrecomp; print('bundle python ok', capstone.__version__)"],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit("bundled Python check failed:\n" + (r.stdout + r.stderr))
    return pyroot


def extract_deb_member(deb, suffix, out):
    """Extract one regular file (path ending in `suffix`) from a .deb (ar archive holding a tar.* data member)."""
    raw = Path(deb).read_bytes()
    if raw[:8] != b"!<arch>\n":
        raise SystemExit("%s is not a Debian archive" % deb)
    pos = 8
    data = None
    while pos + 60 <= len(raw):
        hdr = raw[pos:pos + 60]
        name = hdr[:16].decode("ascii", "replace").strip().rstrip("/")
        size = int(hdr[48:58].decode("ascii").strip())
        body = raw[pos + 60:pos + 60 + size]
        pos += 60 + size + (size & 1)
        if name.startswith("data.tar"):
            data = body
            break
    if data is None:
        raise SystemExit("%s has no data.tar member" % deb)
    # xz, gzip or zstd: tarfile handles xz/gz; zstd through the zstandard module.
    import io
    if data[:2] == b"\x28\xb5":   # zstd magic
        import zstandard
        with zstandard.ZstdDecompressor().stream_reader(io.BytesIO(data)) as zr:
            data = zr.read()
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:*") as t:
        for m in t.getmembers():
            rel = m.name.lstrip("./")
            if m.isfile() and rel.endswith(suffix):
                out = Path(out)
                out.parent.mkdir(parents=True, exist_ok=True)
                with open(out, "wb") as f:
                    shutil.copyfileobj(t.extractfile(m), f)
                return out
    raise SystemExit("%s not found in %s" % (suffix, deb))


def copy_tree(src, dst, ignore=None):
    dst = Path(dst)
    if dst.exists():
        shutil.rmtree(dst)
    shutil.copytree(src, dst, ignore=ignore or shutil.ignore_patterns("__pycache__", "*.pyc", "*.pyo"))


def version_of(repo):
    cargo = repo / "launcher" / "src-tauri" / "Cargo.toml"
    try:
        for line in cargo.read_text(encoding="utf-8").splitlines():
            if line.startswith("version") and "=" in line:
                v = line.split("=", 1)[1].strip().strip('"')
                if v:
                    return v
    except OSError:
        pass
    return "dev"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--runtime", default=str(REPO / "xc3" / "build" / "linux-release"), help="folder with libxc3_rt.so and xc3_rt.map")
    ap.add_argument("--harness", default=str(REPO / "work" / "harness"), help="published .NET shader harness folder")
    ap.add_argument("--launcher", default="", help="path to the Linux Tauri launcher (Aionios); optional")
    ap.add_argument("--out", default=str(REPO / "xc3" / "build" / "package"), help="output folder")
    ap.add_argument("--cache", default=str(REPO / "work" / "linux-cache"), help="download cache for the pinned Linux sources")
    ap.add_argument("--no-appimage", action="store_true", help="stop after the AppDir (no appimagetool run)")
    ap.add_argument("--allow-private", action="store_true", help="skip the builder-path check (development only)")
    ap.add_argument("--print-sha256", action="store_true", help="only print the cached files' SHA-256 and exit")
    a = ap.parse_args(argv)

    cache = Path(a.cache)
    cache.mkdir(parents=True, exist_ok=True)
    if a.print_sha256:
        for p in sorted(Path(a.runtime).glob("*")):
            if p.is_file():
                print(sha256(p), p)
        return 0

    runtime = Path(a.runtime)
    harness = Path(a.harness)
    so = runtime / "libxc3_rt.so"
    if not so.is_file():
        raise SystemExit("missing %s (build xc3/release for Linux first; docs/BUILD.md, Linux section)" % so)
    if not (harness / "spirv_harness").is_file():
        raise SystemExit("missing the published shader harness in %s" % harness)
    include = repo_include = REPO / "third_party" / "fefw-recomp" / "recomp" / "include"
    if not (include / "nxrecomp" / "cxx.h").is_file():
        raise SystemExit("missing the nxrecomp ABI headers in %s" % include)

    version = version_of(REPO)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    name = "Aionios-Native-v%s-Linux-x86_64" % version
    appdir = out / (name + ".AppDir")
    if appdir.exists():
        shutil.rmtree(appdir)
    root = appdir / "usr" / "share" / "aionios"
    (root / "engine").mkdir(parents=True)

    # ---- launcher / entry point -------------------------------------------------------------------------------------
    if a.launcher:
        lp = Path(a.launcher)
        if not lp.is_file():
            raise SystemExit("missing launcher binary %s" % lp)
        (appdir / "usr" / "bin").mkdir(parents=True, exist_ok=True)
        shutil.copy2(lp, appdir / "usr" / "bin" / "Aionios")
        os.chmod(appdir / "usr" / "bin" / "Aionios", 0o755)

    # ---- engine (same layout as the Windows package's engine/) --------------------------------------------------------
    eng = root / "engine"
    for f in ("xc3_setup.py", "game_report.py", "self_update.py", "ffmpeg_cache.py", "pipeline_seed.py", "pipelines.seed"):
        shutil.copy2(REPO / "tools" / "setup" / f, eng / f)
    for f in ("exefs_patch.py", "model_convert.py", "hero_motion.py", "arh_index.py"):
        p = REPO / "tools" / "mods" / f
        if p.is_file():
            shutil.copy2(p, eng / f)
    (eng / "shader").mkdir()
    for f in ("ard_index.py", "extract_embedded.py", "xbc1_codec.py", "build_cache.py", "pack.py"):
        shutil.copy2(REPO / "tools" / "shader" / "cache" / f, eng / "shader" / f)
    (eng / "src").mkdir()
    for f in ("xc3_stub.cpp", "xc3_boot.res", "xc3_modules.h", "xc3_query.h", "xc3_vector.h", "xc3_occlusion.h",
              "xc3_grass_cells.h", "xc3_buffer_write.h"):
        shutil.copy2(REPO / "xc3" / "src" / f, eng / "src" / f)
    (eng / "sites").mkdir()
    for p in sorted((REPO / "xc3" / "sites").glob("sites-*.txt")):
        shutil.copy2(p, eng / "sites" / p.name)
    copy_tree(include, eng / "include", ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))
    copy_tree(REPO / "third_party" / "fsr4up-vk", eng / "fsr4up-vk",
              ignore=shutil.ignore_patterns("__pycache__", "*.pyc", "*.pyo"))
    (eng / "xc3ns2").mkdir()
    shutil.copy2(REPO / "xc3" / "recomp" / "xc3ns2" / "config.py", eng / "xc3ns2" / "config.py")
    # Linux builds AMD FSR 4 frame generation on the player's PC from AMD's DLL; the engine reads fsr4fg-vk beside itself.
    fsr4fg = REPO / "third_party" / "fsr4fg-vk"
    if not (fsr4fg / "src" / "fsr4fg.cpp").is_file():
        raise SystemExit("missing third_party/fsr4fg-vk source")
    copy_tree(fsr4fg, eng / "fsr4fg-vk", ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))
    # Linux builds NVIDIA DLSS/DLAA on the player's PC via the MIT sl-ngx provider and NVIDIA's DLSS SDK; the engine reads
    # sl-ngx beside itself alongside fsr4up-vk's Vulkan headers.
    slngx = REPO / "third_party" / "sl-ngx"
    if not (slngx / "src" / "sl_ngx.cpp").is_file():
        raise SystemExit("missing third_party/sl-ngx source")
    copy_tree(slngx, eng / "sl-ngx", ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))

    # ---- runtime ---------------------------------------------------------------------------------------------------
    rt = root / "runtime"
    rt.mkdir()
    shutil.copy2(so, rt / "libxc3_rt.so")
    os.chmod(rt / "libxc3_rt.so", 0o755)
    if (runtime / "xc3_rt.map").is_file():
        # The linker map records the absolute paths of the build tree; rewrite them relative to the checkout root so the
        # package carries no builder location (the symbol offsets and names are unchanged).
        map_text = (runtime / "xc3_rt.map").read_text(encoding="utf-8", errors="replace")
        for base in sorted({str(REPO), str(REPO.resolve()), str(runtime), str(runtime.resolve()),
                            str(runtime.resolve().parent), str(REPO / "third_party")}, key=len, reverse=True):
            if len(base) > 3:
                map_text = map_text.replace(base + "/", "").replace(base, ".")
        (rt / "xc3_rt.map").write_text(map_text, encoding="utf-8")

    # ---- tools: python, shader harness, spirv-val ------------------------------------------------------------------
    pyroot = prepare_python(cache)
    copy_tree(pyroot, root / "tools" / "python")
    copy_tree(harness, root / "tools" / "spirv_harness", ignore=shutil.ignore_patterns("*.pdb"))
    deb = fetch(SPIRV_DEB_URL, cache / "spirv-tools.deb", SPIRV_DEB_SHA256)
    sv = root / "tools" / "spirv-val"
    (sv / "spirv-val").parent.mkdir(parents=True, exist_ok=True)
    extract_deb_member(deb, "usr/bin/spirv-val", sv / "spirv-val")
    os.chmod(sv / "spirv-val", 0o755)
    apache = REPO / "licenses" / "Apache-2.0.txt"
    notice = ("spirv-val - part of SPIRV-Tools, https://github.com/KhronosGroup/SPIRV-Tools\n"
              "Copyright (c) The Khronos Group Inc. Licensed under the Apache License, Version 2.0.\n"
              "Unmodified binary from Debian's spirv-tools 2023.1-2 package (static SPIRV-Tools), shipped so the shader\n"
              "translator can validate its output on a PC without the Vulkan SDK.\n\n"
              "--------------------------------------------------------------------------------\n\n")
    (sv / "LICENSE.txt").write_text(notice + (apache.read_text(encoding="utf-8") if apache.is_file() else ""), encoding="utf-8")

    # Verify the bundled tools run. PYTHONDONTWRITEBYTECODE keeps the check from writing .pyc files into the AppDir
    # (they would record the builder's absolute path, which the private-content check rejects).
    r = subprocess.run([str(root / "tools" / "python" / "bin" / "python3"), "-c", "import capstone, lz4, zstandard, nxrecomp; print('python bundle ok')"],
                       capture_output=True, text=True, env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"))
    if r.returncode != 0:
        raise SystemExit("bundled Python failed: " + (r.stdout + r.stderr))
    r = subprocess.run([str(sv / "spirv-val"), "--version"], capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit("bundled spirv-val failed: " + (r.stdout + r.stderr))
    r = subprocess.run([str(root / "tools" / "spirv_harness" / "spirv_harness"), "--help"], capture_output=True, text=True)
    # The harness prints its usage and exits non-zero for --help; its message is what proves the binary runs.
    if "spirv_harness" not in (r.stdout + r.stderr):
        raise SystemExit("bundled shader harness failed: " + (r.stdout + r.stderr))

    # ---- licences, readme, version ---------------------------------------------------------------------------------
    lic = root / "licenses"
    lic.mkdir()
    for f in ("LICENSE", "THIRD_PARTY_NOTICES.md"):
        if (REPO / f).is_file():
            shutil.copy2(REPO / f, lic / f)
    for p in sorted((REPO / "licenses").glob("*")):
        if p.is_file():
            shutil.copy2(p, lic / p.name)
    (root / "version.txt").write_text(version + "\n", encoding="utf-8")
    shutil.copy2(Path(__file__).resolve().parent / "linux" / "README.txt", root / "README.txt")

    # ---- AppDir glue ----------------------------------------------------------------------------------------------
    shutil.copy2(Path(__file__).resolve().parent / "linux" / "AppRun", appdir / "AppRun")
    os.chmod(appdir / "AppRun", 0o755)
    # RecompLauncher reads recomplauncher.json from the AppImage root before unpacking and runs the named program
    # (the AppImage entry is rebound to AppRun; the root Aionios wrapper is the plain CLI fallback in an unpacked
    # folder or a local Developer build).
    shutil.copy2(Path(__file__).resolve().parent / "linux" / "Aionios", appdir / "Aionios")
    os.chmod(appdir / "Aionios", 0o755)
    shutil.copy2(REPO / "recomplauncher.json", appdir / "recomplauncher.json")
    shutil.copy2(Path(__file__).resolve().parent / "linux" / "aionios.desktop", appdir / "aionios.desktop")
    shutil.copy2(Path(__file__).resolve().parent / "linux" / "aionios.png", appdir / "aionios.png")
    os.symlink("aionios.png", appdir / ".DirIcon")

    # Drop bytecode caches before shipping (they record absolute builder paths).
    for pc in list(appdir.rglob("__pycache__")):
        if pc.is_dir():
            shutil.rmtree(pc, ignore_errors=True)

    # ---- private-content check (no builder paths in the shipped files) ---------------------------------------------
    if not a.allow_private:
        r = subprocess.run([sys.executable, str(REPO / "tools" / "build" / "check_package_private.py"), str(appdir)],
                           capture_output=True, text=True)
        if r.returncode != 0:
            print(r.stdout[-4000:], r.stderr[-2000:], sep="\n")
            raise SystemExit("the package carries builder/private paths; fix the inputs (see above) or pass --allow-private for a dev build")
    size = sum(p.stat().st_size for p in appdir.rglob("*") if p.is_file())
    print("AppDir: %s (%.0f MB)" % (appdir, size / 1e6))
    if a.no_appimage:
        return 0

    tool = fetch(APPIMAGETOOL_URL, cache / "appimagetool-x86_64.AppImage", APPIMAGETOOL_SHA256)
    os.chmod(tool, 0o755)
    appimage = out / (name + ".AppImage")
    env = dict(os.environ, ARCH="x86_64", APPIMAGE_EXTRACT_AND_RUN="1")
    r = subprocess.run([str(tool), "--no-appstream", str(appdir), str(appimage)], env=env)
    if r.returncode != 0 or not appimage.is_file():
        raise SystemExit("appimagetool failed (%d)" % r.returncode)
    os.chmod(appimage, 0o755)
    print("AppImage: %s (%.0f MB)" % (appimage, appimage.stat().st_size / 1e6))
    return 0


if __name__ == "__main__":
    sys.exit(main())
