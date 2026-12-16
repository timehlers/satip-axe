unpack busybox-1.37.0.tar.bz2
cd busybox-1.37.0
patch -F0 -p1 < "$root/patches/busybox-devmem.patch"
patch -F0 -p1 < "$root/patches/busybox-plain-ko.patch"
cp "$root/configs/busybox.config" .config
make ARCH=sh CROSS_COMPILE=sh4-linux- oldconfig </dev/null
make -j"$jobs" ARCH=sh CROSS_COMPILE=sh4-linux- all busybox.links
cp busybox.links "$dest/"
cp busybox "$dest/bin/"
cd "$work"
unpack iperf-3.22.1.tar.gz
cd iperf-3.22.1
./configure --host=sh4-linux --disable-shared --enable-static-bin --without-openssl --without-sctp CFLAGS=-Os
make -j"$jobs" -C src libiperf.la iperf3-main.o
sh4-linux-gcc -static -s -o "$dest/bin/iperf3" src/iperf3-main.o src/.libs/libiperf.a -latomic -lm -pthread
