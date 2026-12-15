export CC=sh4-linux-gcc CFLAGS=-Os LDFLAGS=-static PKG_CONFIG_LIBDIR=$work
unpack chrony-4.9.tar.gz
unpack mtd-utils-2.3.1.tar.bz2
cd chrony-4.9
./configure --prefix=/ --without-libcap --without-gnutls --without-nettle --without-nss
make -j"$jobs" chronyc chronyd
for name in chronyc chronyd; do
    sh4-linux-strip -o "$dest/sbin/$name" "$name"
done
cd "$work/mtd-utils-2.3.1"
./configure --host=sh4-linux --without-tests --without-lsmtd --without-jffs --without-ubifs \
    --without-zlib --without-lzo --without-zstd --without-crypto --disable-ubihealthd
make -j"$jobs" nandwrite nanddump flash_erase
sh4-linux-strip -o "$dest/usr/sbin/nandwrite2" nandwrite
sh4-linux-strip -o "$dest/usr/sbin/nanddump" nanddump
sh4-linux-strip -o "$dest/usr/sbin/flash_erase" flash_erase
