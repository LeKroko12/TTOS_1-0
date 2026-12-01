# TTOS 1.0 - Central Build System (delegates to canonical scripts/build_iso.py)

PYTHON ?= python3

.PHONY: all iso run run-stealth run-virtio test test-stealth release clean

all: iso

iso:
	$(PYTHON) scripts/build_iso.py

run:
	$(PYTHON) scripts/build_iso.py --run

run-stealth:
	$(PYTHON) scripts/build_iso.py --run --stealth

run-virtio:
	$(PYTHON) scripts/build_iso.py --run --virtio

test:
	$(PYTHON) scripts/build_iso.py --test

test-stealth:
	$(PYTHON) scripts/build_iso.py --test --stealth

release:
	$(PYTHON) scripts/build_iso.py --release

clean:
	rm -rf build/kernel build/user build/user_obj build/iso_root \
	       build/ttos.elf build/libttos_rust.a build/initrd.tar build/models.tar \
	       build/ttos-test.iso build/ttfs-test.img build/serial-test.log \
	       build/ttos-test-b.iso build/serial-test-b.log build/release \
	       ttos-1.0.iso
