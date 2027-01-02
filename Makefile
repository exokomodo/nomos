SHELL := /bin/bash
.SHELLFLAGS = -e -c
.DEFAULT_GOAL := help
.ONESHELL:
.SILENT:
MAKEFLAGS += --no-print-directory

ifneq (,$(wildcard ./.env))
    include .env
    export
endif

UNAME_S := $(shell uname -s)

# asan (debug + ASan/UBSan, the default) or release. See .bazelrc.
CONFIG ?= asan

# Cross-capable LLVM clang for freestanding aarch64-none-elf kernel compilation.
LLVM_CLANG ?= $(shell if [ -x /opt/homebrew/opt/llvm/bin/clang ]; then echo /opt/homebrew/opt/llvm/bin/clang; else echo clang; fi)
QEMU_AARCH64 ?= qemu-system-aarch64
EDK2_CODE_FD ?= /opt/homebrew/share/qemu/edk2-aarch64-code.fd

.PHONY: setup
setup: setup/hooks setup/tools ## Install all dependencies and development tools

.PHONY: setup/hooks
setup/hooks: ## Install git hooks
	ln -sf "$(PWD)/git/hooks/pre-commit" .git/hooks/pre-commit
	echo "✅ Git hooks installed"

.PHONY: setup/tools
setup/tools: ## Install development tools
ifeq ($(UNAME_S),Linux)
	sudo apt-get update
	sudo apt-get install -y \
		build-essential \
		clang \
		clang-format \
		gdb \
		python3 \
		qemu-system-arm
	sudo curl -fsSL -o /usr/local/bin/bazel \
		"https://github.com/bazelbuild/bazelisk/releases/latest/download/bazelisk-linux-$$(dpkg --print-architecture)"
	sudo chmod +x /usr/local/bin/bazel
else ifeq ($(UNAME_S),Darwin)
	xcode-select -p >/dev/null 2>&1 || xcode-select --install
	brew install \
		bazelisk \
		clang-format \
		llvm \
		qemu
else
	echo "Unsupported OS: $(UNAME_S)"
	exit 1
endif

.PHONY: build
build: ## Build all host libraries, examples, and tests via Bazel
	bazel build --config=$(CONFIG) //...

KERNEL_SRCS := \
	kernel/kmain.c \
	kernel/kstring.c \
	kernel/uart_pl011.c \
	kernel/mmu_arm64.c \
	kernel/kthread.c \
	kernel/trap_gic_arm64.c \
	kernel/blk_persist.c \
	kernel/term_repl.c \
	kernel/desktop_session.c \
	$(sort $(wildcard src/nomos/*.c))

KERNEL_CFLAGS := \
	-target aarch64-none-elf \
	-std=c2x \
	-O2 \
	-DNOMOS_FREESTANDING=1 \
	-ffreestanding \
	-fno-builtin \
	-fno-stack-protector \
	-fno-common \
	-fno-jump-tables \
	-fno-vectorize \
	-fno-slp-vectorize \
	-mstrict-align \
	-fPIE \
	-fvisibility=hidden \
	-include kernel/kvis.h \
	-Wall \
	-Wextra \
	-Wpedantic \
	-Werror \
	-Iinclude \
	-Ikernel

KERNEL_OBJS := $(foreach s,$(KERNEL_SRCS),build/obj/$(notdir $(s:.c=.o)))

.PHONY: kernel
kernel: ## Cross-compile freestanding aarch64 semantic modules and link Image + BOOTAA64.EFI
	rm -rf build/obj
	mkdir -p build/obj build/esp/EFI/BOOT
	for src in $(KERNEL_SRCS); do \
		"$(LLVM_CLANG)" $(KERNEL_CFLAGS) -c "$$src" -o "build/obj/$$(basename "$${src%.c}").o" || exit 1; \
	done
	python3 kernel/pack_image.py build/nomos-arm64.img build/BOOTAA64.EFI build/disk.img $(KERNEL_OBJS)
	cp build/BOOTAA64.EFI build/esp/EFI/BOOT/BOOTAA64.EFI

ifeq ($(UNAME_S),Darwin)
QEMU_DISPLAY_ARGS ?= -accel hvf -cpu host -display cocoa,zoom-to-fit=on,show-cursor=off
else
QEMU_DISPLAY_ARGS ?= -cpu cortex-a72 -display gtk,zoom-to-fit=on,show-cursor=off
endif

.PHONY: run
run: kernel ## Boot live interactive 2560x1600 Retina Nomos Graphical Desktop window in QEMU
	[ -f build/user-disk.img ] || cp build/disk.img build/user-disk.img
	$(QEMU_AARCH64) -M virt $(QEMU_DISPLAY_ARGS) -m 256M -serial stdio -no-reboot \
		-drive file=build/user-disk.img,if=none,format=raw,readonly=off,id=hd0 \
		-device virtio-blk-device,drive=hd0 \
		-device virtio-gpu-device,xres=2560,yres=1600 \
		-device virtio-keyboard-device \
		-device virtio-tablet-device \
		-kernel build/nomos-arm64.img

.PHONY: qemu-test
qemu-test: kernel ## Boot freestanding aarch64 microkernel twice to verify M0-M11 & cross-reboot persistence
	cp build/disk.img build/qemu-test-disk.img
	$(QEMU_AARCH64) -M virt -cpu cortex-a72 -m 256M -display none -serial stdio -monitor none -no-reboot \
		-drive file=build/qemu-test-disk.img,if=none,format=raw,readonly=off,id=hd0 \
		-device virtio-blk-device,drive=hd0 \
		-device virtio-gpu-device \
		-kernel build/nomos-arm64.img </dev/null >build/qemu-boot1.log 2>&1
	cat build/qemu-boot1.log
	grep -aFq "[NOMOS] virtio-blk DMA OK" build/qemu-boot1.log
	grep -aFq "[NOMOS] M11 virtio-blk Checkpoint OK" build/qemu-boot1.log
	grep -aFq "[NOMOS] SELF-TEST PASS" build/qemu-boot1.log
	$(QEMU_AARCH64) -M virt -cpu cortex-a72 -m 256M -display none -serial stdio -monitor none -no-reboot \
		-drive file=build/qemu-test-disk.img,if=none,format=raw,readonly=off,id=hd0 \
		-device virtio-blk-device,drive=hd0 \
		-device virtio-gpu-device \
		-kernel build/nomos-arm64.img </dev/null >build/qemu-boot2.log 2>&1
	cat build/qemu-boot2.log
	grep -aFq "[NOMOS] M11 Cross-Reboot Recovery OK" build/qemu-boot2.log
	grep -aFq "[NOMOS] SELF-TEST PASS" build/qemu-boot2.log
	echo "✅ QEMU ARM64 bare-metal M0-M11 + 2-Boot BLAKE3 Persistent Store recovery passed"

.PHONY: qemu-uefi-test
qemu-uefi-test: kernel ## Boot UEFI BOOTAA64.EFI under EDK2 firmware in QEMU
	if [ ! -f "$(EDK2_CODE_FD)" ]; then \
		echo "EDK2 firmware not found at $(EDK2_CODE_FD); skipping UEFI test"; \
		exit 0; \
	fi
	cp build/disk.img build/qemu-uefi-disk.img
	$(QEMU_AARCH64) -M virt -cpu cortex-a72 -m 256M -display none -serial stdio -monitor none -no-reboot \
		-drive if=pflash,format=raw,readonly=on,file="$(EDK2_CODE_FD)" \
		-drive file=fat:rw:build/esp,format=raw,if=virtio \
		-drive file=build/qemu-uefi-disk.img,if=none,format=raw,readonly=off,id=hd0 \
		-device virtio-blk-device,drive=hd0 \
		-device virtio-gpu-device </dev/null >build/qemu-uefi.log 2>&1
	tail -n 16 build/qemu-uefi.log
	grep -aFq "[NOMOS] virtio-blk DMA OK" build/qemu-uefi.log
	grep -aFq "[NOMOS] SELF-TEST PASS" build/qemu-uefi.log
	echo "✅ QEMU ARM64 EDK2 UEFI BOOTAA64.EFI + NIR VirtIO boot & self-test passed"

.PHONY: check
check: ## Check C23 formatting (dry-run)
	$(MAKE) format/common CLANG_FORMAT_OPTIONS="--dry-run --Werror"

.PHONY: clean
clean: ## Remove build artifacts
	rm -rf build
	bazel clean

.PHONY: format
format: ## Format all C23 source and header files
	$(MAKE) format/common CLANG_FORMAT_OPTIONS="-i"

.PHONY: format/common
format/common:
	find . \( -path "./bazel-*" -o -path "./build" -o -path "./.git" \) -prune -o \
		-type f \( -name "*.h" -o -name "*.c" \) \
		-print0 | xargs -0 clang-format $(CLANG_FORMAT_OPTIONS)

.PHONY: test
test: ## Build and run all Bazel C23 unit tests
	bazel test --config=$(CONFIG) //...

env-%: ## Verify a required environment variable is set
	if [ -z "$($*)" ]; then \
		echo "Error: Environment variable '$*' is not set."; \
		exit 1; \
	fi

.PHONY: help
help: ## Display this help
	@awk 'BEGIN {FS = ":.*##"; printf "\nUsage:\n  make \033[36m<target>\033[0m\n\n"} /^[a-zA-Z0-9_\/-]+:.*?##/ { printf "  \033[36m%-20s\033[0m %s\n", $$1, $$2 } /^##@/ { printf "\n\033[1m%s\033[0m\n", substr($$0, 5) } ' $(MAKEFILE_LIST)
