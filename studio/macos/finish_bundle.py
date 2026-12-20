#!/usr/bin/env python3
"""Give the local Meson app bundle a distinct Studio identity and ad-hoc signature."""
from pathlib import Path
import plistlib
import shutil
import subprocess
import tempfile


def finish(build):
    name = "Aegisub Studio 2"
    src = build / "Aegisub.app"
    out = build / (name + ".app")
    if out.exists() or out.is_symlink():
        raise FileExistsError(out)
    info = plistlib.loads((src / "Contents/Info.plist").read_bytes())
    if info.get("CFBundleExecutable") != "aegisub":
        raise RuntimeError("Expected the bundle from the Meson osx-bundle target")
    with tempfile.TemporaryDirectory(dir=build) as work:
        temp = Path(work) / out.name
        shutil.copytree(src, temp, symlinks=True)
        contents = temp / "Contents"
        exe = contents / "MacOS/aegisub"
        if b"studio/review/list" not in exe.read_bytes():
            raise RuntimeError("Studio commands missing from the binary")
        exe.rename(exe.with_name("Aegisub-Studio-2"))
        info.update(CFBundleName=name, CFBundleDisplayName=name,
                    CFBundleIdentifier="local.aegisub.studio351v2.preview",
                    CFBundleExecutable="Aegisub-Studio-2", CFBundleVersion="9914.82",
                    CFBundleShortVersionString="3.5.1")
        info.pop("CFBundleSignature", None)
        for doc in info.get("CFBundleDocumentTypes", []):
            doc["LSHandlerRank"] = "None"
        (contents / "Info.plist").write_bytes(plistlib.dumps(info, sort_keys=False))
        subprocess.run(["codesign", "--force", "--sign", "-", temp], check=True)
        subprocess.run(["codesign", "--verify", "--strict", "--deep", temp], check=True)
        temp.rename(out)
    print(out)


if __name__ == "__main__":
    finish(Path(__file__).resolve().parents[2] / "build-studio")
