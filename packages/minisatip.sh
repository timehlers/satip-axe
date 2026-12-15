rev=e77a30cc8e43ad8d67a4680663f079801cf19199
repo=$dl/minisatip
if [ ! -d "$repo" ]; then
    git clone --no-checkout https://github.com/catalinii/minisatip.git "$repo"
fi
git -C "$repo" cat-file -e "$rev^{commit}" || git -C "$repo" fetch origin "$rev"
git clone --local --no-checkout "$repo" src
git -C src checkout --detach "$rev"
git -C src apply "$root/patches/minisatip-v2-axe-sh4.patch"
cmake -S src -B build -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=sh4 \
    -DCMAKE_C_COMPILER=sh4-linux-gcc -DCMAKE_CXX_COMPILER=sh4-linux-g++ \
    -DCMAKE_BUILD_TYPE=Release -DSTATIC=ON -DLINUXDVB=ON -DAXE=OFF -DSRT=OFF \
    -DDVBCA=OFF -DDVBCSA=OFF -DNETCVCLIENT=OFF -DCXX23=OFF -DBUILD_TESTING=OFF
cmake --build build -j "$jobs" --target minisatip
sh4-linux-strip -o minisatip build/minisatip
gzip -nc9 minisatip > "$dest/usr/sbin/minisatip.gz"
