#!/usr/bin/env python3
"""Remove the known static dependency build root from a staged Intel executable.

Run after stripping debug symbols and removing temporary rpaths, before signing.
Creates a new file, never modifies input or overwrites existing files. The
output needs a new signature. Only the known wxWidgets, FFmpeg and LuaJIT
strings of this dependency build are eligible. Reject any other home paths.
"""
import argparse
import collections
import os
from pathlib import Path
import re
import struct


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def sections(data):
    magic, cpu, _, kind, ncmds, cmdsize = struct.unpack_from("<6I", data)
    require((magic, cpu, kind) == (0xfeedfacf, 0x1000007, 2),
            "Expected a thin x86_64 Mach-O executable")
    end = 32 + cmdsize
    pos = 32
    spans = {}
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", data, pos)
        require(size >= 8 and pos + size <= end <= len(data), "Invalid load command")
        if cmd == 0x19:  # LC_SEGMENT_64
            count = struct.unpack_from("<I", data, pos + 64)[0]
            require(72 + 80 * count <= size, "Invalid section count")
            for i in range(count):
                name, seg, _, length, offset = struct.unpack_from(
                    "<16s16sQQI", data, pos + 72 + 80 * i)
                name = name.rstrip(b"\0")
                if seg.rstrip(b"\0") == b"__TEXT" and name in (b"__cstring", b"__const"):
                    require(end <= offset <= offset + length <= len(data),
                            "Invalid string section")
                    spans[name] = offset, offset + length
        pos += size
    require(pos == end and len(spans) == 2, "Unexpected Mach-O layout")
    return spans


def clean(data, prefix):
    require(prefix.startswith("/Users/") and prefix.endswith("/Aegisub-Studio-Build")
            and prefix.isascii(), "Expected an absolute ASCII Studio dependency build root")
    # /System/Library is read-only on the target OS. Keep all existing offsets.
    root = "/System/Library/Aegisub-Mochi/"
    require(len(prefix) >= len(root) + 1, "Build root too short")
    placeholder = root + "Build-Root".ljust(len(prefix) - len(root), "_")[:len(prefix) - len(root)]
    require(not os.path.lexists(placeholder), "Reserved placeholder already exists")
    spans = sections(data)
    totals = collections.Counter()
    for encoding, name in (("ascii", b"__cstring"), ("utf-32-le", b"__const")):
        lo, hi = spans[name]
        old = prefix.encode(encoding)
        new = placeholder.encode(encoding)
        for hit in re.finditer(re.escape(old), data):
            a, b = hit.span()
            require(lo <= a and b <= hi, "Unexpected path outside approved string section")
            suffix = data[b:min(b + 256, hi)].decode(encoding, "replace")
            if suffix.startswith("/deps/wxWidgets-3.4.0/"):
                key = "wxWidgets diagnostics"
            elif encoding == "utf-32-le" and suffix.startswith("/local\0"):
                key = "wxWidgets prefix"
            elif encoding == "ascii" and suffix.startswith("/local -Dwrap_mode="):
                key = "FFmpeg configuration"
            elif encoding == "ascii" and suffix.startswith(
                ("/local/share/luajit-2.1/", "/local/share/lua/5.1/", "/local/lib/lua/5.1/")
            ):
                key = "LuaJIT fallback"
            else:
                raise SystemExit("Unrecognized use of the build prefix, refusing to proceed")
            data[a:b] = new
            totals[key] += 1
    for encoding in ("ascii", "utf-16-le", "utf-16-be", "utf-32-le", "utf-32-be"):
        require("/Users/".encode(encoding) not in data, "Remaining home path, refusing to write")
    require(totals, "No matching build paths")
    print(f"Replaced {sum(totals.values())} references under {placeholder}")
    print(dict(totals))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--prefix", required=True)
    args = parser.parse_args()
    require(args.input.is_file() and not args.input.is_symlink(), "Use a regular input file")
    data = bytearray(args.input.read_bytes())
    clean(data, args.prefix)
    with args.output.open("xb") as out:
        out.write(data)
        os.fchmod(out.fileno(), 0o755)
    print("Sign the staged executable or containing bundle before use.")


if __name__ == "__main__":
    main()
