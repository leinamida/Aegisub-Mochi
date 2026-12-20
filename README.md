# Aegisub Mochi · 麻薯字幕 🍡

**Beta 3 源码预览** · 新增边播边打、智能气口吸附、全片质检、双稿对照和分项核对。字幕表上方的快捷操作栏会随选词、播放和返校切换。[试用说明](studio/README.md) · [从源码编译](studio/macos/README.md)。下方的安装包和安装教程对应 Beta 1。

为连续打轴、中文改稿和返校做的 macOS 字幕编辑器。基于 [TypesettingTools/Aegisub 3.5.1](https://github.com/TypesettingTools/Aegisub/tree/v3.5.1) 独立开发，改进直接集成在编辑器里。打开菜单栏的 **校对** 就能开始。

**[下载 1.0 Beta 1 · Intel Mac 版 DMG](https://github.com/leinamida/Aegisub-Mochi/releases/download/mochi-1.0.0-beta.1/Aegisub-Mochi-1.0.0-beta.1-macOS-x86_64.dmg)**　[发布说明与 SHA-256](https://github.com/leinamida/Aegisub-Mochi/releases/tag/mochi-1.0.0-beta.1)　[中文安装教程](studio/安装与快捷键.txt)　[使用手册](studio/README.md)

> 需要 macOS 13 或更高版本。此包为 Intel x86_64 构建，在 Apple 芯片上未实测。使用本地临时签名，未经 Apple 公证。请先核对下载来源和发布页上的 SHA-256。

## 第一次打开 Beta 1 安装包

1. 双击 DMG，把 **Aegisub Mochi** 拖进 **Applications**。把“练习字幕.ass”复制到桌面，推出磁盘映像。
2. 从“应用程序”启动。如果 macOS 提示无法验证开发者，确认来源和校验值后，按 [Apple 的说明](https://support.apple.com/zh-cn/102445) 从“系统设置 → 隐私与安全性”允许这一次打开。遇到损坏或恶意软件警告请停止。
3. 按 `⌘O` 打开练习字幕，允许载入关联文件。练习自带虚拟视频和静音音轨。按 `⌘⇧G` 找到一帧空白和一帧重叠，再按[练习步骤](studio/README.md)试改其中一处。

## Beta 3 校对流程

| 场景 | 快捷键 | 操作 |
| --- | --- | --- |
| 连续打轴 | `⌘⌥I` | P 播放或暂停，空格开句或换句，回车收尾 |
| 找气口 | `⌘⌥O` | 对比试听句首、句尾或两句的切点 |
| 全片质检 | `⌘⌥Q` | 筛选 18 类疑点，定位或连续返校 |
| 双稿对照 | `⌘⌥C` | 只读载入另一份 ASS 或 SRT，查漏句、错位和数字差异 |
| 分项核对 | `⌘⌥R` · `⌘⌥Z` | 打开校对记录，分开核字、核轴、核属性，后一个键撤回上次核对 |
| 快捷键小抄 | `⌘⌥/` | 打开小抄，再按一次收起 |
| 两句接缝 | `⌘⌥L` · `⌘⌥1 / 2` | 开关联动拖动，或把两句切点提前、推后一帧 |
| 听入点和出点 | `⌘⌥B / E` | 连续听切点两侧各 350 毫秒 |
| 校对断句 | `⌘⌥J / U` | 把句尾挪到下句，或把句首挪到上句，保留原时间 |
| 不停播做标记 | `⌘⌥3 / 4 / 5 / 6` | 标记翻译、时间轴、没听清或屏字 |
| 返校 | `⌘⌥R / N / P` | 看修改记录、跳下一处、只回放改过的地方 |
| 查闪帧 | `⌘⇧G` · `⌘⌥G` | 看清单，或跳到下一处疑点并试听 |

Beta 3 可用 `⌘⌥7 / 8 / 9` 开关连续返校、核对并继续、重听。保存字幕后可跨次恢复本机进度，标记与核对状态不会写入 ASS。Beta 3 使用独立的 `~/Library/Application Support/Aegisub Mochi Beta 3/`。请用字幕副本试用。

## 开发与许可

- [macOS 编译与重新链接](studio/macos/README.md) · [回归测试](studio/tests/run.py) · [相对上游的改动](https://github.com/leinamida/Aegisub-Mochi/compare/088ca6caa878209e279871f8897273f49342372b...feature/mochi-beta3)
- Beta 3 源码位于 `feature/mochi-beta3`，默认分支为 `mochi`，`master` 保留上游代码。此分支需要配套的 wxWidgets 3.4.0 Cocoa 补丁，构建时请先阅读上面的 macOS 说明。
- [Aegisub 许可](LICENCE) · [wxWidgets 许可](studio/patches/wxWidgets-LICENCE.txt) · [依赖来源及许可收集脚本](studio/macos/collect_licenses.py)。发布包中的完整说明位于应用内的 `Contents/Resources/Licenses/`。

---

## Upstream README

# Aegisub

For binaries and general information [see the homepage](http://aegisub.org).

The bug tracker can be found at https://github.com/TypesettingTools/Aegisub/issues.

Support is available on [Discord](https://discord.com/invite/AZaVyPr) or [IRC](irc://irc.rizon.net/aegisub).

## Building Aegisub

### Windows

Prerequisites:

1. Visual Studio (Community edition of any recent version is fine, needs the Windows SDK included)
2. Python 3
3. Meson
4. CMake

There are a few optional dependencies that must be installed and on your PATH:

1. msgfmt, to build the translations (installing from https://mlocati.github.io/articles/gettext-iconv-windows.html seems to be the easiest option)
2. InnoSetup, to build the regular installer (iscc.exe on your PATH)
3. 7zip, to build the regular installer (7z.exe on your PATH)

All other dependencies are either stored in the repository or are included as submodules.

Building:

1. Clone Aegisub's repository: `git clone https://github.com/TypesettingTools/Aegisub.git`
2. From the Visual Studio "x64 Native Tools Command Prompt", generate the build directory: `meson build -Ddefault_library=static` (if building for release, add `--buildtype=release`)
3. Build with `cd build` and `ninja`

You should now have a binary: `aegisub.exe`.

Installer:

You can generate the installer with `ninja win-installer` after a successful build. This assumes a working internet connection and installation of the optional dependencies.

You can generate the portable zip with `ninja win-portable` after a successful build.

### OS X

A vaguely recent version of Xcode and the corresponding command-line tools are required.

For personal usage, you can use pip and homebrew to install almost all of Aegisub's dependencies:

    pip3 install meson      # or brew install meson if you installed Python via brew
    brew install cmake ninja pkg-config  libass boost zlib ffms2 fftw hunspell uchardet
    export LDFLAGS="-L/usr/local/opt/icu4c/lib"
    export CPPFLAGS="-I/usr/local/opt/icu4c/include"
    export PKG_CONFIG_PATH="/usr/local/opt/icu4c/lib/pkgconfig"

When compiling on Apple Silicon, replace `/usr/local` with `/opt/homebrew`.

Once the dependencies are installed, build Aegisub with `meson build && meson compile -C build`.

#### Build a local DMG

Homebrew bottles target the macOS release they were built for, which may be
newer than Aegisub's default deployment target. For a local package, target
the current macOS major release and explicitly request an ad-hoc signature.
The resulting DMG is for development and personal use on that macOS release;
release packages use CI's source-built dependencies and the
[macOS release-signing process](docs/developer_docs.md#macos-release-signing).

```bash
deployment_target="$(sw_vers -productVersion)"
meson setup build_static \
  -Ddefault_library=static \
  -Dbuildtype=debugoptimized \
  -Dbuild_osx_bundle=true \
  -Dmacos_deployment_target="${deployment_target}" \
  --force-fallback-for=boost
meson compile -C build_static
meson test -C build_static --verbose
export AEGISUB_BUNDLE_SIGNATURE=-
meson compile osx-bundle -C build_static
meson compile osx-build-dmg -C build_static
```

### Linux or other

#### Build dependencies for Debian-based systems

```
compiler:    build-essential
pkgconfig:   pkg-config  or  pkgconf
meson:       meson ninja-build
gettext:     gettext intltool
fontconfig:  libfontconfig1-dev
libass:      libass-dev
boost:       libboost-chrono-dev libboost-locale-dev libboost-regex-dev libboost-system-dev libboost-thread-dev
zlib:        zlib1g-dev
WxWidgets:   wx3.2-headers libwxgtk3.2-dev
ICU:         icu-devtools libicu-dev
pulse-audio: libpulse-dev
ALSA:        libasound2-dev
OpenAL:      libopenal-dev
ffms2:       libffms2-dev
fftw3:       libfftw3-dev
hunspell:    libhunspell-dev
uchardet:    libuchardet-dev
libcurl:     libcurl4-openssl-dev  or  libcurl4-gnutls-dev
opengl:      libgl1-mesa-dev
gtest:       libgtest-dev
gmock:       libgmock-dev
libportal:   libportal-gtk3-dev
```

I.e. to install on Ubuntu 24.04 run this command:
``` bash
sudo apt install build-essential pkg-config meson ninja-build gettext intltool libfontconfig1-dev libass-dev libboost-chrono-dev libboost-locale-dev libboost-regex-dev libboost-system-dev libboost-thread-dev zlib1g-dev wx3.2-headers libwxgtk3.2-dev icu-devtools libicu-dev libpulse-dev libasound2-dev libopenal-dev libffms2-dev libfftw3-dev libhunspell-dev libuchardet-dev libcurl4-gnutls-dev libgl1-mesa-dev libgtest-dev libgmock-dev libportal-gtk3-dev
```

#### Build Aegisub

``` bash
meson setup build --prefix=/usr/local --buildtype=release --strip -Dsystem_luajit=false -Ddefault_library=static
meson compile -C build
meson install -C build --skip-subprojects luajit
```

#### Packaging
If you are packaging Aegisub for a Linux distribution, here are a few things you may need to know:
- Aegisub depends on LuaJIT and *requires* LuaJIT to be build with Lua 5.2 compatibility enabled.
  We are aware that most distributions do not compile LuaJIT with this flag, and that this complicates packaging for them, see https://github.com/TypesettingTools/Aegisub/issues/239 for a detailed discussion of the situation.

  Like for its other dependencies, Aegisub includes a meson subproject for LuaJIT that can be used to statically link a version of LuaJIT with 5.2 compatibility.
  For distributions that do not allow downloading additional sources at build time, the downloaded LuaJIT subproject is included in the source tarballs distributed with releases.
- When linked against libstdc++, Aegisub needs libstdc++ 6.0.32 or later due to https://gcc.gnu.org/bugzilla/show_bug.cgi?id=95048.
  Aegisub's tests will detect this bug, but if you're not running tests on packaging you'll need to make sure the libstdc++ version is recent enough.
- Aegisub uses OpenGL through wxWidgets. For Aegisub to work directly on Wayland (as opposed to Xwayland), wxWidgets needs to be built with EGL enabled.
  Aegisub will automatically fall back to X11 when it detects missing EGL support.

The following commands are an example for how to build Aegisub with the goal of creating a distribution package:

```bash
meson subprojects download luajit              # Or use the tarball
meson subprojects packagefiles --apply luajit

meson setup builddir --wrap-mode=nodownload --prefix=/usr --buildtype=release -Dsystem_luajit=false -Ddefault_library=static -Dtests=false

meson compile -C builddir
meson install -C builddir --skip-subprojects luajit
```

## Developer Documenation
Some documentation for developers is available in [docs/developer_docs.md](docs/developer_docs.md).

## License

All files in this repository are licensed under various GPL-compatible BSD-style licenses; see LICENCE and the individual source files for more information.
The official Windows and OS X builds are GPLv2 due to including fftw3.
