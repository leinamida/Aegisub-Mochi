#!/usr/bin/env python3
"""Run Studio's synthetic C++ checks against a trusted, built Meson/Ninja tree.

From the repository root on macOS, run python3 studio/tests/run.py --build build
after compiling the aegisub target. Use NINJA to select a Ninja executable.
No app window, personal subtitle files or user profile is needed.
"""
import argparse
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
SUITES = {
    "navigation": ("navigation_probe.cpp", "command/grid.cpp", ()),
    "split": ("smart_split_test.cpp", "command/edit.cpp", ()),
    "timing": ("qc_v2_probe.cpp", "dialog_timing_processor.cpp",
               ("src_ass_dialogue.cpp.o", "src_compat.cpp.o")),
    "text": ("text_v2_probe.cpp", "search_replace_engine.cpp", ("src_ass_dialogue.cpp.o",)),
}


def between(source, start, stop):
    i = source.index(start)
    return source[i:source.index(stop, i)]


def fixture(suite, src):
    """Inject native code into the two fixtures that mock UI-only dependencies."""
    filename, implementation, _ = SUITES[suite]
    test = (HERE / filename).read_text(encoding="utf-8")
    if suite == "navigation":
        grid = (src / implementation).read_text(encoding="utf-8")
        header = (src / "command/command.h").read_text(encoding="utf-8")
        notices = grid.split('#include "command.h"')[0] + header.split("#pragma once")[0]
        body = between(header, "#define CMD_NAME(", "\n") + "\n"
        body += between(grid, "enum class ReviewStep", "struct grid_sort_actor final")
        reg = between(grid, "reg(std::make_unique<grid_line_review>",
                      "reg(std::make_unique<grid_sort_actor>")
        return notices + test.replace("// INSERT_COMMANDS", body).replace("// INSERT_REGISTRATION", reg)
    if suite == "timing":
        processor = (src / implementation).read_text(encoding="utf-8")
        body = between(processor, "static int get_closest_kf",
                       "\n}\n}\n\nvoid ShowTimingProcessorDialog") + "\n}\n"
        return processor.split("#include")[0] + test.replace("// INSERT_PROCESS", body)
    return test


def compiler_args(db, src, implementation):
    # Keep the SDK, toolchain, dependency flags and C++ dialect of this build.
    # Compile the generated unit separately from the application's PCH and
    # explicitly turn on the assertions used by the navigation and split tests.
    entry = next((e for e in db if e["file"].endswith("/src/" + implementation)), None)
    if not entry:
        raise SystemExit(f"Missing compile command for {implementation}")
    args = entry.get("arguments") or shlex.split(entry["command"])
    if "-MD" not in args:
        raise SystemExit("Expected a Clang compile command from Meson/Ninja")
    args = args[:args.index("-MD")]
    if "-include-pch" in args:
        i = args.index("-include-pch")
        del args[i:i+2]
    args = [a for a in args if a != "-fpch-instantiate-templates"]
    return args + ["-I", src, "-UNDEBUG", "-Wno-deprecated-copy-with-user-provided-copy"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=HERE.parents[1],
                        help="Aegisub repository root (defaults to the checkout containing this script)")
    parser.add_argument("--build", type=Path, help="Meson build directory (defaults to <source>/build)")
    parser.add_argument("--suite", choices=list(SUITES), help="Run just one group")
    args = parser.parse_args()
    root = args.source.resolve()
    build = (args.build or root / "build").resolve()
    src = root / "src"
    if not (src / "command/smart_split.h").is_file():
        parser.error("Pass the Studio repository root with --source")
    ninja = shutil.which(os.environ.get("NINJA", "ninja"))
    if not ninja:
        parser.error("Add Ninja to PATH or set NINJA to its executable")
    if not (build / "compile_commands.json").is_file() or not (build / "aegisub").is_file():
        parser.error("Build the aegisub target first and pass its build directory with --build")
    db = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    link = shlex.split(subprocess.check_output(
        [str(Path(ninja).resolve()), "-t", "commands", "-s", "aegisub"], cwd=build, text=True))
    if link[1:3] != ["-o", "aegisub"]:
        parser.error("Expected the macOS Meson/Ninja link command for aegisub")
    with tempfile.TemporaryDirectory(prefix="studio-tests-") as folder:
        for suite in ([args.suite] if args.suite else SUITES):
            print(f"Running {suite}", flush=True)
            filename, implementation, objects = SUITES[suite]
            cpp = Path(folder) / filename
            cpp.write_text(fixture(suite, src), encoding="utf-8")
            target = Path(folder) / suite
            flags = compiler_args(db, src, implementation)
            deps = [] if suite == "navigation" else [
                a for a in link[3:] if not a.endswith(".o") or a.endswith(objects)]
            subprocess.run([*flags, cpp, "-Wl,-dead_strip", "-o", target, *deps], cwd=build, check=True)
            subprocess.run([target], cwd=folder, check=True, timeout=30)


if __name__ == "__main__":
    main()
