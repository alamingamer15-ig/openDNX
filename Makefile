CC ?= gcc
CXX ?= g++
LD ?= ld
AARCH64_CC ?= aarch64-linux-gnu-gcc
AARCH64_LD ?= aarch64-linux-gnu-ld
AARCH64_OBJCOPY ?= aarch64-linux-gnu-objcopy
BUILD_DIR := build
KERNEL := $(BUILD_DIR)/kernel.elf
ISO := $(BUILD_DIR)/def-not-linux.iso
I686_KERNEL := $(BUILD_DIR)/kernel-i686.elf
I686_ISO := $(BUILD_DIR)/def-not-linux-i686.iso
AARCH64_KERNEL := $(BUILD_DIR)/kernel-aarch64.elf
AARCH64_IMAGE := $(BUILD_DIR)/kernel-aarch64.img
DISK_IMAGE := $(BUILD_DIR)/disk-ext2.img
BUSYBOX := $(BUILD_DIR)/busybox
COREUTILS := $(BUILD_DIR)/coreutils
INIT_ELF := $(BUILD_DIR)/init.elf
HELLO_ELF := $(BUILD_DIR)/hello_elf.elf
INITRAMFS := $(BUILD_DIR)/initramfs.cpio
MOD_DIR := $(BUILD_DIR)/modules
MOD_NAMES := hello_linux rtc_cmos pci_probe serial_diag
MODULES := $(patsubst %,$(MOD_DIR)/%.ko,$(MOD_NAMES))
C_SOURCES := $(shell find kernel/src -type f -name '*.c' ! -path 'kernel/src/arch/i686/*' ! -path 'kernel/src/arch/aarch64/*' | sort)
ASM_SOURCES := $(shell find kernel/src -type f -name '*.S' ! -path 'kernel/src/arch/i686/*' ! -path 'kernel/src/arch/aarch64/*' | sort)
CXX_SOURCES := $(shell find kernel/src -type f -name '*.cpp' ! -path 'kernel/src/arch/i686/*' ! -path 'kernel/src/arch/aarch64/*' | sort)
OBJECTS := $(patsubst %.c,$(BUILD_DIR)/obj/%.o,$(C_SOURCES)) $(patsubst %.cpp,$(BUILD_DIR)/obj/%.o,$(CXX_SOURCES)) $(patsubst %.S,$(BUILD_DIR)/obj/%.o,$(ASM_SOURCES))
DEPS := $(patsubst %.c,$(BUILD_DIR)/obj/%.d,$(C_SOURCES)) $(patsubst %.cpp,$(BUILD_DIR)/obj/%.d,$(CXX_SOURCES))
CPPFLAGS := -Ikernel/include
CXXFLAGS := -std=c++23 -O2 -Wall -Wextra -Wpedantic -ffreestanding -fno-builtin -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -fno-sized-deallocation -fno-stack-protector -fno-pic -fno-pie -fno-asynchronous-unwind-tables -fno-unwind-tables -m64 -mcmodel=small -mno-red-zone -mgeneral-regs-only -mno-mmx -mno-sse -mno-sse2
CFLAGS := -std=c11 -O2 -Wall -Wextra -Wpedantic -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie -fno-asynchronous-unwind-tables -fno-unwind-tables -m64 -mcmodel=small -mno-red-zone -mgeneral-regs-only -mno-mmx -mno-sse -mno-sse2
I686_CFLAGS := -m32 -std=c11 -O2 -Wall -Wextra -Wpedantic -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie -fno-asynchronous-unwind-tables -fno-unwind-tables
AARCH64_CFLAGS := -std=c11 -O2 -Wall -Wextra -Wpedantic -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie -fno-asynchronous-unwind-tables -fno-unwind-tables -mgeneral-regs-only -march=armv8-a
.PHONY: all kernel modules apps initramfs iso kernel-i686 iso-i686 kernel-aarch64 image-aarch64 busybox coreutils init userspace disk-image run clean
all: kernel kernel-i686 kernel-aarch64
kernel: $(KERNEL)
kernel-i686: $(I686_KERNEL)
kernel-aarch64: $(AARCH64_KERNEL)
image-aarch64: $(AARCH64_IMAGE)
busybox: $(BUSYBOX)
coreutils: $(COREUTILS)
$(COREUTILS): scripts/build-coreutils.sh
	bash scripts/build-coreutils.sh
init: $(INIT_ELF)
apps: $(INIT_ELF) $(HELLO_ELF)
initramfs: $(INITRAMFS)
$(INITRAMFS): $(BUSYBOX) $(COREUTILS) $(INIT_ELF) $(HELLO_ELF) $(MODULES) scripts/make-initramfs.sh
	env -u BASH_ENV bash scripts/make-initramfs.sh $@
userspace: $(BUSYBOX) $(COREUTILS) $(INIT_ELF) $(HELLO_ELF)
$(BUSYBOX): scripts/build-busybox.sh
	bash scripts/build-busybox.sh
$(INIT_ELF): userspace/init.S
	@mkdir -p $(BUILD_DIR)
	$(CC) -nostdlib -static -no-pie -Wl,-Ttext-segment=0x100000000 -Wl,--build-id=none -o $@ $<
	@readelf -h $@ | grep -q 'Type:.*EXEC'
$(HELLO_ELF): userspace/hello_elf.S
	@mkdir -p $(BUILD_DIR)
	$(CC) -nostdlib -static -no-pie -Wl,-Ttext-segment=0x100000000 -Wl,--build-id=none -o $@ $<
	@readelf -h $@ | grep -q 'Type:.*EXEC'
$(KERNEL): $(OBJECTS) kernel/linker/x86_64.ld
	$(LD) -nostdlib -static -z max-page-size=0x1000 -z noexecstack -T kernel/linker/x86_64.ld --build-id=none -o $@ $(OBJECTS)
	@file $@
LWEXT4_CPPFLAGS := -Ikernel/src/fs/lwext4/include -Ikernel/src/fs/lwext4/compat
LWEXT4_CFLAGS := $(filter-out -Wpedantic,$(CFLAGS)) -Wno-unused-parameter -Wno-sign-compare -Wno-type-limits

$(BUILD_DIR)/obj/kernel/src/fs/lwext4/%.o: kernel/src/fs/lwext4/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(LWEXT4_CPPFLAGS) $(LWEXT4_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/obj/kernel/src/fs/ext2.o: kernel/src/fs/ext2.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(LWEXT4_CPPFLAGS) $(CFLAGS) -Wno-unused-parameter -MMD -MP -c $< -o $@

$(BUILD_DIR)/obj/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
$(BUILD_DIR)/obj/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@
$(BUILD_DIR)/obj/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) -m64 -ffreestanding -fno-pic -fno-pie -c $< -o $@
$(BUILD_DIR)/i686/boot.o: kernel/src/arch/i686/boot.S
	@mkdir -p $(dir $@)
	$(CC) -m32 -ffreestanding -fno-pic -fno-pie -c $< -o $@
$(BUILD_DIR)/i686/cpu.o: kernel/src/arch/i686/cpu.c
	@mkdir -p $(dir $@)
	$(CC) $(I686_CFLAGS) $(CPPFLAGS) -c $< -o $@
$(BUILD_DIR)/i686/kernel.o: kernel/src/arch/i686/kernel.c
	@mkdir -p $(dir $@)
	$(CC) $(I686_CFLAGS) $(CPPFLAGS) -c $< -o $@
$(I686_KERNEL): $(BUILD_DIR)/i686/boot.o $(BUILD_DIR)/i686/cpu.o $(BUILD_DIR)/i686/kernel.o kernel/linker/i686.ld
	$(LD) -m elf_i386 -nostdlib -static -z max-page-size=0x1000 -z noexecstack -T kernel/linker/i686.ld --build-id=none -o $@ $(BUILD_DIR)/i686/boot.o $(BUILD_DIR)/i686/cpu.o $(BUILD_DIR)/i686/kernel.o
	@file $@
$(BUILD_DIR)/aarch64/boot.o: kernel/src/arch/aarch64/boot.S
	@mkdir -p $(dir $@)
	$(AARCH64_CC) $(AARCH64_CFLAGS) $(CPPFLAGS) -c $< -o $@
$(BUILD_DIR)/aarch64/cpu.o: kernel/src/arch/aarch64/cpu.c
	@mkdir -p $(dir $@)
	$(AARCH64_CC) $(AARCH64_CFLAGS) $(CPPFLAGS) -c $< -o $@
$(BUILD_DIR)/aarch64/kernel.o: kernel/src/arch/aarch64/kernel.c
	@mkdir -p $(dir $@)
	$(AARCH64_CC) $(AARCH64_CFLAGS) $(CPPFLAGS) -c $< -o $@
$(AARCH64_KERNEL): $(BUILD_DIR)/aarch64/boot.o $(BUILD_DIR)/aarch64/cpu.o $(BUILD_DIR)/aarch64/kernel.o kernel/linker/aarch64.ld
	$(AARCH64_LD) -nostdlib -static -z max-page-size=0x1000 -z noexecstack -T kernel/linker/aarch64.ld --build-id=none -o $@ $(BUILD_DIR)/aarch64/boot.o $(BUILD_DIR)/aarch64/cpu.o $(BUILD_DIR)/aarch64/kernel.o
	@file $@
$(AARCH64_IMAGE): $(AARCH64_KERNEL)
	$(AARCH64_OBJCOPY) -O binary $< $@
	@file $@
iso: $(ISO)
$(ISO): $(KERNEL) $(INITRAMFS) $(BUSYBOX) $(COREUTILS) $(INIT_ELF) $(HELLO_ELF) $(MODULES) grub/grub.cfg scripts/make-iso.sh
	bash scripts/make-iso.sh "$(KERNEL)" "$@" "$(BUSYBOX)" "$(INIT_ELF)" "$(HELLO_ELF)"
iso-i686: $(I686_ISO)
$(I686_ISO): $(I686_KERNEL) grub/grub-i686.cfg scripts/make-i686-iso.sh
	bash scripts/make-i686-iso.sh "$(I686_KERNEL)" "$@"
disk-image: $(DISK_IMAGE)
$(DISK_IMAGE): $(BUSYBOX) $(COREUTILS) $(INIT_ELF) $(HELLO_ELF) $(MODULES)
	@command -v mke2fs >/dev/null || { echo 'mke2fs is required (install e2fsprogs).' >&2; exit 1; }
	@mkdir -p $(BUILD_DIR)
	rm -f $@
	truncate -s 64M $@
	mke2fs -q -F -t ext2 -b 4096 -I 256 -O filetype,sparse_super,large_file $@
	printf "openDNX ext2 VFS test\n" > $(BUILD_DIR)/ext2-fixture.txt
	debugfs -w -R "write $(BUILD_DIR)/ext2-fixture.txt /readme.txt" $@ >/dev/null 2>&1
	debugfs -w -R "mkdir /bin" $@ >/dev/null 2>&1
	debugfs -w -R "mkdir /sbin" $@ >/dev/null 2>&1
	debugfs -w -R "mkdir /lib" $@ >/dev/null 2>&1
	debugfs -w -R "mkdir /lib/modules" $@ >/dev/null 2>&1
	debugfs -w -R "write $(BUSYBOX) /bin/busybox" $@ >/dev/null 2>&1
	debugfs -w -R "write $(COREUTILS) /bin/coreutils" $@ >/dev/null 2>&1
	@for cu in ls cat cp mv rm mkdir rmdir pwd echo uname touch stat chmod head tail wc env true false id whoami sleep test; do debugfs -w -R "symlink /bin/$$cu coreutils" $@ >/dev/null 2>&1 || true; done
	debugfs -w -R "symlink /bin/hush busybox" $@ >/dev/null 2>&1
	debugfs -w -R "symlink /bin/sh busybox" $@ >/dev/null 2>&1
	debugfs -w -R "write $(INIT_ELF) /sbin/init" $@ >/dev/null 2>&1
	debugfs -w -R "write $(HELLO_ELF) /bin/hello_elf" $@ >/dev/null 2>&1
	@for ko in $(MODULES); do debugfs -w -R "write $$ko /lib/modules/$$(basename $$ko)" $@ >/dev/null 2>&1; done
run: $(ISO) $(DISK_IMAGE)
	qemu-system-x86_64 -M pc -m 256M -cdrom $(ISO) -drive file=$(DISK_IMAGE),format=raw,if=ide,index=0 -boot d -display gtk -serial stdio -no-reboot -no-shutdown

modules: $(MODULES)
MOD_CFLAGS := $(CPPFLAGS) -Ikernel/include/compat $(filter-out -Wpedantic,$(CFLAGS)) -Wno-unused-parameter
define BUILD_MOD
$(MOD_DIR)/$(1).ko: modules/$(1)/$(1).c
	@mkdir -p $$(dir $$@)
	$$(CC) $$(MOD_CFLAGS) -c $$< -o $$@
	@file $$@
endef
$(foreach m,$(MOD_NAMES),$(eval $(call BUILD_MOD,$(m))))

clean:
	rm -rf $(BUILD_DIR)
-include $(DEPS)
