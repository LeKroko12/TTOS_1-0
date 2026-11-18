# TTOS 1.0 - Central Build System (WSL2 / Linux x86_64)

CXX      ?= clang++
ASM      ?= nasm
LD       ?= ld.lld
RUSTC    ?= rustc

BUILD_DIR := build
ISO_ROOT  := $(BUILD_DIR)/iso_root
LIMINE_DIR := $(BUILD_DIR)/limine
RUST_LIB   := $(BUILD_DIR)/libttos_rust.a
KERNEL_ELF := $(BUILD_DIR)/ttos.elf
ISO_FILE   := ttos-1.0.iso

CXXFLAGS := --target=x86_64-unknown-none-elf -std=c++20 -O2 -g -Wall -Wextra -MMD -MP \
            -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector \
            -fno-pic -fno-pie -mno-80387 -mno-mmx -mno-sse -mno-sse2 -mno-red-zone \
            -mcmodel=kernel -Ikernel/include -Ikernel

ASMFLAGS := -f elf64 -g -F dwarf
LDFLAGS  := -m elf_x86_64 -nostdlib -static -z max-page-size=0x1000 -T kernel/linker.ld
RUSTFLAGS := --edition=2021 --target=x86_64-unknown-none --crate-type=staticlib \
             --crate-name=ttos_rust -C opt-level=2 -C panic=abort \
             -C code-model=kernel -C relocation-model=static -C target-feature=-sse,-sse2

CPP_SOURCES  := $(shell find kernel -name '*.cpp')
ASM_SOURCES  := $(shell find kernel -name '*.asm')
RUST_SOURCES := $(shell find rust_modules -name '*.rs')

CPP_OBJECTS := $(patsubst %.cpp,$(BUILD_DIR)/%.cpp.o,$(CPP_SOURCES))
CPP_DEPS    := $(CPP_OBJECTS:.o=.d)
ASM_OBJECTS := $(patsubst %.asm,$(BUILD_DIR)/%.asm.o,$(ASM_SOURCES))
OBJECTS     := $(ASM_OBJECTS) $(CPP_OBJECTS)

.PHONY: all limine iso run run-stealth clean

all: $(KERNEL_ELF)

$(RUST_LIB): $(RUST_SOURCES)
	@mkdir -p $(dir $@)
	$(RUSTC) $(RUSTFLAGS) -o $@ rust_modules/lib.rs
	@echo "[TTOS] Built Rust subsystem: $@"

$(KERNEL_ELF): $(OBJECTS) $(RUST_LIB) kernel/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) $(OBJECTS) $(RUST_LIB) -o $@
	@echo "[TTOS] Linked kernel: $@"

$(BUILD_DIR)/%.cpp.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/%.asm.o: %.asm
	@mkdir -p $(dir $@)
	$(ASM) $(ASMFLAGS) $< -o $@

limine:
	@if [ ! -d "$(LIMINE_DIR)" ]; then \
		git clone https://github.com/limine-bootloader/limine.git --branch=v8.x-binary --depth=1 $(LIMINE_DIR); \
	fi
	$(MAKE) -C $(LIMINE_DIR)

iso: $(KERNEL_ELF) limine boot/limine.conf
	@rm -rf $(ISO_ROOT)
	@mkdir -p $(ISO_ROOT)/boot/limine $(ISO_ROOT)/EFI/BOOT
	@cp $(KERNEL_ELF) $(ISO_ROOT)/boot/ttos.elf
	@cp boot/limine.conf $(ISO_ROOT)/boot/limine/limine.conf
	@cp $(LIMINE_DIR)/limine-bios.sys \
	    $(LIMINE_DIR)/limine-bios-cd.bin \
	    $(LIMINE_DIR)/limine-uefi-cd.bin \
	    $(ISO_ROOT)/boot/limine/
	@cp $(LIMINE_DIR)/BOOTX64.EFI $(ISO_ROOT)/EFI/BOOT/
	@cp $(LIMINE_DIR)/BOOTIA32.EFI $(ISO_ROOT)/EFI/BOOT/
	xorriso -as mkisofs -R -r -J -b boot/limine/limine-bios-cd.bin \
		-no-emul-boot -boot-load-size 4 -boot-info-table -hfsplus \
		-apm-block-size 2048 --efi-boot boot/limine/limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(ISO_ROOT) -o $(ISO_FILE)
	$(LIMINE_DIR)/limine bios-install $(ISO_FILE)
	@echo "[TTOS] Built bootable ISO: $(ISO_FILE)"

run: iso
	qemu-system-x86_64 -M q35 -m 512M -cdrom $(ISO_FILE) -serial stdio -vga std

run-stealth: iso
	@echo "[TTOS] Select 'Stealth / RAM-Only Privacy Mode' in the Limine boot menu."
	qemu-system-x86_64 -M q35 -m 512M -cdrom $(ISO_FILE) -serial stdio -vga std -no-reboot

clean:
	rm -rf $(BUILD_DIR) $(ISO_FILE)

-include $(CPP_DEPS)
