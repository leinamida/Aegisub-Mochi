#!/bin/bash
# From a clean Studio checkout, prepare a local toolchain and configure Meson.
set -euo pipefail
cd "$(dirname "$0")/../.."
export MACOSX_DEPLOYMENT_TARGET=13.0
export SDKROOT="$(xcrun --sdk macosx --show-sdk-path)"
export CC=clang CXX=clang++ OBJC=clang OBJCXX=clang++
deps="$PWD/build-studio-deps"
prefix="$deps/local"
export PATH="$deps/wx-build:$prefix/bin:$PATH"
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig:$prefix/share/pkgconfig:${PKG_CONFIG_PATH:-}"
export CMAKE_PREFIX_PATH="$prefix"
for tool in cmake meson ninja nasm python3 pkg-config; do
    command -v "$tool" >/dev/null || { echo "Missing $tool" >&2; exit 1; }
done

python3 studio/macos/dependencies.py fetch
python3 studio/macos/dependencies.py prepare
if [[ ! -d "$deps/wxWidgets-3.4.0" ]]; then
    tar -xjf "$deps/archives/wxWidgets-3.4.0.tar.bz2" -C "$deps"
    patch -d "$deps/wxWidgets-3.4.0" -p1 < studio/patches/wxWidgets-3.4.0-plus.patch
fi
grep -q wxOSXEnablePinyinBacktrack "$deps/wxWidgets-3.4.0/src/osx/cocoa/window.mm" || {
    echo "Missing wxWidgets IME patch in $deps" >&2
    exit 1
}
cmake -S "$deps/wxWidgets-3.4.0" -B "$deps/wx-build" -G Ninja \
-DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" \
-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 -DCMAKE_CXX_STANDARD=20 \
-DCMAKE_CXX_FLAGS_RELEASE="-O1 -DNDEBUG" -DCMAKE_C_FLAGS_RELEASE="-O1 -DNDEBUG" \
-DwxBUILD_SHARED=OFF -DwxBUILD_MONOLITHIC=ON -DwxBUILD_PRECOMP=ON \
-DwxBUILD_TESTS=OFF -DwxBUILD_SAMPLES=OFF -DwxUSE_WEBVIEW=OFF \
-DwxUSE_LIBPNG=builtin -DwxUSE_LIBTIFF=OFF -DwxUSE_LIBJPEG=builtin \
-DwxUSE_LIBLZMA=OFF -DwxUSE_ZLIB=sys -DwxUSE_STC=ON -DwxUSE_OPENGL=ON \
-DwxUSE_LIBWEBP=OFF -DwxUSE_MEDIACTRL=OFF -DwxUSE_LIBSDL=OFF \
-DwxUSE_SPELLCHECK=OFF -DwxUSE_REGEX=builtin -DwxUSE_CURL=OFF \
-DwxBUILD_INSTALL=ON
cmake --build "$deps/wx-build" --parallel "${JOBS:-4}"
cmake --install "$deps/wx-build"
meson setup build-studio . --wrap-mode=nodownload --prefix="$prefix" \
 -Dbuildtype=release -Doptimization=1 -Db_ndebug=true -Ddebug=false -Ddefault_library=static -Db_pch=true \
 -Dwx_version=3.4.0 -Dbuild_osx_bundle=true -Dtests=false -Denable_update_checker=false \
 -Dmacos_deployment_target=13.0 -Dfftw3=disabled -Dlibpulse=disabled -Dalsa=disabled -Dportaudio=disabled \
 -Dffms2=enabled -Dopenal=enabled -Dlibass:fontconfig=disabled -Dlibass:libunibreak=disabled \
 -Dfreetype2:bzip2=disabled -Dfreetype2:brotli=disabled -Dfreetype2:png=disabled -Dfribidi:bin=false \
 -Dfribidi:tests=false -Dharfbuzz:glib=disabled -Dharfbuzz:gobject=disabled -Dharfbuzz:cairo=disabled \
 -Dharfbuzz:utilities=disabled -Dharfbuzz:tests=disabled -Dffmpeg:bzlib=disabled -Dffmpeg:programs=disabled \
 -Ddav1d:enable_tests=false -Ddav1d:enable_tools=false \
 --force-fallback-for=boost,libass,freetype2,fribidi,harfbuzz,ffms2,libavformat,libavcodec,libswscale,libavutil,libswresample,dav1d,hunspell,uchardet,icu-uc,icu-i18n "$@"
