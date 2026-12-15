export CC=sh4-linux-gcc AR=sh4-linux-ar RANLIB=sh4-linux-ranlib CFLAGS=-Os LDFLAGS=-static
strip=sh4-linux-strip
unpack dropbear-2026.95.tar.bz2
unpack openssh-10.6p2.tar.gz
unpack ethtool-6.15.tar.xz
cd "$work/dropbear-2026.95"
./configure --host=sh4-linux --enable-static --disable-zlib --disable-syslog \
    --disable-lastlog --disable-utmp --disable-utmpx --disable-wtmp --disable-wtmpx --disable-pam
cp "$root/configs/dropbear.h" localoptions.h
make -j"${JOBS:-4}" PROGRAMS="dropbear dbclient dropbearkey dropbearconvert scp" MULTI=1 STATIC=1
"$strip" -o "$dest/bin/dropbearmulti" dropbearmulti
cd "$work/openssh-10.6p2"
./configure --host=sh4-linux --without-openssl --without-zlib --without-pam --without-selinux --without-libedit
make -j"${JOBS:-4}" sftp-server
"$strip" -o "$dest/usr/libexec/sftp-server" sftp-server
cd "$work/ethtool-6.15"
./configure --host=sh4-linux --disable-netlink --disable-pretty-dump
make -j"${JOBS:-4}" ethtool
"$strip" -o "$dest/sbin/ethtool" ethtool
