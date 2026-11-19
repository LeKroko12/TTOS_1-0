# TTOS 1.0 - Central Build System (delegates to canonical scripts/build_iso.py)

PYTHON ?= python3

.PHONY: all iso run run-stealth test test-stealth clean

all: iso

iso:
	$(PYTHON) scripts/build_iso.py

run:
	$(PYTHON) scripts/build_iso.py --run

run-stealth:
	$(PYTHON) scripts/build_iso.py --run --stealth

test:
	$(PYTHON) scripts/build_iso.py --test

test-stealth:
	$(PYTHON) scripts/build_iso.py --test --stealth

clean:
	rm -rf build/kernel build/user build/user_obj build/iso_root \
	       build/ttos.elf build/libttos_rust.a build/initrd.tar \
	       build/ttos-test.iso build/ttfs-test.img build/serial-test.log \
	       ttos-1.0.iso
