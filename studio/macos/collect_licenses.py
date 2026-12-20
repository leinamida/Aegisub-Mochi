#!/usr/bin/env python3
"""Collect notices offline for the pinned Aegisub Mochi macOS build.

Example from the checkout after preparing dependencies:
  python3 studio/macos/collect_licenses.py --out build/Licenses
"""
import argparse
import configparser
from pathlib import Path
import re
import tempfile


UPSTREAM = "https://github.com/TypesettingTools/Aegisub/tree/v3.5.1"
LPEG_URL = "https://www.inf.puc-rio.br/~roberto/lpeg/lpeg-0.10.tar.gz"
MOON_URL = "https://github.com/leafo/moonscript/blob/b0fc077344b3bd3dc6fd503eee0ea05cd604f0c6/README.md"
WX_URL = "https://github.com/wxWidgets/wxWidgets/releases/download/v3.4.0/wxWidgets-3.4.0.tar.bz2"
JIT = "04dca7911ea255f37be799c18d74c305b921c1a6"
FFMPEG = "ff04763ef7cd858605cb118c5626070498f2c49c"
FFMS = "3af2ef2ae47bc30b64597c9e419e5b19c4bda7d8"
GIT_ARCHIVES = {
    "ffmpeg": f"https://gitlab.freedesktop.org/gstreamer/meson-ports/ffmpeg/-/archive/{FFMPEG}/ffmpeg-{FFMPEG}.tar.gz",
    "ffms2": f"https://codeload.github.com/FFMS/ffms2/tar.gz/{FFMS}",
    "freetype2": "https://codeload.github.com/freetype/freetype/tar.gz/refs/tags/VER-2-14-3",
    "fribidi": "https://codeload.github.com/fribidi/fribidi/tar.gz/refs/tags/v1.0.17",
    "dav1d": "https://codeload.github.com/videolan/dav1d/tar.gz/refs/tags/1.5.4",
    "libass": "https://codeload.github.com/libass/libass/tar.gz/refs/tags/0.17.5",
    "harfbuzz": "https://codeload.github.com/harfbuzz/harfbuzz/tar.gz/refs/tags/14.5.1",
}

# From LPEG_URL, lpeg-0.10/lpeg.html, License section as plain text.
# Source tar.gz SHA-256 225fce8002db7a537533c5c83db9bf9926d838c3af8dbdc12746d2c41a9de416
LPEG_LICENSE = """Copyright © 2008 Lua.org, PUC-Rio.

Permission is hereby granted, free of charge,
to any person obtaining a copy of this software and
associated documentation files (the "Software"),
to deal in the Software without restriction,
including without limitation the rights to use,
copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software,
and to permit persons to whom the Software is
furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice
shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
"""

# From MOON_URL, License (MIT) section.
# README.md SHA-256 a0fd514713b3a900aa4e67c184a1662726d124265be38a897e349e4c37db6860
MOON_LICENSE = """Copyright (C) 2025 by Leaf Corcoran

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
"""

# Directory in Licenses, release or revision, pinned source directory, files.
MANIFEST = (
    ("Aegisub", "3.5.1 + Mochi", "@source", "LICENCE"),
    ("wxWidgets", "3.4.0 + Mochi patch", "@wx",
     "docs/licence.txt docs/lgpl.txt docs/gpl.txt 3rdparty/nanosvg/LICENSE.txt "
     "3rdparty/pcre/LICENCE.md src/jpeg/README src/png/LICENSE src/png/AUTHORS "
     "src/stc/scintilla/License.txt src/stc/lexilla/License.txt"),
    ("Boost", "1.83.0", "boost_1_83_0", "LICENSE_1_0.txt"),
    ("dav1d", "1.5.4", "dav1d", "COPYING doc/PATENTS"),
    ("FFmpeg", FFMPEG, "ffmpeg",
     "LICENSE.md COPYING.LGPLv2.1 COPYING.LGPLv3 COPYING.GPLv2 COPYING.GPLv3 CREDITS"),
    ("FFMS2", FFMS, "ffms2", "COPYING etc/COPYING.GPLv3"),
    ("FreeType", "2.14.3", "freetype2",
     "LICENSE.TXT docs/FTL.TXT docs/GPLv2.TXT src/bdf/README src/pcf/README"),
    ("FriBidi", "1.0.17", "fribidi", "COPYING AUTHORS"),
    ("HarfBuzz", "14.5.1", "harfbuzz", "COPYING AUTHORS src/ms-use/COPYING"),
    ("Hunspell", "1.7.2", "hunspell-1.7.2",
     "license.hunspell license.myspell COPYING COPYING.LESSER COPYING.MPL AUTHORS"),
    ("ICU", "67.1", "icu", "LICENSE"),
    ("libass", "0.17.5", "libass", "COPYING"),
    ("Luabins", "subprojects/luabins", "luabins", "COPYRIGHT AUTHORS"),
    ("LuaJIT", JIT, "LuaJIT-" + JIT, "COPYRIGHT LICENSE.build"),
    ("uchardet", "0.0.8", "uchardet-0.0.8", "COPYING AUTHORS LICENSE.build"),
)

# Extract comment blocks only. Many of the libraries have additional per-file
# notices, e.g. MatroskaParser, the Khronos headers, FFmpeg and dav1d.
HEADERS = {
    "Aegisub": "src libaegisub automation/include automation/autoload automation/demos",
    "dav1d": "src include",
    "FFmpeg": "libavcodec libavformat libavutil libswresample libswscale",
    "FFMS2": "src/core include",
    "FreeType": "src include",
    "FriBidi": "lib",
    "HarfBuzz": "src",
    "libass": "libass",
    "uchardet": "src",
}
EXT = {".c", ".h", ".hh", ".hpp", ".cpp", ".cc", ".mm", ".m", ".lua",
       ".moon", ".asm", ".inc", ".inl", ".S"}
COMMENTS = re.compile(
    r"/\*[^*]*\*+(?:[^/*][^*]*\*+)*/|--\[\[[\s\S]*?\]\]|"
    r"(?:^[ \t]*(?://|--|;)[^\n]*(?:\n|$))+", re.M)
TERMS = re.compile(
    r"redistributions? in binary|permission (?:is hereby |to |is granted)|"
    r"redistribution and use|license block|the origin of this software|"
    r"(?:redistribution|redistribute)[^\n]+(?:permitted|allowed)", re.I)


def write(root, name, data):
    if isinstance(data, str):
        data = data.encode("utf-8")
    if not data.strip() or b"\x00" in data or b"/Users/" in data or b"/private/var/" in data:
        raise ValueError("Unexpected notice data: " + str(name))
    target = root / name
    target.parent.mkdir(parents=True, exist_ok=True)
    with target.open("xb") as f:
        f.write(data)


def notices(component, path):
    blocks = {}
    for directory in HEADERS[component].split():
        src = path / directory
        if not src.is_dir():
            raise FileNotFoundError(src)
        for item in sorted(src.rglob("*")):
            if item.suffix not in EXT or item.is_symlink() or not item.is_file():
                continue
            rel = item.relative_to(path).as_posix()
            if "/tests/" in rel or "/test/" in rel:
                continue
            raw = item.read_bytes()
            if b"copyright" not in raw.lower():
                continue
            try:
                text = raw.decode("utf-8-sig")
            except UnicodeDecodeError:
                text = raw.decode("latin-1")
            for part in COMMENTS.finditer(text.replace("\r\n", "\n")):
                block = part.group().strip()
                if "copyright" not in block.lower():
                    continue
                if (not TERMS.search(block) and not rel.startswith("libaegisub/lua/modules/lpeg.")
                        and not (component == "FriBidi" and "Lesser General Public" in block)):
                    continue
                if len(block) > 20000:
                    raise ValueError("Check unusually long notice: " + rel)
                blocks.setdefault(block, []).append(rel)
    if not blocks:
        raise ValueError("No notices found for " + component)
    return ("Source-file notices from " + component +
            ". Some files are platform or build-option specific.\n\n" +
            "\n\n".join("\n".join(names) + "\n\n" + block
                        for block, names in blocks.items()) + "\n")


def source_url(args, name, folder):
    if folder == "@source":
        return UPSTREAM
    if folder == "@wx":
        return WX_URL
    if folder == "luabins":
        return UPSTREAM + "/subprojects/luabins"
    if folder in GIT_ARCHIVES:
        return GIT_ARCHIVES[folder]
    cfg = configparser.ConfigParser(interpolation=None)
    with (args.source / "subprojects" / (name.lower() + ".wrap")).open() as f:
        cfg.read_file(f)
    wrap = cfg["wrap-file"]
    if wrap["directory"] != folder:
        raise ValueError("Check pinned directory for " + name)
    url = wrap["source_url"].replace("http://", "https://")
    if not url.startswith("https://"):
        raise ValueError("Check source URL for " + name)
    return url


def collect(args, output):
    index = []
    for name, version, folder, files in MANIFEST:
        path = {"@source": args.source, "@wx": args.wx}.get(folder, args.subprojects / folder)
        dest = output / name
        for filename in files.split():
            write(dest, filename, (path / filename).read_bytes())
        if name in HEADERS:
            write(dest, "File-notices.txt", notices(name, path))
        index.append(f"{name}/   {version}\n  {source_url(args, name, folder)}")
    write(output, "LPeg/License.txt", LPEG_LICENSE)
    write(output, "MoonScript/License.txt", MOON_LICENSE)
    index.extend([f"LPeg/   0.10\n  {LPEG_URL}", f"MoonScript/   0.7.0\n  {MOON_URL}"])
    write(output, "README.txt", f"""Aegisub Mochi · macOS x86_64
版权与许可 / Copyright and license notices

本版本基于 TypesettingTools/Aegisub 3.5.1 开发，由独立分支维护。
主程序许可见 Aegisub/LICENCE。各目录保留相应组件的许可、署名和说明。
File-notices.txt 收录源文件的版权声明，其中包含不同平台和可选模块。
附有多种许可的组件请结合各自的原文与实际构建配置阅读。

源码与重新构建 / Source and rebuilding
  {args.repository}/releases/tag/{args.tag}
  {args.repository}/releases/download/{args.tag}/{args.archive}
  在对应版本下下载源码和依赖包。构建步骤见源码内的 studio/macos/README.md。
  See the matching release for the sources and dependencies. The build and
  relinking instructions are in studio/macos/README.md in the source tree.
  The wxWidgets patch is in studio/patches/wxWidgets-3.4.0-plus.patch.

组件说明 / Component notes
  wxWidgets includes PCRE2, NanoSVG, IJG JPEG, libpng, Scintilla and Lexilla.
  This software is based in part on the work of the Independent JPEG Group.
  Portions of this software are copyright © 2026 The FreeType Project
  (https://freetype.org). All rights reserved.
  This application uses FFmpeg (libavformat, libavcodec, libavutil,
  libswresample and libswscale). The FFmpeg build reports LGPL version 2.1
  or later. See FFmpeg/LICENSE.md and FFmpeg/COPYING.LGPLv2.1.
  FFMS2/COPYING describes the upstream binary configuration. The FFMS2
  source notices are in FFMS2/File-notices.txt.
  FriBidi is included. See FriBidi/COPYING for the GNU Lesser General
  Public License. Hunspell includes MySpell. See Hunspell/license.hunspell
  and Hunspell/license.myspell. The uchardet sources include Mozilla's
  Universal Charset Detector. See uchardet/COPYING.
  The Aegisub notices include MatroskaParser and the Khronos GL headers.

上游源码索引 / Upstream sources

""" + "\n\n".join(index) + "\n")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--source", type=Path, default=Path.cwd(), help="Aegisub source tree")
    cli.add_argument("--subprojects", type=Path, help="Prepared Meson subprojects")
    cli.add_argument("--wx", type=Path, help="Unpacked wxWidgets source")
    cli.add_argument("--out", type=Path, default=Path("Licenses"),
                     help="New directory for the notices")
    cli.add_argument("--repository", default="https://github.com/leinamida/Aegisub-Mochi")
    cli.add_argument("--tag", default="mochi-1.0.0-beta.1")
    cli.add_argument("--archive", default="Mochi-1.0.0-beta.1-dependency-sources.tar")
    args = cli.parse_args()
    args.subprojects = args.subprojects or args.source / "subprojects"
    args.wx = args.wx or args.source / "build-studio-deps/wxWidgets-3.4.0"
    args.repository = args.repository.rstrip("/")
    if not re.fullmatch(r"https://github\.com/[\w.-]+/[\w.-]+", args.repository):
        cli.error("--repository must be an HTTPS GitHub repository URL")
    if not all(re.fullmatch(r"[\w.-]+", x) for x in (args.tag, args.archive)):
        cli.error("Use a plain release tag and dependency archive filename")
    if args.out.exists() or args.out.is_symlink():
        cli.error("--out must be a new directory")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.out.parent) as tmp:
        stage = Path(tmp) / "Licenses"
        collect(args, stage)
        stage.rename(args.out)
    print("Wrote", sum(p.is_file() for p in args.out.rglob("*")), "notice files")


if __name__ == "__main__":
    main()
