ARCH := sh
CROSS_COMPILE ?= sh4-linux-
export ARCH CROSS_COMPILE
src := out/linux-6.12.122-axe
build := $(CURDIR)/out/build
payload := $(src)/drivers/media/dvb-frontends/tp2_payload.h
firmware := firmware/idl4k-1.25.0.157.bin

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
