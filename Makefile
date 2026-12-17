ARCH := sh
CROSS_COMPILE ?= sh4-linux-
export ARCH CROSS_COMPILE
src := out/linux-6.12.122-axe
build := $(CURDIR)/out/build
payload := $(src)/drivers/media/dvb-frontends/tp2_payload.h
firmware := firmware/idl4k-1.25.0.157.bin

.DEFAULT_GOAL := kernel
.PHONY: prepare kernel-config kernel
prepare: $(src)/.axe-prepared

$(src)/.axe-prepared: kernel/series kernel/prepare.sh $(wildcard kernel/patches/*.patch)
	sh kernel/prepare.sh

kernel-config: prepare
	cp kernel/idl4k_defconfig $(src)/arch/sh/configs/
	$(MAKE) -C $(src) O=$(build) idl4k_defconfig

$(payload): $(firmware) tools/verify-tp2.py | prepare
	python3 tools/verify-tp2.py --image $< --header > $@.tmp
	mv $@.tmp $@

kernel: kernel-config $(payload)
	cp kernel/drivers/*.c kernel/drivers/*.h $(src)/drivers/media/dvb-frontends/
	$(MAKE) -C $(src) O=$(build) vmlinux modules
	mkdir -p out/modules
	cp kernel/modules/Kbuild kernel/modules/*.c out/modules/
	$(MAKE) -C $(src) O=$(build) M=$(CURDIR)/out/modules modules

packages := base tools admin editor minisatip sat nfs openssl
programs := $(patsubst tools/target/%.c,out/userspace/bin/%,$(wildcard tools/target/*.c))
.PHONY: userspace release usb
userspace: $(packages:%=out/pkg/%.done) $(programs)

out/pkg/%.done: packages/%.sh packages/build.sh packages/sources
	sh packages/build.sh $*
	touch $@

out/pkg/base.done: configs/busybox.config $(wildcard patches/busybox*.patch)
out/pkg/tools.done: configs/dropbear.h
out/pkg/minisatip.done: patches/minisatip-pid-lookup.patch patches/minisatip-stream-batching.patch patches/minisatip-pmt-index.patch
out/pkg/nfs.done: patches/nfs-utils-musl.patch

out/userspace/bin/axe-nand: tools/target/nand-maintenance.h
out/userspace/bin/upgrade-fw: tools/target/upgrade-fw.c tools/target/nand-maintenance.h out/pkg/editor.done | prepare
	mkdir -p $(@D)
	$(CROSS_COMPILE)gcc -Os -static -s -D__user= -I$(src)/include/uapi/mtd -Iout/pkg/fw-zlib $< out/pkg/fw-zlib/libz.a -o $@
out/userspace/bin/%: tools/target/%.c | prepare
	mkdir -p $(@D)
	$(CROSS_COMPILE)gcc -Os -static -s -D__user= -I$(src)/include/uapi/mtd $< -o $@

ifeq ($(words $(filter usb release,$(MAKECMDGOALS))),2)
$(error Build usb and release separately)
endif

usb: dest := out/usb
release: dest := out
usb release: kernel userspace
	mkdir -p $(dest)
	python3 tools/rootfs.py $@
	$(MAKE) -C $(src) O=$(build) CONFIG_INITRAMFS_SOURCE=$(CURDIR)/out/rootfs.list vmlinux
	$(CROSS_COMPILE)objcopy -O binary -R .note -R .note.gnu.build-id -R .comment -R .stab -R .stabstr -S $(build)/vmlinux out/Image
	python3 -B tools/pack.py out/Image $(dest)/stage100.fw --target $@
	@if [ "$@" = usb ]; then \
		python3 -B tools/pack_usb_boot.py $(dest)/stage100.fw && \
		(cd $(dest) && sha256sum stage100.fw idl4k.scr > SHA256SUMS); \
	else sha256sum out/stage100.fw > out/stage100.fw.sha256; fi
