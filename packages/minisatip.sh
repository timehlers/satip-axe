prefix=$work/prefix
# libdvbcsa comes from packages/libdvbcsa.sh (shared with the VDR dvbapi plugin).
test -s "$csa/lib/libdvbcsa.a" || { echo "Build libdvbcsa first" >&2; exit 1; }
mkdir -p "$prefix"
cp -R "$csa/." "$prefix/"
checkout srt https://github.com/Haivision/srt.git 899348d8318eb9a3c5a5b6ec43c4a1114288773a
cmake -S srt -B transport -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=sh4 \
    -DCMAKE_C_COMPILER=sh4-linux-gcc -DCMAKE_CXX_COMPILER=sh4-linux-g++ \
    -DCMAKE_BUILD_TYPE=MinSizeRel -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
    -DENABLE_APPS=OFF -DENABLE_SHARED=OFF -DENABLE_ENCRYPTION=OFF
cmake --build transport -j "$jobs" --target install
checkout minisatip https://github.com/catalinii/minisatip.git c810d6f21b7e4d26d73037af610532d0d29b42d0
patch -d minisatip -p1 -F0 < "$root/patches/minisatip-pid-lookup.patch"
patch -d minisatip -p1 -F0 < "$root/patches/minisatip-stream-batching.patch"
patch -d minisatip -p1 -F0 < "$root/patches/minisatip-pmt-index.patch"
patch -d minisatip -p1 -F0 < "$root/patches/minisatip-axe-standby.patch"
patch -d minisatip -p1 -F0 < "$root/patches/minisatip-axe-sources.patch"
# The separate rt-minisatip tree is also the unmodified lab overlay base.
if [ "$1" = minisatip ]; then
    sed -i 's/\r$//' minisatip/src/csa.cpp
    patch -d minisatip -p1 -F0 < "$root/patches/minisatip-queue.patch"
    patch -d minisatip -p1 -F0 < "$root/patches/minisatip-queue-perf.patch"
fi
cmake -S minisatip -B build -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=sh4 \
    -DCMAKE_C_COMPILER=sh4-linux-gcc -DCMAKE_CXX_COMPILER=sh4-linux-g++ \
    -DCMAKE_BUILD_TYPE=MinSizeRel -DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_CXX_FLAGS="-I$prefix/include" -DSTATIC=ON -DLINUXDVB=ON -DSRT=ON \
    -DDVBCA=OFF -DDVBCSA=ON -DNETCVCLIENT=OFF -DCXX23=OFF -DBUILD_TESTING=OFF
cmake --build build -j "$jobs" --target minisatip
if [ "$1" = rt-minisatip ]; then
    sh4-linux-nm build/minisatip | grep ' T axe_host_decrypt$'
    sh4-linux-nm build/minisatip | grep ' T dvbcsa_bs_decrypt$'
fi
sh4-linux-strip -o "$dest/sbin/minisatip" build/minisatip
mkdir -p "$dest/usr/share/minisatip/html"
cp minisatip/html/* "$dest/usr/share/minisatip/html/"
if [ "$1" = minisatip ]; then
    printf '%s\n' "$work/minisatip/src" > "$work.source"
    mv "$work.source" "$root/out/pkg/minisatip.source"
fi
