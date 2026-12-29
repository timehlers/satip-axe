#!/bin/sh
# Sourced by build-vdr.sh in out/vdr-sh4 after the standard VDR build.
checkout() {
    if [ ! -d "$1" ]; then git clone -q "https://github.com/$2.git" "$1"; fi
    git -C "$1" archive -o "$obj/$1.tar" "$3"
    mkdir "$obj/$1"
    tar xf "$obj/$1.tar" -C "$obj/$1"
}
obj=$(mktemp -d "$PWD/static.XXXXXX")
checkout streamdev vdr-projects/vdr-plugin-streamdev f1e0353267fa519a13a148b895b8612194b0b020
checkout dvbapi manio/vdr-plugin-dvbapi 52ed8b060d77bd359d84b46f6b8904f17eb24924
csa=$out/pkg/libdvbcsa/lib/libdvbcsa.a
test -s "$csa" || { echo "Build libdvbcsa first (make out/pkg/libdvbcsa.done)" >&2; exit 1; }
test -s "$(dirname "$csa")/../include/dvbcsa/dvbcsa_queue.h" || {
    echo "Rebuild libdvbcsa for the AXE queue API" >&2; exit 1
}
patch -F0 -d "$obj/dvbapi" -p1 < "$root/tools/vdr-musl/dvbapi-queue.patch"
if [ "${VDR_POOL:-no}" = yes ]; then
    patch -F0 -d "$obj/dvbapi" -p1 < "$root/tools/vdr-musl/dvbapi-pid.patch"
    patch -F0 -d "$obj/dvbapi" -p1 < "$root/tools/vdr-musl/dvbapi-run.patch"
fi
ln -s "$PWD/vdr-2.8.4" "$obj/vdr"
cp vdr-2.8.4/plugin.c "$obj/"
patch -d "$obj" -p1 < "$root/tools/vdr-musl/static.patch"
(
    cd "$obj"
    flags="-Os -I. -Ivdr -I$root/tools/vdr-musl -include compat.h"
    "$CXX" $flags -c plugin.c -o loader.o
    for src in streamdev/libdvbmpeg/*.c; do
        "$CC" -Os -Istreamdev -c "$src" -o "mpeg-$(basename "$src").o"
    done
    for src in streamdev/common.c streamdev/server/*.c streamdev/tools/*.c streamdev/remux/*.c; do
        "$CXX" $flags -Istreamdev -DPLUGIN_NAME_I18N='"streamdev-server"' \
            -DVDRPluginCreator=CreateStreamdev -DVDRPluginDestroyer=DestroyStreamdev \
            -c "$src" -o "stream-$(basename "$src").o"
    done
    for src in dvbapi/*.cpp dvbapi/cscrypt/des.cpp; do
        "$CXX" $flags -I"$(dirname "$csa")/../include" -DLIBDVBCSA -DLIBDVBCSA_NEW -DPLUGIN_NAME_I18N='"dvbapi"' \
            -DVDRPluginCreator=CreateDvbapi -DVDRPluginDestroyer=DestroyDvbapi \
            -c "$src" -o "api-$(basename "$src").o"
    done
    set --
    for file in vdr/*.o; do
        [ "$file" = vdr/plugin.o ] || set -- "$@" "$file"
    done
    "$CXX" -static -Wl,-z,stack-size=1048576 "$@" ./*.o vdr/libsi/libsi.a "$csa" \
        -L"$prefix/lib" -ljpeg "$cap/libcap.a" -lfontconfig -lfreetype -lexpat -lpthread -ldl -lm -o vdr-static
)
