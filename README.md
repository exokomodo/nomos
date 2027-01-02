# Nomos

Clean-room `MIT-0` capability microkernel, `NIR` bytecode install-time AOT runtime (`aarch64` &
`x86_64`), zero-parse 16 KB `DRON v2` arena IPC & `BLAKE3` content-addressed Datalog object store,
immediate-mode semantic UI compositor with `virtio-gpu` 2D scanout & Day-1 AI agent observability,
paren-optional Lisp-1 shell (`nsh`), and capability-scoped networking (`netd`).

See [Proposal 0004](../workspace/planning/proposals/0004-nomos.md) and
[Design 0004](../workspace/planning/designs/0004-nomos.md) in `exokomodo/workspace` for the full
6-layer system specification.

## Implemented Architecture (`M0` – `M13`)

- **`M0` — `DRON v2` ("Arena-DRON") & `NIR` Bytecode Verifier — `include/nomos/ndron.h`, `include/nomos/nir.h`:**
  - Zero-allocation, freestanding-clean C23 16 KB binary arena codec with O(1) interned symbols,
    16-byte fixed-stride value slots, signed 32-bit slot-relative offsets, and lossless `.dron`
    S-expression text round-trip.
  - `LP64` typed SSA bytecode (`NIR`) allowing zero-GC manual memory management inside each
    process's MMU sandbox while statically rejecting capability forgery (`NIR_TY_CAP`) and
    unprivileged `MMIO` (`NIR_MOD_DRIVER`).
- **`M1` — ARMv8 EL1 MMU, `VBAR_EL1` Vectors, Thread Scheduler & Four-Mode Arena IPC — `include/nomos/ipc.h`, `kernel/mmu_arm64.h`, `kernel/trap_gic_arm64.h`, `kernel/kthread.h`:**
  - 39-bit Stage-1 EL1 MMU page tables enforcing hardware `W^X` and unmapped Arena translation
    faults, `svc #0` syscall traps, ARM Generic Timer, and AAPCS64 thread context switching.
  - Generation-counted `CSpace` capabilities, `nomos_sys_spawn` (zero `fork()`), and four
    deadlock-free sharing modes (`move`, `seal`, triple-buffered `PublishSlot`, and POD-enforced
    `PodRing`), booting as both an ARM64 `Image` and UEFI PE32+ `BOOTAA64.EFI`.
- **`M2` — In-OS `compilerd` & Portable `.nir` Bytecode VirtIO Drivers — `include/nomos/aot_arm64.h`, `include/nomos/virtio_nir.h`:**
  - Bare-metal `compilerd` mints hardware `R-X` `CodeArena`s for `virtio_probe.nir` and
    `virtio_notify.nir`, scans QEMU's `virtio-mmio` bus, reads Sector-0 `DRON v2` superblocks via
    `virtio-blk` DMA, and transfers 2D scanout framebuffers to `virtio-gpu`.
- **`M3` — `stored` `BLAKE3` Content-Addressed Object DB, Datalog & `^Package` Sysroots — `include/nomos/blake3.h`, `include/nomos/stored.h`:**
  - Official-vector-verified `BLAKE3-256` content addressing over sealed `DRON v2` arenas,
    transactional `Root` CAS handles, capability-scoped stratified Datalog queries (including
    negation-as-failure), and Nix-style declarative `^Package` dependency verification & spawning.
- **`M4` — `nsh` Paren-Optional Lisp-1 Shell — `include/nomos/nsh.h`:**
  - Single-namespace Lisp-1 interpreter supporting bare top-level calls (`foo 1 2 (bar 3)`),
    deterministic 0-arg callable dispatch (`ps` vs. variable values), `(quote)` / `(values)`,
    keyword map accessors (`(:pid p)`), and typed `|` `DRON` pipelines.
- **`M5` — Semantic OS `compositor`, `SPIR-V` `^Canvas` & Day-1 AI Agent Bus — `include/nomos/ui.h`:**
  - Immediate-mode UI builder (`button`, `slider`, handle-referenced `text-editor`, SPIR-V 1.x
    verified `canvas`) publishing `^UiFrame` arenas to `compositor`, RGBA8888 theme rasterization
    (`midnight`, `paper`, `high-contrast`), `virtio-gpu` 2D scanout presentation, and
    capability-gated `UiInspect` / `UiAct` semantic agent control.
- **`M6` — Capability-Scoped Networking (`netd`) & `NIR -> x86_64` AOT Backend — `include/nomos/net_cap.h`, `include/nomos/aot_x86_64.h`:**
  - Zero-ambient-authority `nomos_net_cap_t` narrowing IPv4 CIDR prefixes, port windows, protocol
    masks (`TCP` / `TLS13` / `HTTPS`), and DNS domain suffixes.
  - Pure-C23 System V AMD64 `NIR -> x86_64` `W^X` AOT backend executing identical `.nir` app and
    VirtIO driver packages natively on both `aarch64` and `x86_64` CPUs.
- **`M7` — Interactive `2560x1600` Retina (2x HiDPI) 60 Hz Graphical Desktop Session — `include/nomos/ui.h`, `include/nomos/virtio_nir.h`, `kernel/desktop_session.c`:**
  - Embedded `8x16` ASCII glyph rasterizer with automatic 2x Retina HiDPI (`16x32`) scaling, desktop
    menu bar, software arrow cursor, multi-window chrome, and pointer hit-testing routing mouse
    clicks & slider drags into `^UiIntent` arenas.
  - Non-blocking `virtio-input` (`VIRTIO_DEV_INPUT = 18`) `eventq` keyboard + absolute tablet +
    relative mouse driver, unified US-QWERTY `evdev` HID translator, PL011 UART serial console,
    and stateful 60 FPS `virtio-gpu` scanout presenter (`make run`).
- **`M8` — Hardware `EL0` Userspace Isolation & Preemptive GICv2 Timer IRQs — `kernel/mmu_arm64.c`, `kernel/trap_gic_arm64.c`:**
  - Per-process `ASID`-tagged `TTBR0_EL1` user page tables (`AP_RO_EL0 | PXN` `CodeArena`,
    `AP_RW_EL0 | XN` `SP_EL0` stack, `AP_RO_EL0 | XN` sealed `DRON v2` arenas, unmapped peer arenas,
    and `AP_RW_EL1` kernel protection).
  - Genuine `eret` drop to `EL0` (`CurrentEL == 0`), `EL0 -> EL1` `svc #0` syscall bridge, non-fatal
    `EL0` synchronous fault containment, and ARM GICv2/GICv3 + Generic Virtual Timer (`INTID 27`)
    preemptive thread scheduling across `VBAR_EL1 + 0x280` & `+ 0x480`.
- **`M9` — Freestanding C23 & R7RS Scheme -> `.nir` Compilers & `EL0` Package Execution — `include/nomos/lang_nir.h`, `src/nomos/c2nir_*.c`, `src/nomos/scm2nir.c`:**
  - Zero-allocation freestanding `nomos_c2nir_compile` (C23 subset with zero-GC manual pointer
    indexing, `for`/`while` loops, `dron_rel_ptr`, and `__driver` MMIO intrinsics) and
    `nomos_scm2nir_compile` (R7RS Scheme subset with zero-GC named-`let` tail-loop lowering,
    typed `:ptr`/`:cap` parameters, and DRON intrinsics) targeting statically verified `.nir`.
  - `DRON v2` `^Package` `.nir` bytecode bundles sealed into `stored` (`BLAKE3-256`) and live
    `compile-c`, `compile-scm`, and `run-el0` commands in `nsh` executing compiled packages inside
    `ASID=2` `EL0` hardware sandboxes with 16 KB manual-memory Arena guard-page fault containment.
- **`M10` — Anti-Aliased TrueType/Vector Typography, Draggable Z-Order Windows & `Bred` Live IDE — `include/nomos/vecfont.h`, `include/nomos/bred.h`, `src/nomos/ttf_sfnt.c`, `src/nomos/ui_render.c`:**
  - Zero-float (`16.16` fixed-point) freestanding `SFNT` TrueType (`.ttf`) quadratic Bézier
    analytical signed-area winding rasterizer (`nomos_ttf_from_dron`, `nomos_ttf_rasterize_glyph`)
    paired with an analytical subpixel-beveled Retina vector glyph atlas and Porter-Duff RGBA8888
    alpha blending.
  - Overlapping `z_order` desktop window stacking, occlusion-aware pointer hit-testing, click-to-focus,
    and 60 Hz titlebar window dragging in `compositor`.
  - Native freestanding `Bred` code editor publishing zero-parse `DRON v2` `^TextBuffer` arenas
    with 64-step delta Undo/Redo, smart C23/Scheme indentation, syntax highlighting, and one-click
    compilation & execution in hardware `EL0` (`ASID=2`).
- **`M11` — Writable `virtio-blk` Persistent `BLAKE3` Store & Cross-Reboot Recovery — `include/nomos/stored.h`, `include/nomos/virtio_nir.h`, `src/nomos/stored_persist.c`:**
  - Synchronous `VIRTIO_BLK_T_OUT` (`nomos_virtio_blk_write_sector`) DMA driver ringing hardware
    virtqueues through AOT-compiled `.nir` (`virtio_notify.nir`).
  - Crash-safe `NCKP` persistent block-device checkpointing (`nomos_store_save_block_device` /
    `nomos_store_load_block_device`) with atomic Sector-1 commit ordering and streaming
    `BLAKE3-256` verification over both the Root CAS table and sealed `DRON v2` object stream,
    preserving compiled `.nir` `^Package`s and `Bred` `^TextBuffer` documents across reboots.
- **`M12` — 4-Workspace Tiling/Floating Window Manager, Strict Clipping & Direct `nsh` Package Commands — `include/nomos/ui.h`, `include/nomos/nsh.h`, `src/nomos/ui_wm.c`, `kernel/term_repl.c`:**
  - Strict window-interior pixel & vector-glyph clipping (`nomos_clip_rect_t`) paired with dynamic
    60 Hz immediate-mode window reflow so terminal scrollback, prompts, and widgets never overflow.
  - 4-Workspace Desktop Manager (`1:Split`, `2:Shell`, `3:Bred`, `4:Studio` via top-bar pills,
    `F1..F4` / `Ctrl+1..4`, or `ws 1..4`) supporting both `WM: Tiled` (with draggable vertical &
    horizontal splitters) and `WM: Float` (with bottom-right corner resize grips).
  - Automatic Lisp-1 global binding of compiled & recovered `.nir` `^Package`s (`NSH_VAL_PKG_PROC`)
    so functions compiled in `Bred` or `nsh` run directly by name (e.g. `bred_live 12`, `sq 15`,
    `100 | tri-scm`).
- **`M13` — Verified `NIR` Capability Syscall Intrinsics (`nir.sys.*`) & Cross-`ASID` `EL0 <-> EL0` Zero-Copy IPC — `include/nomos/nir.h`, `src/nomos/aot_arm64.c`, `kernel/trap_gic_arm64.c`:**
  - Verified `NIR` capability syscall opcodes (`NIR_OP_SYS_ARENA_CREATE`, `NIR_OP_SYS_ARENA_MAP`,
    `NIR_OP_SYS_ARENA_SEAL`, `NIR_OP_SYS_CHAN_SEND`, `NIR_OP_SYS_CHAN_RECV`) exposed natively in
    both freestanding C23 (`sys_arena_create`, `sys_arena_map`, `sys_arena_seal`, `sys_chan_send`,
    `sys_chan_recv`) and R7RS Scheme (`sys-arena-create`, `sys-arena-map`, `sys-arena-seal`,
    `sys-chan-send`, `sys-chan-recv`) while statically rejecting integer-to-capability forgery.
  - Multi-L3 `ASID`-tagged `TTBR0_EL1` dynamic Arena page-table manager and `EL0 -> EL1` `svc #0`
    capability gate: `sys_chan_send(..., MODE_MOVE)` atomically transfers Arena ownership to a
    separate `EL0` `ASID` process's `CSpace` while unmapping all 4 L3 PTEs + flushing `tlbi aside1is`
    in the sender `ASID`, trapping any use-after-move in silicon (`EC = 0x24`).

## Quickstart

```sh
# Format check + 10 Bazel C23 test suites (ASan/UBSan & Release)
make check
make test
make test CONFIG=release

# Boot live interactive 2560x1600 Retina Nomos Graphical Desktop window (persistent build/user-disk.img)
make run

# Boot headless 2-boot M0-M11 bare-metal aarch64 OS + cross-reboot BLAKE3 persistence test in QEMU
make qemu-test

# Boot via EDK2 UEFI firmware (BOOTAA64.EFI)
make qemu-uefi-test
```

## License

All code in this repository is dedicated to the public domain under
[MIT No Attribution (`MIT-0`)](./LICENSE) (`Copyright 2026 ExoKomodo`). Documentation and
specifications are dedicated to the public domain under `CC0-1.0`.
