ARCH := sh
CROSS_COMPILE ?= sh4-linux-
export ARCH CROSS_COMPILE
OFFLINE ?= 0
export OFFLINE
ifeq ($(OFFLINE),1)
export GIT_ALLOW_PROTOCOL := file
endif
src := out/linux-6.12.122-axe
build := $(CURDIR)/out/build
payload := $(src)/drivers/media/dvb-frontends/tp2_payload.h
firmware := firmware/idl4k-1.25.0.157.bin

.DEFAULT_GOAL := kernel
.PHONY: toolchain
sdk := sh-sh4--musl--stable-2025.08-1
ifeq ($(shell command -v sh4-linux-gcc >/dev/null && command -v sh4-linux-g++ >/dev/null && echo yes),yes)
toolchain:
	@echo "Using $$(command -v sh4-linux-gcc)"
else
export PATH := $(CURDIR)/out/$(sdk)/bin:$(PATH)
toolchain:
	sh tools/toolchain.sh $(sdk)
endif

.PHONY: prepare kernel-config kernel
prepare: $(src)/.axe-prepared

$(src)/.axe-prepared: kernel/series kernel/prepare.sh $(wildcard kernel/patches/*.patch)
	sh kernel/prepare.sh

kernel-config: prepare | toolchain
	cp kernel/idl4k_defconfig $(src)/arch/sh/configs/
	$(MAKE) -C $(src) O=$(build) idl4k_defconfig

$(payload): $(firmware) tools/verify-tp2.py | prepare
	python3 tools/verify-tp2.py --image $< --header > $@.tmp
	mv $@.tmp $@

kernel: kernel-config $(payload)
	cp kernel/drivers/*.c kernel/drivers/*.h $(src)/drivers/media/dvb-frontends/
	printf '#define AXE_VERSION "%s"\n' '$(version)' > $(src)/drivers/media/dvb-frontends/axe-version.h
	$(MAKE) -C $(src) O=$(build) vmlinux modules
	mkdir -p out/modules
	cp kernel/modules/Kbuild kernel/modules/*.c out/modules/
	cp debug/spi-id/axe_spi_id.c out/modules/
	$(MAKE) -C $(src) O=$(build) M=$(CURDIR)/out/modules modules

packages := base tools admin editor libdvbcsa minisatip sat nfs openssl
programs := $(patsubst tools/target/%.c,out/userspace/bin/%,$(wildcard tools/target/*.c))
.PHONY: userspace release usb dist
userspace: $(packages:%=out/pkg/%.done) $(programs)

out/pkg/%.done: packages/%.sh packages/build.sh packages/sources | toolchain
	sh packages/build.sh $*
	touch $@

out/pkg/base.done: configs/busybox.config $(wildcard patches/busybox*.patch)
out/pkg/tools.done: configs/dropbear.h
out/pkg/minisatip.done: patches/minisatip-pid-lookup.patch patches/minisatip-stream-batching.patch patches/minisatip-pmt-index.patch patches/minisatip-axe-standby.patch
out/pkg/minisatip.done: patches/minisatip-axe-sources.patch
out/pkg/minisatip.done: patches/minisatip-queue.patch patches/minisatip-queue-perf.patch
out/pkg/minisatip.done: out/pkg/libdvbcsa.done
out/pkg/libdvbcsa.done: patches/libdvbcsa-1.2.0-mr18.patch $(wildcard packages/rt/*)

# Separate test package for running the client on a lab kernel without flashing.
.PHONY: rt-minisatip
rt-minisatip: out/pkg/rt-minisatip.done
	mkdir -p out/rt-minisatip
	cp out/rt-userspace/sbin/minisatip out/pkg/rt-libdvbcsa/bin/rt-check out/rt-minisatip/
	cp out/pkg/rt-libdvbcsa/bin/queue-check out/rt-minisatip/
	cd out/rt-minisatip && sha256sum minisatip rt-check queue-check > SHA256SUMS
	cd out && tar czf rt-minisatip.tar.gz rt-minisatip
out/pkg/rt-minisatip.done: out/pkg/rt-libdvbcsa.done packages/minisatip.sh packages/build.sh $(wildcard patches/minisatip*.patch) | toolchain
	sh packages/build.sh rt-minisatip
	touch $@
out/pkg/rt-libdvbcsa.done: packages/libdvbcsa.sh packages/build.sh patches/libdvbcsa-1.2.0-mr18.patch $(wildcard packages/rt/*) | toolchain
	sh packages/build.sh rt-libdvbcsa
	touch $@
out/pkg/nfs.done: patches/nfs-utils-musl.patch

out/userspace/bin/axe-nand out/userspace/bin/upgrade-fw: tools/target/nand-maintenance.h tools/target/nand-watchdog.h
out/userspace/bin/upgrade-fw: tools/target/upgrade-fw.c out/pkg/editor.done | prepare toolchain
	mkdir -p $(@D)
	$(CROSS_COMPILE)gcc -Os -static -s -D__user= -I$(src)/include/uapi/mtd -Iout/pkg/fw-zlib $< out/pkg/fw-zlib/libz.a -o $@
out/userspace/bin/%: tools/target/%.c | prepare toolchain
	mkdir -p $(@D)
	$(CROSS_COMPILE)gcc -Os -static -s -D__user= -I$(src)/include/uapi/mtd $< -o $@

ifneq ($(word 2,$(filter usb release dist,$(MAKECMDGOALS))),)
$(error Use make dist or build usb and release separately)
endif

override version := $(shell python3 -B tools/axe_version.py)
ifeq ($(version),)
$(error Missing or invalid VERSION)
endif
.PHONY: test-archive
test-archive:
	python3 -B tools/pack_tests.py
# USB and NAND share the kernel build tree and must be packed sequentially.
dist:
	$(MAKE) usb USB_FIRSTBOOT=0 USB_WDT=0 USB_DIAG=0 AXE_FIRST_KEY=
	$(MAKE) release
usb_suffix := usb$(if $(filter 1,$(USB_WDT)),-wdt)$(if $(filter 1,$(USB_FIRSTBOOT)),-firstboot)$(if $(AXE_FIRST_KEY),-personal)
ifeq ($(USB_DIAG),1)
ifneq ($(usb_suffix),usb)
$(error USB_DIAG requires standard USB settings)
endif
usb_suffix := usb-diag
endif
usb: dest := out/$(usb_suffix)
usb: image := satip-axe-$(version)-$(usb_suffix).fw
release: dest := out
release: image := satip-axe-$(version)-nand.fw
.PHONY: rt-offloader
rt-offloader: kernel out/pkg/libdvbcsa.done
	KBUILD_DIR=$(build) CSA_SRC="$$(cat out/pkg/libdvbcsa.source)" sh debug/rt22/build-assist.sh --image

usb release: rt-offloader userspace
	mkdir -p $(dest)
	python3 tools/rootfs.py $@ $(if $(filter usb,$@),$(if $(filter 1,$(USB_WDT)),--wdt) $(if $(filter 1,$(USB_FIRSTBOOT)),--firstboot) $(if $(filter 1,$(USB_DIAG)),--diag))
	$(MAKE) -C $(src) O=$(build) CONFIG_INITRAMFS_SOURCE=$(CURDIR)/out/rootfs.list vmlinux
	$(CROSS_COMPILE)objcopy -O binary -R .note -R .note.gnu.build-id -R .comment -R .stab -R .stabstr -S $(build)/vmlinux out/Image
	python3 -B tools/pack.py out/Image $(dest)/$(image) --target $@
	@if [ "$@" = usb ]; then \
		python3 -B tools/pack_usb_boot.py $(dest)/$(image) && \
		(cd $(dest) && sha256sum $(image) idl4k.scr > SHA256SUMS) && \
		python3 -m zipfile -c out/satip-axe-$(version)-$(usb_suffix).zip $(dest)/$(image) $(dest)/idl4k.scr $(dest)/SHA256SUMS; \
	else (cd $(dest) && sha256sum $(image) > $(image).sha256 && \
		python3 -B ../tools/pack_nand.py $(image)); fi
