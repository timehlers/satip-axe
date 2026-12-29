#!/bin/sh
# Build the optional native NFS recorder after a firmware build.
set -eu
cd "$(dirname "$0")/.."
root=$PWD
out=${AXE_OUT:-$root/out}
mkdir -p out/vdr-sh4
cd out/vdr-sh4
prefix=$PWD/sysroot
export PATH="$out/sh-sh4--musl--stable-2025.08-1/bin:$PATH"
export CC=sh4-linux-gcc CXX=sh4-linux-g++ AR=sh4-linux-ar RANLIB=sh4-linux-ranlib
export PKG_CONFIG_LIBDIR=$prefix/lib/pkgconfig
export CFLAGS=-Os CXXFLAGS=-Os
jobs=${JOBS:-6}
deb=https://deb.debian.org/debian/pool/main
fetch() {
    f=${1##*/}
    test -f "$f" || curl -fLSs "$1" -o "$f.part"
    test -f "$f" || mv "$f.part" "$f"
    echo "$2  $f" | sha256sum -c -
    if [ ! -d "$3" ]; then
        mkdir "$3.tmp"
        tar xf "$f" -C "$3.tmp" --strip-components=1
        mv "$3.tmp" "$3"
    fi
}
fetch https://codeload.github.com/vdr-projects/vdr/tar.gz/refs/tags/2.8.4 46a76e576d67de7c38fe642226d826fbf8bdf4bf420b332bd9f52d9336ee2c30 vdr-2.8.4
fetch "$deb/f/freetype/freetype_2.13.3+dfsg.orig.tar.xz" 686ec73cbf6783b245dd068a09ce807b729ac0f8a46dd70f7867923c32fdf4de ft
fetch "$deb/f/fontconfig/fontconfig_2.15.0.orig.tar.xz" 63a0658d0e06e0fa886106452b58ef04f21f58202ea02a94c39de0d3335d7c0e fc
fetch "$deb/e/expat/expat_2.7.1.orig.tar.gz" 85372797ff0673a8fc4a6be16466bb5a0ca28c0dcf3c6f7ac1686b4a3ba2aabb expat
fetch "$deb/libj/libjpeg-turbo/libjpeg-turbo_2.1.5.orig.tar.gz" 254f3642b04e309fee775123133c6464181addc150499561020312ec61c1bf7c jpeg
build() {
    src=$1
    shift
    cmake -S "$src" -B "$src/build-sh" -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=sh4 \
        -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR="$prefix/lib" "$@"
    cmake --build "$src/build-sh" -j "$jobs"
    cmake --install "$src/build-sh"
}
test -f "$prefix/lib/libjpeg.a" || build jpeg -DENABLE_SHARED=OFF -DWITH_TURBOJPEG=OFF -DWITH_SIMD=OFF
test -f "$prefix/lib/libexpat.a" || build expat/expat -DEXPAT_SHARED_LIBS=OFF -DEXPAT_BUILD_TOOLS=OFF -DEXPAT_BUILD_EXAMPLES=OFF -DEXPAT_BUILD_TESTS=OFF -DEXPAT_BUILD_DOCS=OFF
test -f "$prefix/lib/libfreetype.a" || build ft -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON
if [ ! -f "$prefix/lib/libfontconfig.a" ]; then
    (cd fc
     ./configure --host=sh4-linux --prefix="$prefix" --disable-shared --disable-docs --disable-nls --disable-cache-build
     make -C src -j"$jobs" install)
fi
set -- "$out"/pkg/nfs.*/libcap-*/libcap
cap=$1
cat "$root"/tools/vdr-musl/patches/*.patch > vdr-series.patch
case ${VDR_POOL:-no} in
    yes) cat "$root"/tools/vdr-musl/pool/*.patch >> vdr-series.patch ;;
    no) ;;
    *) echo "VDR_POOL must be yes or no" >&2; exit 2 ;;
esac
if ! cmp -s vdr-series.patch vdr-2.8.4/.axe-patch; then
    set -- vdr-2.8.4/vdr.c vdr-2.8.4/i18n.c vdr-2.8.4/remux.h \
        vdr-2.8.4/remux.c vdr-2.8.4/recorder.c vdr-2.8.4/dvbdevice.c \
        vdr-2.8.4/device.c vdr-2.8.4/device.h vdr-2.8.4/ringbuffer.c \
        vdr-2.8.4/receiver.h vdr-2.8.4/recorder.h vdr-2.8.4/ci.h vdr-2.8.4/ci.c
    rm -f vdr-2.8.4/.axe-patch
    tar xf 2.8.4 "$@"
    patch --fuzz=0 -d vdr-2.8.4 -p1 < vdr-series.patch
    cp vdr-series.patch vdr-2.8.4/.axe-patch
    touch "$@"
fi
# The dependency file contains absolute libcap paths from AXE_OUT.
make -C vdr-2.8.4 -W Makefile -j"$jobs" NO_KBD=1 CXX="$CXX" AR="$AR" \
    MAKEDEP="$CXX -MM -MG -I$root/tools/vdr-musl -include compat.h" \
    CXXFLAGS="-Os -I$root/tools/vdr-musl -include compat.h" \
    INCLUDES="-I$PWD/fc -I$prefix/include -I$prefix/include/freetype2 -I$cap/include" \
    LDFLAGS="-L$prefix/lib -static -Wl,-z,stack-size=1048576" \
    LIBS="-ljpeg $cap/libcap.a -lfontconfig -lfreetype -lexpat -lpthread -ldl -lm" vdr

if [ "${TEST_BATCH:-0}" = 1 ]; then
    "$CXX" -Os -static -I"$root/tools/vdr-musl" -include compat.h -Ivdr-2.8.4 \
        -Wl,--wrap=main "$root/debug/test-vdr-batch.cpp" vdr-2.8.4/*.o \
        vdr-2.8.4/libsi/libsi.a -L"$prefix/lib" -ljpeg "$cap/libcap.a" \
        -lfontconfig -lfreetype -lexpat -lpthread -ldl -lm -o test-batch
    for type in 27 2; do
        if [ "$type" = 27 ]; then set -- libx264 -preset ultrafast; else set -- mpeg2video; fi
        ffmpeg -loglevel error -f lavfi -i testsrc2=size=720x576:rate=25 \
            -f lavfi -i sine -t 5 -c:v "$@" -g 25 -b:v 5M -c:a mp2 -f mpegts - |
            qemu-sh4 ./test-batch "$type"
    done
fi

name=axe-vdr-2.8.4
binary=vdr-2.8.4/vdr
if [ "${PLUGINS:-0}" = 1 ]; then
    . "$root/tools/vdr-musl/plugins.sh"
    name=$name-plugins
    binary=$obj/vdr-static
fi
pkg=$(mktemp -d "$PWD/package.XXXXXX")
dir=$pkg/$name
mkdir -p "$dir/config"
sh4-linux-strip -o "$dir/vdr" "$binary"
cp "$root/tools/vdr-musl/run-3.sh" vdr-2.8.4/COPYING "$dir/"
printf '%s\n' '<fontconfig/>' > "$dir/fonts.conf"
cp vdr-2.8.4/sources.conf "$dir/config/"
for channel in 'Das Erste HD' 'ZDF HD' '3sat HD' 'RTL Television'; do
    grep "^$channel[;,]" vdr-2.8.4/channels.conf >> "$dir/config/channels.conf"
done
test "$(wc -l < "$dir/config/channels.conf")" = 4
printf '%s\n' '127.0.0.1' > "$dir/config/svdrphosts.conf"
printf '%s\n' 'DiSEqC = 1' 'UpdateChannels = 0' 'EPGScanTimeout = 0' > "$dir/config/setup.conf"
printf '%s\n' '1:' '4 1175' '2:' '1 1025' '3:' '2 1075' '4:' '3 1125' > "$dir/config/scr.conf"
sed -n '/^# S19.2E .*\[E0 10 5A /s/^# //p' vdr-2.8.4/diseqc.conf > "$dir/config/diseqc.conf"
test "$(wc -l < "$dir/config/diseqc.conf")" = 4
if [ "${PLUGINS:-0}" = 1 ]; then
    cp "$obj/streamdev/COPYING" "$dir/COPYING.streamdev"
    cp "$obj/dvbapi/COPYING" "$dir/COPYING.dvbapi"
    mkdir -p "$dir/config/plugins/streamdev-server"
    printf '%s\n' 127.0.0.1 > "$dir/config/plugins/streamdev-server/streamdevhosts.conf"
    printf '%s\n' 'dvbapi.OSCamHost = 127.0.0.1' 'dvbapi.OSCamPort = 9000' \
        'streamdev-server.StartServer = 1' 'streamdev-server.StartHTTPServer = 1' \
        'streamdev-server.StartIGMPServer = 0' >> "$dir/config/setup.conf"
    (cd "$dir" && sha256sum vdr run-3.sh config/setup.conf \
        config/plugins/streamdev-server/streamdevhosts.conf > SHA256SUMS)
else
    cp "$root/tools/vdr-musl/run.sh" "$dir/"
    (cd "$dir" && sha256sum vdr run.sh run-3.sh > SHA256SUMS)
fi
tar czf "$root/out/$name-sh4.tar.gz" -C "$pkg" "$name"
echo "$dir"
