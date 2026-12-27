# Static libdvbcsa for minisatip and the optional VDR dvbapi plugin.
# Installed to out/pkg/libdvbcsa (include/, lib/libdvbcsa.a); both users link it.
#
# 1.2.0 plus the unreleased upstream merge request 18 series (basis of 1.3.0:
# faster bitslice engine, ICAM kept). On the STi7108 this decrypts about 76 %
# more packets per second than plain 1.2.0. -fno-tree-vectorize: GCC 14
# vectorises the bitslice loops at -O3 although SH4 has no vector unit.
checkout libdvbcsa https://code.videolan.org/videolan/libdvbcsa.git 8400cb726f8cd60d525c973cd5a196af1d9f7268
patch -d libdvbcsa -p1 -F0 < "$root/patches/libdvbcsa-1.2.0-mr18.patch"
cd libdvbcsa
autoreconf -fi
# configure appends -O3 -funroll-loops; explicit -f options still take precedence.
CFLAGS=-fno-tree-vectorize ./configure --host=sh4-linux --prefix="$csa" --disable-shared --disable-mmx --disable-sse2
make -j"$jobs"
rm -rf "$csa"
make install
. "$root/packages/rt/build.sh"
printf '%s\n' "$PWD" > "$work.source"
mv "$work.source" "$csa.source"
