export CC=sh4-linux-gcc AR=sh4-linux-ar RANLIB=sh4-linux-ranlib CFLAGS=-Os LDFLAGS=-static
strip=sh4-linux-strip
unpack ncurses_6.5+20250216.orig.tar.gz
unpack nano_8.4.orig.tar.xz
unpack binutils_2.44.orig.tar.xz
nc=$work/ncurses-6.5-20250216
cd "$nc"
./configure --host=sh4-linux --prefix=/usr --with-build-cc=gcc --without-shared --without-debug --without-ada --without-tests --without-manpages --without-cxx --without-cxx-binding --enable-widec --without-progs --with-default-terminfo-dir=/usr/share/terminfo
make -j"$jobs" libs
cd "$work/nano-8.4"
gl_cv_func_strcasecmp_works=yes NCURSESW_CFLAGS="-I$nc/include" \
    NCURSESW_LIBS="-L$nc/lib -lncursesw" CPPFLAGS="-I$nc/include" \
    LDFLAGS="-static -L$nc/lib" ./configure --host=sh4-linux \
    --enable-utf8 --disable-nls --disable-libmagic --disable-speller
make -j"$jobs" all
sh4-linux-strip -o "$dest/usr/bin/nano" src/nano
cd "$work/binutils-2.44"
./configure --host=sh4-linux --target=sh4-linux --disable-gdb --disable-gprof --disable-gprofng --disable-gas --disable-ld --disable-nls --disable-shared --disable-werror --without-zstd --disable-sim --disable-plugins
make -j"$jobs" MAKEINFO=true all-binutils
# libtool drops ordinary -static at the final link.
make -C binutils -W addr2line.o LDFLAGS=-all-static addr2line
sh4-linux-strip -o "$dest/usr/bin/addr2line" binutils/addr2line
cd "$work"
