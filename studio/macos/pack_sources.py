#!/usr/bin/env python3
"""After dependencies.py fetch, pack the pinned source cache into a reproducible tar."""

import argparse
import hashlib
import os
from pathlib import Path
import tarfile
import tempfile

import dependencies


def sources():
    files = {}

    def record(path, expected, urls, fetch):
        if path.parent != dependencies.CACHE or not expected or path in files:
            raise ValueError(f"Unexpected archive entry: {path}")
        if path.is_symlink() or not path.is_file():
            raise ValueError(f"Expected a regular file: {path}")
        files[path] = expected
        return path

    for name in dependencies.NAMES + ["wx"]:
        dependencies.handle(name, fetch=True, archive=record)
    return files


def pack(output):
    files = sources()
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        staged = Path(tmp) / "sources.tar"
        # Construct new headers to omit timestamps, local paths, owners and xattrs.
        with tarfile.open(staged, "w", format=tarfile.USTAR_FORMAT) as tar:
            for path in sorted(files):
                info = tarfile.TarInfo(path.relative_to(dependencies.ROOT).as_posix())
                with path.open("rb") as f:
                    info.size = os.fstat(f.fileno()).st_size
                    tar.addfile(info, f)

        # Verify the bytes in the tar against the fetcher's exact SHA-256 pins.
        with tarfile.open(staged, "r:") as tar:
            for member in tar:
                sha = hashlib.sha256()
                with tar.extractfile(member) as f:
                    for chunk in iter(lambda: f.read(1024 * 1024), b""):
                        sha.update(chunk)
                if sha.hexdigest() != files.pop(dependencies.ROOT / member.name):
                    raise ValueError(f"Digest mismatch: {member.name}")
        if files:
            raise ValueError("Missing archives in tar")
        os.link(staged, output)  # Refuse to overwrite an existing file.
    print(dependencies.digest(output), output.name, sep="  ")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="new .tar path")
    pack(parser.parse_args().output)
