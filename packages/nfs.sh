unpack libcap-2.78.tar.xz
unpack libtirpc-1.3.8.tar.bz2
unpack rpcbind-1.3.1.tar.bz2
unpack nfs-utils-2.9.2.tar.xz
unpack util-linux-2.42.4.tar.xz
prefix=$work/prefix
cap=$work/libcap-2.78/libcap
make -C "$cap" CROSS_COMPILE=sh4-linux- BUILD_CC=gcc libcap.a
export PKG_CONFIG_LIBDIR=$prefix/lib/pkgconfig CFLAGS="-Os -ffunction-sections -fdata-sections"
export CPPFLAGS="-I$cap/include -I$prefix/include/tirpc -I$prefix/include"
libs="-L$cap -L$prefix/lib"
export LDFLAGS="-static $libs"
cd "$work/libtirpc-1.3.8"
./configure --host=sh4-linux --prefix="$prefix" --sysconfdir=/etc --disable-shared --disable-gssapi --enable-rpcdb
make -j"$jobs" install sysconfdir="$prefix/etc"
cd "$work/rpcbind-1.3.1"
./configure --host=sh4-linux --prefix=/usr --sysconfdir=/etc --without-systemdsystemunitdir --with-rpcuser=nobody --disable-libwrap
make -j"$jobs"
sh4-linux-strip -o "$dest/sbin/rpcbind" rpcbind
sh4-linux-strip -o "$dest/sbin/rpcinfo" rpcinfo
cd "$work/util-linux-2.42.4"
./configure --host=sh4-linux --prefix="$prefix" --disable-shared --disable-all-programs --enable-libuuid --without-python --disable-nls
make -j"$jobs" libuuid.la
mkdir -p "$prefix/include/uuid"
cp .libs/libuuid.a "$prefix/lib/"
cp libuuid/src/uuid.h "$prefix/include/uuid/"
cd "$work"
unpack libnl-3.12.0.tar.gz
cd libnl-3.12.0
./configure --host=sh4-linux --prefix="$prefix" --disable-shared --disable-cli
make -j"$jobs" install
cd "$work/nfs-utils-2.9.2"
export PKG_CONFIG=$(command -v pkg-config)
patch -p1 -F0 < "$root/patches/nfs-utils-musl.patch"
# Build the netlink helper used by exportfs, not the interactive nfsdctl client.
LIBREADLINE_CFLAGS=-I/usr/include LIBREADLINE_LIBS=-lreadline ac_cv_header_uuid_uuid_h=yes ac_cv_lib_event_core_event_base_dispatch=yes ac_cv_header_event2_event_h=yes ./configure --host=sh4-linux --prefix=/usr --sysconfdir=/etc --disable-shared --disable-gss --disable-svcgss --disable-uuid --disable-nfsdcld --disable-nfsdcltrack --disable-nfsrahead --enable-nfsdctl --disable-nfsv4server --disable-libmount-mount --disable-mountconfig --disable-ipv6 --without-systemd --with-rpcgen=/usr/bin/rpcgen --with-statduser=nobody --with-statedir=/var/lib/nfs --with-statdpath=/var/lib/nfs --with-start-statd=/sbin/start-statd --disable-junction --disable-nfsv41 --disable-nfsv4
for dir in include misc nfs nsm export; do
    make -C support/$dir
done
make -C support/reexport libreexport.a
for dir in statd mount mountd nfsd exportfs; do
    make -j"$jobs" -C utils/$dir LDFLAGS="-all-static -Wl,--gc-sections $libs"
done
sh4-linux-strip -o "$dest/sbin/mount.nfs" utils/mount/mount.nfs
sh4-linux-strip -o "$dest/sbin/exportfs" utils/exportfs/exportfs
for dir in statd mountd nfsd; do
    sh4-linux-strip -o "$dest/sbin/rpc.$dir" utils/$dir/$dir
done
sh4-linux-strip -o "$dest/usr/sbin/sm-notify" utils/statd/sm-notify
