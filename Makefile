QEMU = qemu-system-riscv64

SHELL := /bin/bash

CC = clang
OBJCOPY = /usr/bin/llvm-objcopy
CFLAGS = -std=c11 -O2 -g3 -Wall -Wextra -Werror -Ilibc --target=riscv64-unknown-elf -march=rv64gc -fuse-ld=lld -fno-stack-protector -mcmodel=medany -ffreestanding -nostdlib

KERNEL_SRCS = \
  kernel/main.c \
  kernel/memory.c \
  kernel/vm.c \
  kernel/proc.c \
  kernel/trap.c \
  kernel/syscall.c \
  kernel/sbi.c \
  kernel/spinlock.c \
  kernel/timer.c \
  libc/common.c
# every kernel header so editing any of them triggers a rebuild
KERNEL_HDRS = $(wildcard kernel/*.h) libc/common.h
KERNEL_ARCH = -march=rv64imac -mabi=lp64

KERNEL ?= kernel.elf

USER_BINS = shell.bin.o cat.bin.o init.bin.o
USER_ELFS = cat.elf.o shell.elf.o

# QEMUOPTS = -machine virt -bios default -nographic -serial mon:stdio --no-reboot \
# 	-drive id=drive0,file=disk.tar,format=raw,if=none \
# 	-device virtio-blk-device,drive=drive0,bus=virtio-mmio-bus.0
QEMUOPTS = -machine virt -bios default -nographic -serial mon:stdio --no-reboot \

# Selftest settings
TEST_TIMEOUT ?= 10
SELFTEST_PASS = SELFTEST: ALL PASSED

.PHONY: all fs qemu qemu-gdb test clean

all: shell.elf cat.elf init.elf kernel.elf

# Build the shell
shell.elf: user/shell.c user/user.c libc/common.c
	$(CC) $(CFLAGS) -Wl,-Tuser/user.ld -Wl,-Map=shell.map -o shell.elf user/shell.c user/user.c libc/common.c
	$(OBJCOPY) --set-section-flags .bss=alloc,contents -O binary shell.elf shell.bin
	$(OBJCOPY) -I binary -O elf64-littleriscv shell.bin shell.bin.o

shell.bin.o: shell.elf ;


# Build init, first user process
init.elf: user/init.c user/user.c libc/common.c
	$(CC) $(CFLAGS) -Wl,-Tuser/user.ld -Wl,-Map=init.map -o init.elf user/init.c user/user.c libc/common.c
	$(OBJCOPY) --set-section-flags .bss=alloc,contents -O binary init.elf init.bin
	$(OBJCOPY) -I binary -O elf64-littleriscv init.bin init.bin.o

init.bin.o: init.elf ;


# Build the cat program
# TODO: make a rule to build all user program in user/ automatically
cat.elf: user/cat.c user/user.c libc/common.c
	$(CC) $(CFLAGS) -Wl,-Tuser/user.ld -Wl,-Map=cat.map -o cat.elf user/cat.c user/user.c libc/common.c
	$(OBJCOPY) --set-section-flags .bss=alloc,contents -O binary cat.elf cat.bin
	$(OBJCOPY) -I binary -O elf64-littleriscv cat.bin cat.bin.o

cat.bin.o: cat.elf ;

# Build the kernel
kernel.elf: $(KERNEL_SRCS) $(KERNEL_HDRS) $(USER_BINS) $(USER_ELFS)
	$(CC) $(CFLAGS) $(KERNEL_ARCH) -Wl,-Tkernel/kernel.ld -Wl,-Map=kernel.map -o $@ $(KERNEL_SRCS) $(USER_BINS) $(USER_ELFS)


# Build the test kernel
kernel-test.elf: $(KERNEL_SRCS) $(KERNEL_HDRS) kernel/selftest.c kernel/selftest.h $(USER_BINS) $(USER_ELFS)
	$(CC) $(CFLAGS) $(KERNEL_ARCH) -DSELFTEST -DSELFTEST_PASS_MSG='"$(SELFTEST_PASS)"' $(if $(ONLY),-DSELFTEST_ONLY='"$(ONLY)"') \
		-Wl,-Tkernel/kernel.ld -Wl,-Map=kernel-test.map -o $@ $(KERNEL_SRCS) kernel/selftest.c $(USER_BINS) $(USER_ELFS)

%.elf.o: %.elf
	$(OBJCOPY) -I binary -O elf64-littleriscv $< $@

# Run the test kernel
test: kernel-test.elf
	@set -o pipefail; \
	timeout -k 2 $(TEST_TIMEOUT) $(QEMU) $(QEMUOPTS) -kernel kernel-test.elf \
		-d unimp,guest_errors -D qemu-test.log </dev/null 2>&1 | tee test.log; \
	status=$$?; \
	if [ $$status -eq 124 ]; then \
		echo "make test: FAIL (timed out after $(TEST_TIMEOUT)s, see test.log)"; exit 1; \
	elif [ $$status -ne 0 ]; then \
		echo "make test: FAIL (qemu exit status $$status, see test.log)"; exit 1; \
	elif ! grep -qF '$(SELFTEST_PASS)' test.log; then \
		echo "make test: FAIL (qemu exited 0 but '$(SELFTEST_PASS)' not printed)"; exit 1; \
	fi; \
	echo "make test: PASS"

# Run QEMU
# qemu: shell.elf $(KERNEL) fs
# 	$(QEMU) $(QEMUOPTS) -d unimp,guest_errors,int,cpu_reset -D qemu.log -kernel $(KERNEL)

qemu: $(KERNEL)
	$(QEMU) $(QEMUOPTS) -d unimp,guest_errors,int,cpu_reset -D qemu.log -kernel $(KERNEL)

# try to generate a unique GDB port
GDBPORT = $(shell expr `id -u` % 5000 + 25000)
# QEMU's gdb stub command line changed in 0.11
QEMUGDB = $(shell if $(QEMU) -help | grep -q '^-gdb'; \
	then echo "-gdb tcp::$(GDBPORT)"; \
	else echo "-s -p $(GDBPORT)"; fi)

.PHONY: .gdbinit
.gdbinit: .gdbinit.tmpl-riscv
	sed -e "s/:1234/:$(GDBPORT)/" -e "s/^symbol-file kernel\.elf$$/symbol-file $(KERNEL)/" < $< > $@

qemu-gdb: shell.elf cat.elf $(KERNEL) fs .gdbinit
	$(QEMU) $(QEMUOPTS) -d unimp,guest_errors,int,cpu_reset -D qemu.log -kernel $(KERNEL) \
		-S $(QEMUGDB)

print-gdbport:
	@echo $(GDBPORT)

clean:
	rm -f *.elf *.map shell.bin shell.bin.o cat.bin cat.bin.o init.bin init.bin.o disk.tar qemu.log qemu-test.log test.log cat.elf.o shell.elf.o

# Create TAR file for file system
fs:
	cd disk && tar cf ../disk.tar --format=ustar *.txt
