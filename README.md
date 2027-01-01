# Nomos

Clean-room `MIT-0` capability microkernel, `NIR` bytecode install-time AOT runtime, zero-parse
16 KB `DRON v2` arena IPC & content-addressed Datalog object store, immediate-mode semantic UI
compositor with Day-1 AI agent observability, and paren-optional Lisp-1 shell (`nsh`).

See [Proposal 0004](../workspace/planning/proposals/0004-nomos.md) and
[Design 0004](../workspace/planning/designs/0004-nomos.md) in `exokomodo/workspace` for the full
system specification and `M0`–`M6` milestone roadmap.

## Implemented Architecture (`M0` – `M2`)

- **`M0` — `DRON v2` ("Arena-DRON") — `include/nomos/ndron.h`:**
  - Zero-allocation, freestanding-clean C23 structured binary arena codec aligned on **16 KB**
    page quanta (`NDRON_ARENA_QUANTUM = 16384`).
  - 64-byte `"NDRN"` header, O(1) interned symbol table, 16-byte fixed-stride value slots, and
    signed 32-bit slot-relative offsets—allowing raw `memcpy` or zero-copy MMU page-flipping at
    arbitrary virtual addresses with **zero parsing and zero pointer relocation**.
  - Lossless bidirectional bridge with S-expression `.dron` text (`nil`, `#t`/`#f`, `i64`, `f64`,
    `String`, `#x"bytes"`, `Symbol`, `:keyword`, `@ref`, `@cap/N`, `List`, `Map`, `^Tagged`).
- **`M0` — `NIR` Bytecode Verifier & `aarch64` `W^X` AOT Engine — `include/nomos/nir.h`, `include/nomos/aot_arm64.h`:**
  - `LP64` typed SSA bytecode allowing zero-GC manual memory management inside each process's MMU
    sandbox while statically rejecting capability handle forgery (`NIR_TY_CAP`) and unauthorized
    hardware `MMIO` operations (`NIR_MOD_DRIVER`).
  - Pure-C23 `NIR -> aarch64` native machine-code AOT compiler with strict `W^X` (`RW-` -> icache
    flush -> `R-X`) `CodeArena` minting and 2-instruction `NIR_OP_DRON_REL_PTR` zero-parse
    traversal.
- **`M1` — ARMv8 EL1 MMU, `VBAR_EL1` Vectors, Thread Scheduler & Four-Mode Arena IPC — `include/nomos/ipc.h`, `kernel/arch_arm64.h`, `kernel/kmain.c`:**
  - 39-bit Stage-1 EL1 MMU page tables (Normal Write-Back RAM + `Device-nGnRnE` MMIO + 4 KB L3
    fine page protection enforcing hardware `W^X` and unmapped Arena translation faults).
  - `VBAR_EL1` exception vector table dispatching `svc #0` syscalls, ARM Generic Timer ticks, and
    AAPCS64 kernel thread context switching across isolated 16 KB stacks.
  - Generation-counted `CSpace` capabilities, `nomos_sys_spawn` (zero `fork()`), and four
    deadlock-free memory sharing primitives (`move`, `seal`, triple-buffered `PublishSlot`, and
    POD-enforced `PodRing`).
- **`M2` — In-OS `compilerd` & Portable `.nir` Bytecode VirtIO Drivers — `include/nomos/virtio_nir.h`:**
  - Bare-metal `compilerd` verifies `.nir` (`NIR_MOD_DRIVER`) bytecode packages (`virtio_probe.nir`
    and `virtio_notify.nir`) and mints hardware-MMU-enforced `R-X` `CodeArena`s at boot.
  - Scans QEMU's `virtio-mmio` bus (`0x0a000000..0x0a003e00`), enumerates `virtio-gpu` and
    `virtio-blk`, and performs a live `virtio-blk` virtqueue DMA Sector-0 read of a zero-parse
    `DRON v2` `^DiskSuperblock` directly into a 16 KB Arena.

## Quickstart

```sh
# Format check + ASan/UBSan & Release unit tests
make check
make test
make test CONFIG=release

# Run the host zero-parse PublishSlot + AI Agent UI inspection demo
bazel run //examples:demo

# Cross-compile and boot the bare-metal aarch64 microkernel + VirtIO devices in QEMU
make qemu-test

# Boot via EDK2 UEFI firmware (BOOTAA64.EFI) + VirtIO devices
make qemu-uefi-test
```

## License

All code in this repository is dedicated to the public domain under
[MIT No Attribution (`MIT-0`)](./LICENSE) (`Copyright 2026 ExoKomodo`). Documentation and
specifications are dedicated to the public domain under `CC0-1.0`.
