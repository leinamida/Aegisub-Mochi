#!/usr/bin/env python3
"""Build a disposable macOS window fixture from a trusted, built Meson tree.

From the checkout root, check all fixtures without opening an app:
    python3 studio/tests/macos/check.py --build build-studio --compile-only --regress

For a runnable bundle, omit --compile-only and pass --assets pointing to an
osx-bundle build of Aegisub.app. The script only builds and verifies the app.
The executable, synthetic profile and report live together in a fresh system
temporary directory. Run each fixture once, without file arguments. The
result is in integration.log. Discard that directory after inspecting it.
"""
import argparse
import json
import os
from pathlib import Path
import plistlib
import shlex
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
REGRESSION = HERE / "regression"
MAIN = "aegisub.p/src_main.cpp.o"


def write_json(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def seed_profile(profile):
    profile.mkdir(mode=0o700)
    write_json(profile / "config.json", {
        "App": {"First Start": False, "Auto": {
            "Check For Updates": False, "Backup": False, "Save": False,
            "Save on Every Change": False, "Load Linked Files": 0}},
        "Video": {"Subtitle Sync": False},
        "Audio": {"Auto": {"Focus": False}},
    })
    for name in ("old", "custom", "unbound", "context", "default", "clean"):
        path = profile / name
        path.mkdir()
        if name == "clean":
            continue
        default = {"time/snap/start_video": ["Shift-A"], "time/snap/end_video": ["Shift-D"]}
        keys = {"Default": default, "Audio": {"audio/scroll/left": ["L"]}}
        if name == "default":
            default["subtitle/find"] = ["Ctrl-Alt-/"]
        if name == "context":
            keys["Audio"]["audio/play/line"] = ["Ctrl-Alt-/", "Ctrl-Alt-O"]
        if name == "custom":
            default["studio/shortcuts"] = ["Ctrl-Alt-Y"]
        write_json(path / "hotkey.json", keys)


def render_fixture(source, run, regress):
    main = source.read_text(encoding="utf-8")

    def inject(original, replacement):
        nonlocal main
        if main.count(original) != 1:
            raise ValueError("Unexpected main.cpp layout near " + original)
        main = main.replace(original, replacement)

    def literal(path):
        return json.dumps(str(path), ensure_ascii=False)

    includes = '#include <fstream>\n#include <cstdlib>\n'
    if regress:
        includes += '#define TEST_REGRESS 1\n#include "studio_checks.h"\n#include "text_v2_window.h"\n'
    includes += '#include "keys_checks.h"\n'
    app = "wxIMPLEMENT_APP(AegisubApp);"
    inject(app, includes + app)
    profile = run / "profile"
    seed_profile(profile)
    init = "config::path = new agi::Path;"
    inject(init, init + f'''
    config::path->SetToken("?user", {literal(profile)});
    config::path->SetToken("?local", {literal(profile)});
    if (config::path->Decode("?user/hotkey.json") != {literal(profile / "hotkey.json")} ||
        config::path->Decode("?local/config.json") != {literal(profile / "config.json")}) std::_Exit(5);
    keytests::log.open({literal(run / "integration.log")});
    keytests::check(keytests::log.good(),"log opened, disposable paths confirmed");''')
    inject("\thotkey::init();", "\tkeytests::redirected_migrations();\n\thotkey::init();")
    inject("\n\t\tNewProjectContext();", "\n\t\tkeytests::start(&NewProjectContext());")
    unit = run / "main_checks.cpp"
    unit.write_text(main, encoding="utf-8")
    return unit


def compile_fixture(build, run, regress, syntax_only):
    db = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    entry = next((el for el in db if el.get("output") == MAIN), None)
    if not entry:
        raise SystemExit("Missing Aegisub entry point in the Meson compile database")
    unit = render_fixture(build / entry["file"], run, regress)
    cmd = entry.get("arguments") or shlex.split(entry["command"])
    cmd = cmd[:cmd.index("-MD")] + ["-I", str(HERE), "-I", str(REGRESSION)]
    # Compile the generated entry point without depending on a cached PCH.
    if "-include-pch" in cmd:
        pos = cmd.index("-include-pch")
        del cmd[pos:pos + 2]
    cmd = [arg for arg in cmd if arg != "-fpch-instantiate-templates"]
    focus = [cmd[0], "-std=c++20", "-mmacosx-version-min=13.0"]

    def compile_one(flags, src, obj):
        options = ["-fsyntax-only"] if syntax_only else ["-c", "-o", obj]
        subprocess.run([*flags, *options, src], cwd=build, check=True)

    compile_one(cmd, unit, run / "main_checks.o")
    compile_one(focus, REGRESSION / "check_focus.mm", run / "check_focus.o")


def bundle(build, run, assets, ninja):
    line = subprocess.check_output(
        [ninja, "-t", "commands", "-s", "aegisub"], cwd=build, text=True)
    link = shlex.split(line)
    if link[1:3] != ["-o", "aegisub"] or link.count(MAIN) != 1:
        raise SystemExit("Expected the macOS Meson/Ninja link command for aegisub")
    app = run / "MochiThreeQA.app"
    out = app / "Contents"
    exe = out / "MacOS/MochiThreeQA"
    exe.parent.mkdir(parents=True)
    link[2] = str(exe)
    link[link.index(MAIN)] = str(run / "main_checks.o")
    link.insert(3, str(run / "check_focus.o"))
    with (run / "link.log").open("w") as stream:
        result = subprocess.run(link, cwd=build, stdout=stream, stderr=subprocess.STDOUT)
    if result.returncode:
        raise SystemExit(f"Link failed, see {run / 'link.log'}")
    for folder in ("Resources", "SharedSupport"):
        shutil.copytree(assets / folder, out / folder)
    info = plistlib.loads((assets / "Info.plist").read_bytes())
    info.update(CFBundleName=exe.name, CFBundleDisplayName=exe.name, CFBundleExecutable=exe.name,
                CFBundleIdentifier="org.aegisub.MochiThreeQA", CFBundleGetInfoString="Window tests")
    for key in ("CFBundleSignature", "CFBundleDocumentTypes", "CFBundleURLTypes", "LSUIElement"):
        info.pop(key, None)
    (out / "Info.plist").write_bytes(plistlib.dumps(info))
    subprocess.run(["codesign", "--force", "--sign", "-", app], check=True)
    subprocess.run(["codesign", "--verify", "--deep", "--strict", app], check=True)
    print("Test executable:", exe)
    print("Report after manual run:", run / "integration.log")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=HERE.parents[2] / "build-studio",
                        help="Trusted Meson build directory (default: build-studio)")
    parser.add_argument("--assets", type=Path, help="Resource bundle (default: <build>/Aegisub.app)")
    parser.add_argument("--ninja", default=os.environ.get("NINJA", "ninja"), help="Ninja command or path")
    parser.add_argument("--compile-only", action="store_true", help="Check fixture syntax only")
    parser.add_argument("--regress", action="store_true",
                        help="Include timing, editing, review persistence and playback checks")
    parser.add_argument("--video-sample", type=Path, help="Optional 960x540 TV.601 MP4 for --regress")
    args = parser.parse_args()
    if args.video_sample and not (args.regress and not args.compile_only and args.video_sample.is_file()):
        parser.error("Pass a local test video with --regress and omit --compile-only")
    build = args.build.resolve()
    if not (build / "compile_commands.json").is_file():
        parser.error("Pass a configured Meson tree with --build")
    os.environ.setdefault("MACOSX_DEPLOYMENT_TARGET", "13.0")
    if not os.environ.get("SDKROOT"):
        os.environ["SDKROOT"] = subprocess.check_output(
            ["xcrun", "--sdk", "macosx", "--show-sdk-path"], text=True).strip()
    if args.compile_only:
        with tempfile.TemporaryDirectory(prefix="mochi-syntax-") as tmp:
            os.environ["CLANG_MODULE_CACHE_PATH"] = str(Path(tmp) / "modules")
            compile_fixture(build, Path(tmp), args.regress, True)
        print("Fixture syntax OK")
        return
    ninja = shutil.which(args.ninja)
    if not ninja:
        parser.error("Pass the Ninja executable with --ninja or set NINJA")
    assets = (args.assets or build / "Aegisub.app").resolve() / "Contents"
    if not all((assets / name).exists() for name in ("Info.plist", "SharedSupport", "Resources")):
        parser.error("Pass an existing Aegisub bundle with --assets")
    run = Path(tempfile.mkdtemp(prefix="mochi-window-checks-")).resolve()
    print("Disposable directory:", run, flush=True)
    os.environ["CLANG_MODULE_CACHE_PATH"] = str(run / "modules")
    compile_fixture(build, run, args.regress, False)
    if args.video_sample:
        shutil.copyfile(args.video_sample, run / "profile" / "旧书店.mp4")
    bundle(build, run, assets, Path(ninja).resolve())


if __name__ == "__main__":
    main()
