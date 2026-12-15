checkout oscam https://git.streamboard.info/common/oscam.git 924d83aa8ba1cfaa242030b8ceb38a13565a4ac3
make -C oscam -j"$jobs" CROSS=sh4-linux- EXTRA_LDFLAGS=-static OSCAM_BIN=oscamd
cp oscam/oscamd "$dest/sbin/"
checkout unicable https://github.com/akosinov/unicable.git 6129ccfa3c6e708077a1a527985fe46ecc59e660
sh4-linux-gcc -Os -static -s unicable/dsqsend/senddsq.c -o "$dest/bin/senddsq"
