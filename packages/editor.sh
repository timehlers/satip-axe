export CC=sh4-linux-gcc AR=sh4-linux-ar RANLIB=sh4-linux-ranlib CFLAGS=-Os LDFLAGS=-static
strip=sh4-linux-strip
unpack ncurses-6.6.tar.gz
unpack nano-9.3.tar.xz
unpack binutils-2.47.tar.xz
nc=$work/ncurses-6.6
cd "$nc"
./configure --host=sh4-linux --prefix=/usr --with-build-cc=gcc --without-shared --without-debug --without-ada --without-tests --without-manpages --without-cxx --without-cxx-binding --enable-widec --without-progs --with-default-terminfo-dir=/usr/share/terminfo
make -j"$jobs" libs
mkdir -p "$dest/usr/share/terminfo"
tic -x -e vt100,vt220,linux,screen,screen-256color,xterm,xterm-256color,tmux,tmux-256color -o "$dest/usr/share/terminfo" misc/terminfo.src
cd "$work/nano-9.3"
gl_cv_func_strcasecmp_works=yes NCURSESW_CFLAGS="-I$nc/include" \
    NCURSESW_LIBS="-L$nc/lib -lncursesw" CPPFLAGS="-I$nc/include" \
    LDFLAGS="-static -L$nc/lib" ./configure --host=sh4-linux \
    --enable-utf8 --disable-nls --disable-libmagic --disable-speller
make -j"$jobs" all
sh4-linux-strip -o "$dest/usr/bin/nano" src/nano
cd "$work/binutils-2.47"
./configure --host=sh4-linux --target=sh4-linux --disable-gdb --disable-gprof --disable-gprofng --disable-gas --disable-ld --disable-nls --disable-shared --disable-werror --without-zstd --disable-sim --disable-plugins
make -j"$jobs" MAKEINFO=true all-binutils
# Reuse the pinned binutils zlib for the standalone SH4 updater.
mkdir -p "$root/out/pkg/fw-zlib"
cp zlib/libz.a zlib/zlib.h zlib/zconf.h "$root/out/pkg/fw-zlib/"
# libtool drops ordinary -static at the final link.
make -C binutils -W addr2line.o LDFLAGS=-all-static addr2line
sh4-linux-strip -o "$dest/usr/bin/addr2line" binutils/addr2line
cd "$work"
