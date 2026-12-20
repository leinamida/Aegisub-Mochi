#!/usr/bin/env python3
"""Fetch pinned sources for the macOS build. Run 'fetch' then 'prepare'.
No upstream build steps are invoked. Existing source trees are left alone.
"""
import argparse
import configparser
from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile
import sys

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "subprojects"
CACHE = ROOT / "build-studio-deps" / "archives"
CACHE.mkdir(parents=True, exist_ok=True)
FFMPEG = "ff04763ef7cd858605cb118c5626070498f2c49c"
FFMS2 = "3af2ef2ae47bc30b64597c9e419e5b19c4bda7d8"
NAMES = ["boost", "ffmpeg", "icu", "ffms2", "harfbuzz", "freetype2", "fribidi",
         "dav1d", "libass", "hunspell", "luajit", "uchardet"]
CX = "https://codeload.github.com/"
RELEASES = "https://github.com/mesonbuild/wrapdb/releases/download/"
GIT = {
    "ffmpeg": "https://gitlab.freedesktop.org/gstreamer/meson-ports/ffmpeg/-/archive/{0}/ffmpeg-{0}.tar.gz".format(FFMPEG),
    "ffms2": CX + "FFMS/ffms2/tar.gz/" + FFMS2,
    "freetype2": CX + "freetype/freetype/tar.gz/refs/tags/VER-2-14-3",
    "fribidi": CX + "fribidi/fribidi/tar.gz/refs/tags/v1.0.17",
    "dav1d": CX + "videolan/dav1d/tar.gz/refs/tags/1.5.4",
    "libass": CX + "libass/libass/tar.gz/refs/tags/0.17.5",
    "harfbuzz": CX + "harfbuzz/harfbuzz/tar.gz/refs/tags/14.5.1"
}
# SHA-256 of this build's tag/commit archives. File wraps use the hashes in v3.5.1.
GUARDS = {
    "ffmpeg": "1f2c40609c3cec167f5e006a9748774af52a9d827c95e39b1606ee77f7205950",
    "ffms2": "fb7ae3d336d1f49e2a7fade721833778fc312d31fb9f3c811eaf81cc4a170517",
    "freetype2": "dc49de6b01a266eef4876a4dd34d9842c475d3e28ff2eff63bd2fb760ab56261",
    "fribidi": "ab015bb040b2ff4bf815813c21948947dad1e0186473359e99a8881c79878d5d",
    "dav1d": "a1d5b63d2d38ec9bd03acf643caa51fa22edd1e89c5a109c4807717216bbec07",
    "libass": "fa286fc9ee1ba3b932703a3df7b8474d01dc8abe29ec69b6fa68781dc4bf7acc",
    "harfbuzz": "a058ff4c32dad1e163cd62dce4bca81035f7fbc060bc52fc97f6079c4446ec44"
}


def digest(f):
    h = hashlib.sha256()
    with f.open("rb") as fp:
        for chunk in iter(lambda: fp.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def archive(f, expected, urls, fetch):
    if f.is_file():
        sha = digest(f)
        if not expected or sha == expected:
            print(f.name, sha, flush=True)
            return f
        print("Bad cached digest", f.name, sha, file=sys.stderr)
    if not fetch:
        raise ValueError("need fetch: " + f.name)
    for url in urls:
        if not url:
            continue
        print("Fetching", f.name, url, flush=True)
        with tempfile.TemporaryDirectory(dir=CACHE) as temp:
            tmp = Path(temp) / f.name
            if subprocess.run(["/usr/bin/curl", "-q", "-fsSL", "--connect-timeout", "20",
                               "--max-time", "300", "--proto", "=https", "--proto-redir", "=https",
                               "-o", str(tmp), url]).returncode:
                continue
            sha = digest(tmp)
            if expected and sha != expected:
                print("Hash rejected", f.name, sha, file=sys.stderr)
                continue
            with tmp.open("rb") as fp:
                if not fp.read(8).startswith((b"\x1f\x8b", b"\xfd7zXZ", b"PK\x03\x04", b"BZh")):
                    print("Not expected archive type", f.name, file=sys.stderr)
                    continue
            tmp.replace(f)
            print(f.name, sha, flush=True)
            return f
    raise ValueError("source download failed: " + f.name)


def handle(name, fetch, archive=archive):
    if name == "wx":
        archive(CACHE / "wxWidgets-3.4.0.tar.bz2",
                "e23668b201f7be4379db70006e307414657a1739300c3720f5915947533031f9",
                ["https://github.com/wxWidgets/wxWidgets/releases/download/v3.4.0/wxWidgets-3.4.0.tar.bz2"], fetch)
        return
    conf = configparser.ConfigParser(interpolation=None)
    conf.read(SRC / (name + ".wrap"))
    w = conf[conf.sections()[0]]
    directory = w.get("directory", name)
    dst = SRC / directory
    if name in GIT:
        rev = {"ffmpeg": FFMPEG, "ffms2": FFMS2}.get(name, w["revision"])
        source = archive(CACHE / (name + "-" + rev + ".tar.gz"), GUARDS[name], [GIT[name]], fetch)
    else:
        url = w["source_url"].replace("http://", "https://")
        source = archive(CACHE / w["source_filename"], w["source_hash"], [url, w.get("source_fallback_url")], fetch)
    patch = None
    if "patch_url" in w:
        release = name + "_" + w["wrapdb_version"]
        patch = archive(CACHE / w["patch_filename"], w["patch_hash"],
                        [RELEASES + release + "/" + w["patch_filename"], w["patch_url"]], fetch)
    if fetch:
        return
    if dst.exists():
        if not (dst / "meson.build").is_file():
            raise ValueError("inspect existing directory: " + str(dst))
        print("Keeping", name, flush=True)
        return
    with tempfile.TemporaryDirectory(dir=CACHE) as t:
        temp = Path(t)
        # bsdtar refuses traversal and symlink-parent writes by default.
        subprocess.run(["/usr/bin/tar", "-xf", str(source), "--no-same-owner", "-C", t], check=True)
        entries = list(temp.iterdir())
        if len(entries) != 1 or not entries[0].is_dir() or entries[0].is_symlink():
            raise ValueError("unexpected layout: " + name)
        tree = temp / directory
        if entries[0] != tree:
            entries[0].rename(tree)
        for entry in tree.rglob("*"):
            if entry.is_symlink():
                entry.resolve().relative_to(tree)
        if patch:
            subprocess.run(["/usr/bin/tar", "-xf", str(patch), "--no-same-owner", "-C", t], check=True)
        if "patch_directory" in w:
            shutil.copytree(SRC / "packagefiles" / w["patch_directory"], tree, dirs_exist_ok=True)
        if not (tree / "meson.build").is_file():
            raise ValueError("missing Meson build: " + name)
        tree.rename(dst)
    print("Prepared", name, flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("mode", choices=("fetch", "prepare"))
    p.add_argument("names", nargs="*", help="optional dependency names")
    args = p.parse_args()
    names = args.names or NAMES + ["wx"]
    if not set(names).issubset(NAMES + ["wx"]):
        p.error("unknown dependency")
    errors = []
    with ThreadPoolExecutor(max_workers=6 if args.mode == "fetch" else 3) as pool:
        jobs = [pool.submit(handle, name, args.mode == "fetch") for name in names]
        for job in jobs:
            try:
                job.result()
            except Exception as e:
                print("ERROR", e, file=sys.stderr, flush=True)
                errors.append(e)
    return bool(errors)


if __name__ == "__main__":
    sys.exit(main())
