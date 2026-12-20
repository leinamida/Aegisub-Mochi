# Build Mochi on macOS

The preview was developed on an Intel Mac with an x86_64 deployment target of macOS 13. The Mochi changes are based on the Aegisub v3.5.1 commit `088ca6caa878209e279871f8897273f49342372b`. The original local app was built with Apple Clang 17, Python 3.9, Meson 1.9.2, CMake 3.31.10, Ninja 1.13 and NASM 2.16.03. Other platforms have not been validated for Mochi.

## Branch note

The `feature/mochi-beta3` branch builds the Beta 3 preview with an independent app ID and profile. If you already have this checkout, skip the clone and cd commands. The Beta 1 tag and download refer to the earlier published build. Both builds use the same dependencies.

## Prepare

Use a Git clone so that upstream's version script can generate both `git_version.h` and the bundle substitution file. Install Xcode or its command line tools with an SDK, Python 3, Meson, CMake, Ninja, NASM and pkg-config. For translated interface resources also put GNU gettext's `msgfmt` on PATH before configuration.

```sh
git clone --branch feature/mochi-beta3 https://github.com/leinamida/Aegisub-Mochi.git
cd Aegisub-Mochi
# Optional dependency cache from the Beta 1 release
# tar -xf /path/to/Mochi-1.0.0-beta.1-dependency-sources.tar
bash studio/macos/configure.sh
meson compile -C build-studio -j 4 aegisub
```

Use a clean checkout with a path free of spaces for the macOS build. The helper puts toolchain files under `build-studio-deps/` and dependency trees under `subprojects/`. It respects existing source trees. Use a fresh checkout if those trees were populated with other revisions. Set `JOBS` to change wxWidgets build parallelism.

- [dependencies.py](dependencies.py) downloads and verifies source archives before unpacking them. It pins FFmpeg and FFMS2 to the commits used for Mochi. File-based wraps use the checksums from the upstream project.
- [configure.sh](configure.sh) applies the [Cocoa input method patch](../patches/wxWidgets-3.4.0-plus.patch) to wxWidgets 3.4.0, builds static monolithic wxWidgets and puts that build's `wx-config` on PATH for Meson. The custom editor calls `wxOSXEnablePinyinBacktrack` from that patch. Substituting a stock wxWidgets build can cause a missing symbol. See the [wxWidgets licence](../patches/wxWidgets-LICENCE.txt).
- For a subsequent rebuild use `meson compile -C build-studio -j 4 aegisub`. Keep the build tree and wxWidgets prefix together. If regenerating the Meson configuration, put `$PWD/build-studio-deps/wx-build` first on PATH.

## Rebuild and relink with different libraries

The [dependency archive](https://github.com/leinamida/Aegisub-Mochi/releases/download/mochi-1.0.0-beta.1/Mochi-1.0.0-beta.1-dependency-sources.tar) contains 15 original archives, including the wxWidgets source and Meson overlays. The Git tag supplies application sources, additional overlays and the wxWidgets patch. Extract the archive at the root of a fresh checkout before configuring. The helper verifies the cached files against the pinned digests. To recreate the archive after fetching the cache, run `python3 studio/macos/pack_sources.py sources.tar`.

To relink the statically linked libraries, prepare the tree with the steps above, edit the unpacked source (for example `subprojects/ffmpeg`) and run `meson compile -C build-studio -j 4 aegisub`. For wxWidgets changes first run `cmake --build build-studio-deps/wx-build` and `cmake --install build-studio-deps/wx-build`. Rebuild the bundle and sign your local copy as below. Choose a fresh build directory for incompatible ABI changes. Use a fresh checkout if an earlier app bundle is still present.

## Regression checks

```sh
python3 studio/tests/run.py --build build-studio
```

The runner uses the compiler flags, libraries and selected objects from the specified trusted build tree. It builds small temporary C++ fixtures using synthetic inputs. To run one group, add `--suite navigation`, `--suite split`, `--suite timing` or `--suite text`.

| Suite | Cases | Examples |
| --- | ---: | --- |
| Navigation | 18 | Skipping comments, focus, selection and audio ranges |
| Split | 66 | Unicode boundaries, static formatting and frame timing |
| Timing | 53 | Single-frame gaps, overlaps, three repair modes, VFR, stale and unsafe edits |
| Text | 77 | Moving a word in both directions and replacing visible numbers without editing font tags |

The navigation and timing fixtures extract the relevant function bodies from the checkout and substitute window or project controls. Check the extraction points if you refactor those functions. These tests do not drive a live window or evaluate audio quality.

## Local app bundle

```sh
export AEGISUB_BUNDLE_SIGNATURE=-
meson compile -C build-studio osx-bundle
python3 studio/macos/collect_licenses.py --out build-studio/Licenses
python3 studio/macos/finish_bundle.py --notices build-studio/Licenses
```

The upstream bundle step may download the English dictionaries. [finish_bundle.py](finish_bundle.py) copies the intermediate bundle to `build-studio/Aegisub Mochi Beta 3.app`, sets the preview identifier and document handler rank, and verifies an ad-hoc signature. It refuses to overwrite an existing preview. No notarization or automatic installation is performed.

This recipe builds resources from the checkout. The 1.0 Beta 1 DMG reuses prebuilt localization, icons and bundled automation resources, omits the English dictionaries and uses an explicit version string. Its executable was stripped of debug symbols and build rpaths. The [path cleanup tool](redact_build_paths.py) was used before signing to replace known build paths embedded by this specific x86_64 static dependency build. It is unnecessary for normal developer builds. Resource sets and version strings can therefore differ. No existing Aegisub installation, user profile or personal media is required.

## Native window regression tests

Run these from the checkout root against a trusted macOS build. The first command checks the test code without launching an app. The second creates a separate test bundle under the system temporary directory using the resources from the local build.

```sh
python3 studio/tests/macos/check.py --build build-studio --regress --compile-only
python3 studio/tests/macos/check.py --build build-studio --regress --assets build-studio/Aegisub.app
```

Launch the printed test executable once with no arguments. It opens a real window, uses a disposable profile and checks the shortcut guide, editing, timing, flash repairs, playback and review recovery. Inspect the printed `integration.log` path for the final `RESULT OK` line. The regression suite also generates a short PCM noise fixture for tap timing and pause detection. It tests field approvals, review undo, quality check queues, toolbar visibility, reference imports and timing transfer without using a personal document. Omit `--regress` for just the shortcut guide and migration checks. Keep test bundles separate from release artifacts.

For the optional video matching suite, add `--video-sample /path/to/test.mp4` to the runnable `--regress` build. Use a trusted synthetic 960 × 540 MP4 tagged TV.601. The fixture copies the file into its disposable profile, exercises cancel, per-field preferences, automatic matching, undo/redo and existing documents, and logs `NATIVE VIDEO MATCH PASS`. No test media is bundled in the application.

## Manual smoke test

At 25 fps, use three lines of the same style at 0–1.00 s, 1.04–2.04 s and 2.00–3.00 s. Check for one blank frame followed by a one-frame overlap. On the first row, press Command–Option–2. The first boundary should become shared. The other overlap should remain. Open the review list to check both changed rows, then undo once. During playback, add a mark and check that the current selection stays unchanged.

## Shortcut guide checks

In a separate test profile, select a few characters in a subtitle, open the guide with Command–Option–/, search for 挪词, press Down and toggle it closed. Check that the text selection, timing and edit history are unchanged. Repeat with focus in the audio panel and with the menu entry. Check Escape, the close button and the five-question review. Reassign a key and check the displayed binding. With an old profile, check that the migration preserves an existing binding for the same key in any context. Verify that a deliberate unbinding survives a restart.
