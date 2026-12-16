unpack openssl-3.5.10.tar.gz
cd openssl-3.5.10
./Configure linux-generic32 --cross-compile-prefix=sh4-linux- \
    --prefix=/usr --openssldir=/etc/ssl no-shared no-module no-dso \
    no-asm no-tests no-docs -Os -static
make -j"$jobs" build_sw
sh4-linux-strip -o "$dest/usr/bin/openssl" apps/openssl
mkdir -p "$dest/etc/ssl"
cp apps/openssl.cnf "$dest/etc/ssl/"
