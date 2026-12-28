#!/usr/bin/env bash
#
# Builds libmpv for Windows, with Deckard's FFmpeg in it. A shorter ci/build-mingw64-full.sh: only
# the library, and only the parts that Proteus has on Linux too. Run it from the source tree, inside
# the image of FFmpeg-Builds, which brings the compiler and all libraries that FFmpeg needs:
#
#   docker run --rm -v "$PWD:/mpv" -w /mpv -e FFMPEG_COMMIT=... \
#       ghcr.io/ffmpeg-builds/ffmpeg-builds/win64-gpl:latest ./proteus/windows.sh
#
# The result is in artifact-libmpv/.
set -euo pipefail

: "${FFBUILD_PREFIX:?not running in a FFmpeg-Builds image}"
: "${FFMPEG_COMMIT:?which FFmpeg?}"
: "${FFMPEG_REPO:=https://github.com/timsoret/deckard-ffmpeg.git}"

CFLAGS="${CFLAGS/-I${FFBUILD_PREFIX}\/include/-isystem${FFBUILD_PREFIX}/include}"
CXXFLAGS="${CXXFLAGS/-I${FFBUILD_PREFIX}\/include/-isystem${FFBUILD_PREFIX}/include}"

fetch() { # folder, repository, commit or tag
    git init -q "$1"
    git -C "$1" fetch -q --depth=1 "$2" "$3"
    git -C "$1" checkout -q FETCH_HEAD
}
group() { echo "::group::$1"; }
endgroup() { echo "::endgroup::"; }

group "FFmpeg"
fetch ffmpeg "$FFMPEG_REPO" "$FFMPEG_COMMIT"
pushd ffmpeg
# The image is made for the newest FFmpeg. Leave out what this one doesn't know yet or any more.
known=$(./configure --help)
# And what only makes films, or measures and transcribes them. A player has no use for these, and they
# are large. Everything that reads a format stays: FFmpeg has decoders of its own for all of them.
makers=" aom kvazaar mp3lame openh264 rav1e svtav1 theora twolame vmaf vvenc x264 x265 xavs2 xvid "
flags=()
for flag in $FF_CONFIGURE; do
    name=${flag#--enable-}; name=${name#--disable-}; name=${name%%=*}
    if [[ $makers == *" ${name#lib} "* || $name == whisper ]]; then
        echo "only for making films: $flag"
    elif [[ $flag == --enable-lib* && $known != *"-$name "* && $known != *"-$name"$'\n'* ]]; then
        echo "not in this FFmpeg: $flag"
    else
        flags+=("$flag")
    fi
done
./configure --prefix="$FFBUILD_PREFIX" --pkg-config-flags="--static" \
            $FFBUILD_TARGET_FLAGS "${flags[@]}" \
            --extra-cflags="$FF_CFLAGS" --extra-cxxflags="$FF_CXXFLAGS" \
            --extra-libs="$FF_LIBS" --extra-ldflags="$FF_LDFLAGS" \
            --extra-ldexeflags="$FF_LDEXEFLAGS" \
            --cc="$CC" --cxx="$CXX" --ar="$AR" --ranlib="$RANLIB" --nm="$NM" \
            --enable-static --disable-shared --disable-{doc,programs,debug} \
            --disable-openal || { tail -60 ffbuild/config.log; exit 1; }
make -j"$(nproc)"
make install
popd
endgroup

group "LuaJIT"
fetch LuaJIT https://github.com/LuaJIT/LuaJIT.git v2.1
pushd LuaJIT
sed -i "/^Libs\.private/d" etc/luajit.pc    # -ldl, not needed for Windows
make TARGET_SYS=Windows PREFIX="$FFBUILD_PREFIX" HOST_CC="$HOST_CC" \
     CFLAGS="$HOST_CFLAGS" CROSS="$FFBUILD_CROSS_PREFIX" TARGET_CFLAGS="$CFLAGS" \
     BUILDMODE=static XCFLAGS=-DLUAJIT_ENABLE_LUA52COMPAT FILE_T=luajit.exe \
     INSTALL_DEP=src/luajit.exe amalg install
popd
endgroup

cmake_library() { # folder, options...
    cmake -GNinja -S "$1" -B "$1/build" -DCMAKE_TOOLCHAIN_FILE="$FFBUILD_CMAKE_TOOLCHAIN" \
          -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$FFBUILD_PREFIX" \
          -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_SHARED_LIBS=OFF "${@:2}"
    ninja -C "$1/build" install
}

group "libarchive and uchardet"
fetch libarchive https://github.com/libarchive/libarchive.git v3.8.9
cmake_library libarchive -DENABLE_{CAT,CPIO,TAR,TEST,UNZIP,LIBXML2,OPENSSL,PCRE2POSIX}=OFF
fetch uchardet https://gitlab.freedesktop.org/uchardet/uchardet.git v0.0.8
cmake_library uchardet -DBUILD_BINARY=OFF
endgroup

group "libmpv"
# meson runs small test programs with wine, which needs a home that belongs to this user
WINEPREFIX=$(mktemp -d)/wine
export WINEPREFIX WINEDEBUG=-all
meson setup build --cross-file /cross.meson --buildtype=release --prefer-static \
    --default-library=shared \
    -Dc_link_args="$FF_LIBS -L$FFBUILD_PREFIX/lib -liconv" \
    -Dcpp_link_args="$FF_LIBS -L$FFBUILD_PREFIX/lib -liconv" \
    -Dgpl=true -Dlibmpv=true -Dcplayer=false -Dtests=false -Dbuild-date=false \
    -Dlua=luajit -D{d3d11,d3d-hwaccel,gl,gl-dxinterop,gl-win32,iconv,lcms2,libarchive,libcurl}=enabled \
    -D{rubberband,shaderc,spirv-cross,uchardet,vulkan,wasapi,zimg}=enabled \
    -D{javascript,win32-smtc}=disabled \
    || { tail -80 build/meson-logs/meson-log.txt; exit 1; }
meson compile -C build
endgroup

mkdir -p artifact-libmpv/include/mpv
cp -p build/libmpv*.dll build/libmpv*.dll.a LICENSE.GPL artifact-libmpv/
cp -p include/mpv/*.h artifact-libmpv/include/mpv/
"${FFBUILD_CROSS_PREFIX}strip" artifact-libmpv/libmpv*.dll
ls -l artifact-libmpv
