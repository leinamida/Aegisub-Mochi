# Build Studio 2 on macOS

The preview was developed on an Intel Mac with an x86_64 deployment target of macOS 13. The Studio changes are based on the Aegisub v3.5.1 commit `088ca6caa878209e279871f8897273f49342372b`. The original local app was built with Apple Clang 17, Python 3.9, Meson 1.9.2, CMake 3.31.10, Ninja 1.13 and NASM 2.16.03. Other platforms have not been validated for Studio.

## Prepare

Use a Git clone so that upstream's version script can generate both `git_version.h` and the bundle substitution file. Install Xcode or its command line tools with an SDK, Python 3, Meson, CMake, Ninja, NASM and pkg-config. For translated interface resources also put GNU gettext's `msgfmt` on PATH before configuration.

```sh
git clone --branch studio-2 https://github.com/leinamida/Aegisub-Studio.git
cd Aegisub-Studio
bash studio/macos/configure.sh
meson compile -C build-studio -j 4 aegisub
```

Use a clean checkout with a path free of spaces for the macOS build. The helper puts toolchain files under `build-studio-deps/` and dependency trees under `subprojects/`. It respects existing source trees. Use a fresh checkout if those trees were populated with other revisions. Set `JOBS` to change wxWidgets build parallelism.

- [dependencies.py](dependencies.py) downloads and verifies source archives before unpacking them. It pins FFmpeg and FFMS2 to the commits used for Studio. File-based wraps use the checksums from the upstream project.
- [configure.sh](configure.sh) applies the [Cocoa input method patch](../patches/wxWidgets-3.4.0-plus.patch) to wxWidgets 3.4.0, builds static monolithic wxWidgets and puts that build's `wx-config` on PATH for Meson. The custom editor calls `wxOSXEnablePinyinBacktrack` from that patch. Substituting a stock wxWidgets build can cause a missing symbol. See the [wxWidgets licence](../patches/wxWidgets-LICENCE.txt).
- For a subsequent rebuild use `meson compile -C build-studio -j 4 aegisub`. Keep the build tree and wxWidgets prefix together. If regenerating the Meson configuration, put `$PWD/build-studio-deps/wx-build` first on PATH.

## Regression checks

```sh
python3 studio/tests/run.py --build build-studio
```

The runner uses the compiler flags, libraries and selected objects from the specified trusted build tree. It builds small temporary C++ fixtures using synthetic inputs. To run one group, add `--suite navigation`, `--suite split`, `--suite timing` or `--suite text`.

| Suite | Cases | Examples |
| --- | ---: | --- |
| Navigation | 18 | Skipping comments, focus, selection and audio ranges |
| Split | 66 | Unicode boundaries, static formatting and frame timing |
| Timing | 28 | Single-frame gaps and overlaps, rejecting a post-processing result that would erase a six-frame caption |
| Text | 77 | Moving a word in both directions and replacing visible numbers without editing font tags |

The navigation and timing fixtures extract the relevant function bodies from the checkout and substitute window or project controls. Check the extraction points if you refactor those functions. These tests do not drive a live window or evaluate audio quality.

## Local app bundle

```sh
export AEGISUB_BUNDLE_SIGNATURE=-
meson compile -C build-studio osx-bundle
python3 studio/macos/finish_bundle.py
```

The upstream bundle step may download the English dictionaries. [finish_bundle.py](finish_bundle.py) copies the intermediate bundle to `build-studio/Aegisub Studio 2.app`, sets the Studio identifier and document handler rank, and verifies an ad-hoc signature. It refuses to overwrite an existing Studio app. Use the Studio copy for testing. No notarization or automatic installation is performed.

This recipe builds resources from the checkout. The local development preview reused previously built localization and support resources. Resource sets and version strings can therefore differ. No existing Aegisub installation, user profile or personal media is required.

## Manual smoke test

At 25 fps, use three lines of the same style at 0–1.00 s, 1.04–2.04 s and 2.00–3.00 s. Check for one blank frame followed by a one-frame overlap. On the first row, press Command–Option–2. The first boundary should become shared. The other overlap should remain. Open the review list to check both changed rows, then undo once. During playback, add a mark and check that the current selection stays unchanged.
