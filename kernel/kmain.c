/**
 * Nomos Bare-Metal aarch64 Full-Stack System Bring-Up, 2x Retina Desktop & EL0 Isolation (M0 - M8):
 *  - M0: 16 KB zero-parse DRON v2 arenas + NIR typed SSA verifier
 *  - M1: ARMv8 Stage-1 EL1 MMU (W^X & unmapped Arena traps), VBAR_EL1 `svc #0`, threads, 4-mode IPC
 *  - M2: In-OS `compilerd` + portable `.nir` VirtIO-MMIO (`virtio-blk` DMA & `virtio-gpu` 2D scanout)
 *  - M3: `stored` BLAKE3-256 content-addressed sealed Arena DB, Datalog query & `^Package` spawn
 *  - M4: `nsh` paren-optional Lisp-1 shell executing live `|` DRON process pipelines
 *  - M5: Immediate-mode `^UiFrame` + SPIR-V `^Canvas` + `compositor` rasterizer + AI Agent `UiInspect`/`UiAct`
 *  - M6: `netd` CIDR/domain/HTTPS capability narrowing & `NIR -> x86_64` cross-ISA verification
 *  - M7: Interactive 2560x1600 Retina (1280x800pt 2x HiDPI) 60 Hz Graphical Desktop + VirtIO-Input HID
 *  - M8: Hardware `EL0` Userspace Isolation (per-process ASID `TTBR0_EL1`, `EL0` fault containment,
 *        and GICv2 + Generic Virtual Timer `INTID 27` preemptive thread multitasking)
 */

#define NOMOS_FREESTANDING 1

#include <nomos/aot_arm64.h>
#include <nomos/aot_x86_64.h>
#include <nomos/blake3.h>
#include <nomos/bred.h>
#include <nomos/ipc.h>
#include <nomos/lang_nir.h>
#include <nomos/ndron.h>
#include <nomos/net_cap.h>
#include <nomos/nir.h>
#include <nomos/nsh.h>
#include <nomos/stored.h>
#include <nomos/ui.h>
#include <nomos/vecfont.h>
#include <nomos/virtio_nir.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Embed freestanding C23 core modules directly for linker-free bare-metal compilation */
#include "../src/nomos/aot_arm64.c"
#include "../src/nomos/aot_x86_64.c"
#include "../src/nomos/blake3.c"
#include "../src/nomos/bred.c"
#include "../src/nomos/ipc.c"
#include "../src/nomos/lang_nir.c"
#include "../src/nomos/ndron.c"
#include "../src/nomos/net_cap.c"
#include "../src/nomos/nir.c"
#include "../src/nomos/nsh.c"
#include "../src/nomos/stored.c"
#include "../src/nomos/ui.c"
#include "../src/nomos/vecfont.c"
#include "../src/nomos/virtio_nir.c"
#include "arch_arm64.h"

#define PL011_UART0_BASE 0x09000000UL
#define PL011_UARTDR 0x00U
#define PL011_UARTFR 0x18U
#define PL011_FR_RXFE (1U << 4)
#define PL011_FR_TXFF (1U << 5)

#define QEMU_VIRTIO_MMIO_BASE 0x0A000000UL
#define QEMU_VIRTIO_MMIO_STRIDE 0x200UL
#define QEMU_VIRTIO_MMIO_SLOTS 32U

#define PSCI_0_2_FN_SYSTEM_OFF 0x84000008UL

/* 2560x1600 native Retina pixels = spacious 1280x800pt window on macOS 2x Retina displays */
#define NOMOS_DESKTOP_W 2560U
#define NOMOS_DESKTOP_H 1600U
#define NOMOS_MAX_INPUT_DEVS 4U
#define NOMOS_TERM_HIST_MAX 64U
#define NOMOS_TERM_LINE_CAP 160U
#define NOMOS_TERM_MAX_VIS_ROWS 26U

/* 16 KB-aligned physical Arena slab pool (80 usable slabs + 1 pad slab for UEFI load base) */
static uint8_t g_phys_arena_pool[81U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

/* 26 x 16 KB fine-grained MMU pool (guarantees >= 12 contiguous 16 KB Arenas in one 2 MB L2 slice) */
static uint8_t g_fine_mmu_pool[26U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

/* 128 KB 16-byte-aligned kernel boot stack */
uint8_t g_kernel_boot_stack[131072] __attribute__((aligned(16)));

/* Subsystem state structures in .bss */
static nomos_kernel_t           g_kernel __attribute__((aligned(16)));
static nomos_store_t            g_store __attribute__((aligned(16)));
static nomos_nsh_t              g_nsh __attribute__((aligned(16)));
static nomos_compositor_t       g_compositor __attribute__((aligned(16)));
static nomos_ui_client_t        g_nsh_ui __attribute__((aligned(16)));
static nomos_ui_client_t        g_studio_ui __attribute__((aligned(16)));
static nomos_ui_client_t        g_bred_ui __attribute__((aligned(16)));
static nomos_bred_t             g_bred __attribute__((aligned(16)));
static nomos_netd_t             g_netd __attribute__((aligned(16)));
static nomos_virtio_gpu_dev_t   g_gpu_dev __attribute__((aligned(16)));
static nomos_virtio_input_dev_t g_input_devs[NOMOS_MAX_INPUT_DEVS] __attribute__((aligned(16)));
static nomos_hid_state_t        g_hid __attribute__((aligned(16)));
static nomos_el0_vas_t          g_el0_vas_app __attribute__((aligned(4096)));
static nomos_el0_vas_t          g_el0_vas_pkg __attribute__((aligned(4096)));
static uint32_t                 g_desktop_fb[NOMOS_DESKTOP_W * NOMOS_DESKTOP_H] __attribute__((aligned(4096)));

/* Interactive nsh terminal logical history ring & dynamic reflow buffer */
static char     g_term_hist[NOMOS_TERM_HIST_MAX][NOMOS_TERM_LINE_CAP];
static uint32_t g_term_head  = 0U;
static uint32_t g_term_count = 0U;
static char     g_term_vis_rows[NOMOS_TERM_MAX_VIS_ROWS][NOMOS_TERM_LINE_CAP];
static char     g_term_rev_rows[NOMOS_TERM_MAX_VIS_ROWS][NOMOS_TERM_LINE_CAP];
static char     g_cmd_buf[256];
static uint32_t g_cmd_len = 0U;
static char     g_eval_fmt_buf[2048];

extern __attribute__((visibility("hidden"))) uint8_t __bss_start[];
extern __attribute__((visibility("hidden"))) uint8_t __bss_end[];

static volatile uint64_t g_worker_thread_checksum = 0ULL;
static volatile uint32_t g_preempt_progress_a     = 0U;
static volatile uint32_t g_preempt_progress_b     = 0U;

/* Minimal valid SPIR-V 1.3 compute shader module attached to Studio's ^Canvas */
static const uint32_t SPIRV_STUDIO_SPECTRUM[] = {
    0x07230203U,
    0x00010300U,
    0U,
    8U,
    0U,
    (2U << 16U) | 17U,
    1U,
    (3U << 16U) | 14U,
    0U,
    1U,
    (4U << 16U) | 15U,
    5U,
    1U,
    0x6E69616DU,
};

/* Freestanding C23 compiler-required memory intrinsics */
void* memset(void* dst, int c, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = (uint8_t)c;
    }
    return dst;
}

void* memcpy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
    return dst;
}

void* memmove(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    if (d < s || d >= s + n) {
        for (size_t i = 0U; i < n; ++i) {
            d[i] = s[i];
        }
    } else {
        for (size_t i = n; i > 0U; --i) {
            d[i - 1U] = s[i - 1U];
        }
    }
    return dst;
}

int memcmp(const void* a, const void* b, size_t n) {
    const uint8_t* pa = (const uint8_t*)a;
    const uint8_t* pb = (const uint8_t*)b;
    for (size_t i = 0U; i < n; ++i) {
        if (pa[i] != pb[i]) {
            return (int)pa[i] - (int)pb[i];
        }
    }
    return 0;
}

inline static void mmio_write32(uintptr_t addr, uint32_t val) { *(volatile uint32_t*)addr = val; }

inline static uint32_t mmio_read32(uintptr_t addr) { return *(volatile uint32_t*)addr; }

static void uart_putc(char c) {
    if (c == '\n') {
        while ((mmio_read32(PL011_UART0_BASE + PL011_UARTFR) & PL011_FR_TXFF) != 0U) {
        }
        mmio_write32(PL011_UART0_BASE + PL011_UARTDR, (uint32_t)'\r');
    }
    while ((mmio_read32(PL011_UART0_BASE + PL011_UARTFR) & PL011_FR_TXFF) != 0U) {
    }
    mmio_write32(PL011_UART0_BASE + PL011_UARTDR, (uint32_t)(uint8_t)c);
}

static bool uart_try_getc(char* ch_out) {
    if ((mmio_read32(PL011_UART0_BASE + PL011_UARTFR) & PL011_FR_RXFE) != 0U) {
        return false;
    }
    uint32_t dr = mmio_read32(PL011_UART0_BASE + PL011_UARTDR) & 0xFFU;
    if (dr == 0x7FU) {
        dr = (uint32_t)'\b';
    } else if (dr == (uint32_t)'\r') {
        dr = (uint32_t)'\n';
    }
    *ch_out = (char)dr;
    return true;
}

static void uart_puts(const char* s) {
    while (*s != '\0') {
        uart_putc(*s++);
    }
}

static void uart_put_hex64(uint64_t v) {
    static const char HEX[] = "0123456789abcdef";
    uart_puts("0x");
    for (int shift = 60; shift >= 0; shift -= 4) {
        uart_putc(HEX[(v >> (unsigned)shift) & 0xFULL]);
    }
}

static void uart_put_u64(uint64_t v) {
    char   buf[24];
    size_t n = 0U;
    if (v == 0ULL) {
        uart_putc('0');
        return;
    }
    while (v > 0ULL) {
        buf[n++] = (char)('0' + (v % 10ULL));
        v /= 10ULL;
    }
    while (n > 0U) {
        uart_putc(buf[--n]);
    }
}

static __attribute__((noreturn)) void psci_system_off(void) {
    register uint64_t x0 __asm__("x0") = PSCI_0_2_FN_SYSTEM_OFF;
    __asm__ volatile("hvc #0" : : "r"(x0) : "memory");
    for (;;) {
        __asm__ volatile("wfi");
    }
}

void nomos_arch_report_fatal_fault(uint64_t ec, uint64_t esr, uint64_t elr, uint64_t far) {
    uart_puts("\n[NOMOS] FATAL EXCEPTION: EC=");
    uart_put_hex64(ec);
    uart_puts(" ESR=");
    uart_put_hex64(esr);
    uart_puts(" ELR=");
    uart_put_hex64(elr);
    uart_puts(" FAR=");
    uart_put_hex64(far);
    uart_putc('\n');
    psci_system_off();
}

static void k_panic(const char* msg) {
    uart_puts("[NOMOS] PANIC: ");
    uart_puts(msg);
    uart_putc('\n');
    psci_system_off();
}

#define KASSERT(cond, msg) \
    do {                   \
        if (!(cond))       \
            k_panic(msg);  \
    } while (0)

static void worker_strand_entry(void* arg) {
    uint64_t id = (uint64_t)(uintptr_t)arg;
    for (uint64_t step = 1ULL; step <= 3ULL; ++step) {
        g_worker_thread_checksum += id * 100ULL + step;
        (void)nomos_invoke_svc0(NOMOS_SVC_THREAD_YIELD);
    }
}

/* Non-yielding compute worker: ONLY makes interleaved progress via hardware Timer IRQ preemption! */
static void preempt_spinner_entry(void* arg) {
    uint64_t           which    = (uint64_t)(uintptr_t)arg;
    volatile uint32_t* my_prog  = (which == 1ULL) ? &g_preempt_progress_a : &g_preempt_progress_b;
    uint64_t           seen_irq = g_timer_irq_count;
    for (uint32_t step = 1U; step <= 2U; ++step) {
        while (g_timer_irq_count == seen_irq) {
            __asm__ volatile("" : : : "memory");
        }
        seen_irq = g_timer_irq_count;
        *my_prog = step;
    }
}

static void* compilerd_mint_code_arena(const nir_module_t* mod, uintptr_t slot_16k_addr, size_t* code_bytes_out) {
    KASSERT(nomos_arch_protect_16k_arena(slot_16k_addr, true, true, false), "CodeArena RW- stage failed");
    size_t emitted = 0U;
    KASSERT(nomos_aot_compile_arm64(mod, (uint8_t*)slot_16k_addr, NDRON_ARENA_QUANTUM, &emitted) == NOMOS_AOT_OK,
            "compilerd NIR->arm64 AOT failed");
    dcache_clean_inval_range((const void*)slot_16k_addr, emitted);
    KASSERT(nomos_arch_protect_16k_arena(slot_16k_addr, true, false, true), "CodeArena R-X W^X transition failed");
    if (code_bytes_out != NULL) {
        *code_bytes_out = emitted;
    }
    return (void*)slot_16k_addr;
}

/* Builds a verified `NIR_MOD_DEFAULT` `.nir` function that reads an i64 at `(base_ptr + byte_off)` + `bias` */
static void build_el0_arena_reader_nir(nir_module_t* mod) {
    nir_type_t params[2] = {NIR_TY_PTR, NIR_TY_I64};
    nir_module_init(mod, NIR_MOD_DEFAULT, NIR_TY_I64, 2U, params);
    uint16_t b0 = 0U;
    KASSERT(nir_add_block(mod, &b0) == NIR_OK, "el0 nir block");
    uint16_t addr   = 0U;
    uint16_t loaded = 0U;
    uint16_t bias   = 0U;
    uint16_t sum    = 0U;
    nir_emit_ptr_offset(mod, 0U /* base_ptr */, 1U /* byte_off */, &addr);
    nir_emit_load(mod, NIR_OP_LOAD_I64, addr, 0, &loaded);
    nir_emit_const_i64(mod, 2000, &bias);
    nir_emit_binop(mod, NIR_OP_ADD, loaded, bias, &sum);
    nir_emit_ret(mod, sum);
    KASSERT(nir_verify(mod, NULL) == NIR_OK, "el0 nir verify");
}

/* Mints an EL0-executable (`AP_RO_EL0 | PXN | NG`) W^X CodeArena with an `svc #0` exit trampoline */
static void compilerd_mint_el0_code_arena(const nir_module_t* mod,
                                          nomos_el0_vas_t*    vas,
                                          uintptr_t           code_arena_16k,
                                          size_t*             emitted_out) {
    KASSERT(nomos_arch_protect_16k_arena(code_arena_16k, true, true, false), "EL0 CodeArena stage RW");
    memset((void*)code_arena_16k, 0, NDRON_ARENA_QUANTUM);
    size_t emitted = 0U;
    KASSERT(nomos_aot_compile_arm64(mod, (uint8_t*)code_arena_16k, 0x3FE0U, &emitted) == NOMOS_AOT_OK,
            "EL0 NIR->arm64 AOT failed");

    /* Install 2-instruction EL0 exit stub at `+0x3FF0`: `movz x8, #4 (USER_EXIT); svc #0` */
    uint32_t* exit_stub = (uint32_t*)(void*)(code_arena_16k + 0x3FF0UL);
    exit_stub[0]        = 0xD2800008U | ((uint32_t)NOMOS_SVC_USER_EXIT << 5U);
    exit_stub[1]        = 0xD4000001U; /* svc #0 */

    /* Install 2-instruction rogue EL0 `mrs x0, CurrentEL` test stub at `+0x3FE0` */
    uint32_t* priv_probe = (uint32_t*)(void*)(code_arena_16k + 0x3FE0UL);
    priv_probe[0]        = 0xD5384240U; /* mrs x0, CurrentEL (privileged EL1-only register!) */
    priv_probe[1]        = 0xD65F03C0U; /* ret */

    dcache_clean_inval_range((const void*)code_arena_16k, NDRON_ARENA_QUANTUM);
    KASSERT(nomos_arch_protect_16k_arena(code_arena_16k, true, false, false), "EL1 lock CodeArena RO+XN");
    KASSERT(nomos_el0_vas_map_16k_arena(vas, code_arena_16k, true, true, false, true), "EL0 CodeArena R-X+PXN");
    if (emitted_out != NULL) {
        *emitted_out = emitted;
    }
}

typedef struct kernel_el0_pkg_ctx {
    nomos_el0_vas_t* vas;
    uintptr_t        code_arena;
    uintptr_t        stack_arena;
    uintptr_t        heap_arena;
} kernel_el0_pkg_ctx_t;

static kernel_el0_pkg_ctx_t g_el0_pkg_ctx;

typedef struct kernel_blk_ctx {
    uintptr_t                mmio_base;
    uint32_t                 mmio_ver;
    void*                    dma_arena;
    nomos_virtio_notify_fn_t aot_notify;
} kernel_blk_ctx_t;

static kernel_blk_ctx_t g_blk_ctx;
static nomos_blk_io_t   g_blk_io;

static bool kernel_blk_read_cb(void* ctx, uint64_t sector, void* dst_512b) {
    kernel_blk_ctx_t* b = (kernel_blk_ctx_t*)ctx;
    if (b == NULL || b->mmio_base == 0UL || b->dma_arena == NULL) {
        return false;
    }
    return nomos_virtio_blk_read_sector(b->mmio_base, b->mmio_ver, b->dma_arena, sector, dst_512b, b->aot_notify);
}

static bool kernel_blk_write_cb(void* ctx, uint64_t sector, const void* src_512b) {
    kernel_blk_ctx_t* b = (kernel_blk_ctx_t*)ctx;
    if (b == NULL || b->mmio_base == 0UL || b->dma_arena == NULL) {
        return false;
    }
    return nomos_virtio_blk_write_sector(b->mmio_base, b->mmio_ver, b->dma_arena, sector, src_512b, b->aot_notify);
}

static bool kernel_persist_store_and_bred(void* ctx, uint32_t* sectors_written_out) {
    (void)ctx;
    if (g_blk_ctx.mmio_base == 0UL) {
        if (sectors_written_out != NULL) {
            *sectors_written_out = 0U;
        }
        return false;
    }
    if (g_bred.line_count > 0U && g_nsh.shell_pid != 0U) {
        nomos_cap_t tb_cap = NOMOS_CAP_INVALID;
        void*       tb_mem = NULL;
        if (nomos_sys_arena_create(&g_kernel, g_nsh.shell_pid, &tb_cap, &tb_mem) == NOMOS_OK) {
            if (nomos_bred_build_dron(&g_bred, tb_mem, NULL) == NOMOS_OK) {
                nomos_oid_t tb_oid;
                if (nomos_store_put(&g_store, g_nsh.shell_pid, &tb_cap, &tb_oid) == NOMOS_OK) {
                    (void)nomos_store_attach_to_root(&g_store, g_nsh.shell_pid, g_nsh.active_root_cap, &tb_oid);
                }
            }
            (void)nomos_sys_cap_drop(&g_kernel, g_nsh.shell_pid, tb_cap);
        }
    }
    return nomos_store_save_block_device(&g_store, &g_blk_io, sectors_written_out) == NOMOS_OK;
}

/* Dynamic `nsh` -> `compilerd` -> `ASID=2` `EL0` package executor with hardware fault containment */
static bool kernel_nsh_exec_nir_el0(void*               ctx,
                                    const nir_module_t* mod,
                                    bool                inject_scratch_ptr,
                                    const int64_t*      i64_args,
                                    uint32_t            i64_argc,
                                    int64_t*            ret_out) {
    kernel_el0_pkg_ctx_t* ectx = (kernel_el0_pkg_ctx_t*)ctx;
    if (ectx == NULL || mod == NULL || ret_out == NULL) {
        return false;
    }
    if ((inject_scratch_ptr && i64_argc > 1U) || (!inject_scratch_ptr && i64_argc > 2U)) {
        return false;
    }
    if ((mod->flags & NIR_MOD_DRIVER) != 0U || nir_verify(mod, NULL) != NIR_OK) {
        return false;
    }
    if (!nomos_arch_protect_16k_arena(ectx->code_arena, true, true, false)) {
        return false;
    }
    memset((void*)ectx->code_arena, 0, NDRON_ARENA_QUANTUM);
    size_t emitted = 0U;
    if (nomos_aot_compile_arm64(mod, (uint8_t*)ectx->code_arena, 0x3FE0U, &emitted) != NOMOS_AOT_OK) {
        (void)nomos_arch_protect_16k_arena(ectx->code_arena, true, false, false);
        return false;
    }
    uint32_t* exit_stub = (uint32_t*)(void*)(ectx->code_arena + 0x3FF0UL);
    exit_stub[0]        = 0xD2800008U | ((uint32_t)NOMOS_SVC_USER_EXIT << 5U);
    exit_stub[1]        = 0xD4000001U; /* svc #0 */
    dcache_clean_inval_range((const void*)ectx->code_arena, NDRON_ARENA_QUANTUM);
    if (!nomos_arch_protect_16k_arena(ectx->code_arena, true, false, false) ||
        !nomos_el0_vas_map_16k_arena(ectx->vas, ectx->code_arena, true, true, false, true)) {
        return false;
    }

    uint64_t a0 = 0ULL;
    uint64_t a1 = 0ULL;
    if (inject_scratch_ptr) {
        memset((void*)ectx->heap_arena, 0, NDRON_ARENA_QUANTUM);
        a0 = (uint64_t)ectx->heap_arena;
        a1 = (i64_argc >= 1U && i64_args != NULL) ? (uint64_t)i64_args[0] : 0ULL;
    } else {
        a0 = (i64_argc >= 1U && i64_args != NULL) ? (uint64_t)i64_args[0] : 0ULL;
        a1 = (i64_argc >= 2U && i64_args != NULL) ? (uint64_t)i64_args[1] : 0ULL;
    }

    nomos_el0_result_t res = nomos_arch_exec_el0(ectx->vas, ectx->code_arena, ectx->stack_arena, a0, a1);
    if (res.faulted) {
        return false;
    }
    *ret_out = (mod->ret_type == (uint8_t)NIR_TY_VOID) ? 0 : (int64_t)res.return_val;
    return true;
}

/* ---------------- Interactive Desktop Terminal & Supervisor Helpers ---------------- */

static size_t k_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

static bool k_streq(const char* a, const char* b) {
    size_t i = 0U;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

static void k_append_str(char* dst, size_t cap, const char* src) {
    size_t cur = k_strlen(dst);
    size_t i   = 0U;
    while (src[i] != '\0' && cur + 1U < cap) {
        dst[cur++] = src[i++];
    }
    dst[cur] = '\0';
}

static void k_append_i64(char* dst, size_t cap, int64_t val) {
    char tmp[24];
    (void)ui_fmt_i64(tmp, sizeof(tmp), val);
    k_append_str(dst, cap, tmp);
}

static void k_append_hex32(char* dst, size_t cap, uint32_t v) {
    static const char HEX[] = "0123456789abcdef";
    char              buf[11];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 8; ++i) {
        buf[2 + i] = HEX[(v >> (unsigned)((7 - i) * 4)) & 0xFU];
    }
    buf[10] = '\0';
    k_append_str(dst, cap, buf);
}

static void term_clear(void) {
    g_term_head  = 0U;
    g_term_count = 0U;
}

static void term_push_raw_line(const char* s, size_t len) {
    uint32_t idx = 0U;
    if (g_term_count < NOMOS_TERM_HIST_MAX) {
        idx = (g_term_head + g_term_count) % NOMOS_TERM_HIST_MAX;
        g_term_count++;
    } else {
        idx         = g_term_head;
        g_term_head = (g_term_head + 1U) % NOMOS_TERM_HIST_MAX;
    }
    size_t n = len < (NOMOS_TERM_LINE_CAP - 1U) ? len : (NOMOS_TERM_LINE_CAP - 1U);
    for (size_t i = 0U; i < n; ++i) {
        g_term_hist[idx][i] = s[i];
    }
    g_term_hist[idx][n] = '\0';
}

static void term_println(const char* s) {
    size_t total = k_strlen(s);
    if (total == 0U) {
        term_push_raw_line("", 0U);
        return;
    }
    size_t off = 0U;
    while (off < total) {
        size_t nl = off;
        while (nl < total && s[nl] != '\n') {
            nl++;
        }
        size_t seg_len = nl - off;
        if (seg_len == 0U) {
            term_push_raw_line("", 0U);
        } else {
            size_t pos = 0U;
            while (pos < seg_len) {
                size_t chunk =
                    (seg_len - pos) > (NOMOS_TERM_LINE_CAP - 4U) ? (NOMOS_TERM_LINE_CAP - 4U) : (seg_len - pos);
                term_push_raw_line(s + off + pos, chunk);
                pos += chunk;
            }
        }
        off = (nl < total && s[nl] == '\n') ? (nl + 1U) : nl;
    }
}

/* Dynamically wraps logical history lines to `wrap_cols` and caps strictly to `max_rows` */
static uint32_t term_collect_wrapped_rows(uint32_t max_rows,
                                          uint32_t wrap_cols,
                                          char     out_rows[NOMOS_TERM_MAX_VIS_ROWS][NOMOS_TERM_LINE_CAP]) {
    if (max_rows > NOMOS_TERM_MAX_VIS_ROWS) {
        max_rows = NOMOS_TERM_MAX_VIS_ROWS;
    }
    if (wrap_cols < 16U) {
        wrap_cols = 16U;
    }
    if (wrap_cols > NOMOS_TERM_LINE_CAP - 4U) {
        wrap_cols = NOMOS_TERM_LINE_CAP - 4U;
    }
    if (max_rows == 0U || g_term_count == 0U) {
        return 0U;
    }

    uint32_t rev_cnt = 0U;
    for (uint32_t back = 0U; back < g_term_count && rev_cnt < max_rows; ++back) {
        uint32_t    hidx = (g_term_head + g_term_count - 1U - back) % NOMOS_TERM_HIST_MAX;
        const char* line = g_term_hist[hidx];
        size_t      len  = k_strlen(line);
        if (len == 0U) {
            g_term_rev_rows[rev_cnt][0] = '\0';
            rev_cnt++;
            continue;
        }
        uint32_t chunks = (uint32_t)((len + wrap_cols - 1U) / wrap_cols);
        for (uint32_t c = chunks; c >= 1U && rev_cnt < max_rows; --c) {
            size_t start = (size_t)(c - 1U) * wrap_cols;
            size_t clen  = (len - start) > wrap_cols ? wrap_cols : (len - start);
            for (size_t k = 0U; k < clen; ++k) {
                g_term_rev_rows[rev_cnt][k] = line[start + k];
            }
            g_term_rev_rows[rev_cnt][clen] = '\0';
            rev_cnt++;
        }
    }

    for (uint32_t r = 0U; r < rev_cnt; ++r) {
        memcpy(out_rows[r], g_term_rev_rows[rev_cnt - 1U - r], NOMOS_TERM_LINE_CAP);
    }
    return rev_cnt;
}

static void render_nsh_ui_frame(uint32_t           win_slot,
                                const char* const* btn_ids,
                                const char* const* btn_labels,
                                int32_t*           clicked_btn_out,
                                const char*        cmd_text,
                                uint32_t           cmd_len,
                                bool               show_caret,
                                uint32_t           accent_rgba) {
    int32_t wx = 28, wy = 76, ww = 1380, wh = 680;
    (void)nomos_compositor_get_window_rect(&g_compositor, win_slot, &wx, &wy, &ww, &wh, NULL);
    int32_t s = g_nsh_ui.scale >= 2 ? 2 : 1;

    nomos_ui_begin(&g_nsh_ui, "Nomos Shell (nsh) - Lisp-1 DRON REPL", wx, wy, ww, wh);
    (void)nomos_ui_button_row(&g_nsh_ui, 5U, btn_ids, btn_labels, clicked_btn_out);

    int32_t  prompt_y  = wy + wh - 24 * s;
    int32_t  avail_h   = (prompt_y - 4 * s) - g_nsh_ui.layout_cursor_y;
    uint32_t max_rows  = (avail_h >= 22 * s) ? (uint32_t)(avail_h / (22 * s)) : 0U;
    uint32_t wrap_cols = (ww > 180 * s) ? (uint32_t)((ww - 24 * s) / (8 * s)) : 20U;
    if (wrap_cols > 152U) {
        wrap_cols = 152U;
    }

    uint32_t vis_cnt = term_collect_wrapped_rows(max_rows, wrap_cols, g_term_vis_rows);
    for (uint32_t i = 0U; i < vis_cnt; ++i) {
        const char* ln = g_term_vis_rows[i];
        bool is_hl = (ln[0] == '=' && ln[1] == '>') || (ln[0] == ' ' && ln[1] == ' ' && ln[2] == ' ' && ln[3] == '^');
        nomos_ui_label(&g_nsh_ui, ":ln", ln, is_hl ? accent_rgba : 0U);
    }

    if (prompt_y > g_nsh_ui.win_y + 26 * s) {
        uint32_t    max_cmd_vis = (wrap_cols > 8U) ? (wrap_cols - 8U) : 12U;
        const char* visible_cmd = cmd_text;
        if (cmd_len > max_cmd_vis) {
            visible_cmd = cmd_text + (cmd_len - max_cmd_vis);
        }
        char prompt_line[160];
        prompt_line[0] = '\0';
        k_append_str(prompt_line, sizeof(prompt_line), "nsh> ");
        k_append_str(prompt_line, sizeof(prompt_line), visible_cmd);
        if (show_caret) {
            k_append_str(prompt_line, sizeof(prompt_line), "_");
        }
        g_nsh_ui.layout_cursor_y = prompt_y;
        nomos_ui_label(&g_nsh_ui, ":prompt", prompt_line, accent_rgba);
    }
}

static uint32_t count_active_procs(void) {
    uint32_t cnt = 0U;
    for (uint32_t p = 1U; p < NOMOS_MAX_PROCS; ++p) {
        if (g_kernel.procs[p].active) {
            cnt++;
        }
    }
    return cnt;
}

static void run_el0_live_sandbox_demo(uintptr_t el0_code_arena,
                                      uintptr_t el0_stack_arena,
                                      uintptr_t el0_ro_dron_arena,
                                      uintptr_t el0_peer_arena) {
    /* 1. Valid EL0 userspace `.nir` execution reading granted sealed DRON v2 superblock (`2027 + 2000 = 4027`) */
    nomos_el0_result_t ok_res =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena, el0_stack_arena, el0_ro_dron_arena, 120ULL);

    /* 2. Rogue EL0 attempt to read ungranted peer process Arena -> Hardware Translation Fault (`EC=0x24`) */
    nomos_el0_result_t iso_res =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena, el0_stack_arena, el0_peer_arena, 0ULL);

    char msg1[120];
    msg1[0] = '\0';
    k_append_str(msg1, sizeof(msg1), "[el0-asid=1] Valid NIR @ EL0 read ^DiskSuperblock => ");
    k_append_i64(msg1, sizeof(msg1), (int64_t)ok_res.return_val);
    term_println(msg1);
    uart_puts(msg1);
    uart_putc('\n');

    char msg2[120];
    msg2[0] = '\0';
    k_append_str(msg2, sizeof(msg2), "[el0-asid=1] Contained rogue peer-Arena read! EC=");
    k_append_hex32(msg2, sizeof(msg2), (uint32_t)iso_res.fault_ec);
    k_append_str(msg2, sizeof(msg2), " ESR=");
    k_append_hex32(msg2, sizeof(msg2), (uint32_t)iso_res.fault_esr);
    k_append_str(msg2, sizeof(msg2), " (total=");
    k_append_i64(msg2, sizeof(msg2), (int64_t)g_el0_contained_faults);
    k_append_str(msg2, sizeof(msg2), ")");
    term_println(msg2);
    uart_puts(msg2);
    uart_putc('\n');
}

static const char BRED_C23_TEMPLATE[] = "// Bred Live C23 -> NIR -> EL0 (ASID=2) Sandbox\n"
                                        "long bred_live(long n) {\n"
                                        "  long a = 0;\n"
                                        "  long b = 1;\n"
                                        "  for (long i = 0; i < n; i++) {\n"
                                        "    long next = a + b;\n"
                                        "    a = b;\n"
                                        "    b = next;\n"
                                        "  }\n"
                                        "  return a;\n"
                                        "}";

static const char BRED_SCM_TEMPLATE[] = "; Bred Live R7RS Scheme -> NIR -> EL0 (ASID=2)\n"
                                        "(define (bred-live n)\n"
                                        "  (let loop ((i 1) (acc 0))\n"
                                        "    (if (> i n)\n"
                                        "      acc\n"
                                        "      (loop (+ i 1) (+ acc (* i i))))))";

static bool compile_and_run_bred_el0(int64_t arg_x0, int64_t* result_out, char* status_buf, size_t status_cap) {
    static char src_buf[4096];
    size_t      src_len = nomos_bred_to_string(&g_bred, src_buf, sizeof(src_buf));

    nir_module_t      mod;
    nomos_lang_diag_t diag;
    char              fn_name[32];
    fn_name[0]                 = '\0';
    bool                is_scm = (g_bred.lang == NOMOS_BRED_LANG_SCHEME);
    nomos_lang_status_t cst = is_scm ? nomos_scm2nir_compile(src_buf, src_len, &mod, fn_name, sizeof(fn_name), &diag)
                                     : nomos_c2nir_compile(src_buf, src_len, &mod, fn_name, sizeof(fn_name), &diag);
    if (cst != NOMOS_LANG_OK) {
        status_buf[0] = '\0';
        k_append_str(status_buf, status_cap, "[Compile Error L");
        k_append_i64(status_buf, status_cap, (int64_t)diag.line);
        k_append_str(status_buf, status_cap, "] ");
        k_append_str(status_buf, status_cap, diag.msg);
        term_println(status_buf);
        return false;
    }
    if (fn_name[0] == '\0') {
        k_append_str(fn_name, sizeof(fn_name), is_scm ? "bred-live" : "bred_live");
    }

    bool     inject_ptr = (mod.param_count >= 1U && mod.param_types[0] == (uint8_t)NIR_TY_PTR);
    uint32_t i64_cnt    = inject_ptr ? ((uint32_t)mod.param_count - 1U) : (uint32_t)mod.param_count;

    nomos_cap_t pkg_cap = NOMOS_CAP_INVALID;
    void*       pkg_mem = NULL;
    if (nomos_sys_arena_create(&g_kernel, g_nsh.shell_pid, &pkg_cap, &pkg_mem) == NOMOS_OK) {
        if (nomos_package_build_nir(pkg_mem, fn_name, is_scm ? "scheme" : "c23", &mod, NULL) == NOMOS_OK) {
            nomos_oid_t poid;
            if (nomos_store_put(&g_store, g_nsh.shell_pid, &pkg_cap, &poid) == NOMOS_OK) {
                (void)nomos_store_attach_to_root(&g_store, g_nsh.shell_pid, g_nsh.active_root_cap, &poid);
                nomos_nsh_bind_package(&g_nsh, fn_name, (uint8_t)i64_cnt);
            }
        }
        (void)nomos_sys_cap_drop(&g_kernel, g_nsh.shell_pid, pkg_cap);
    }

    int64_t args[2] = {arg_x0, 0};
    int64_t ret_val = 0;
    if (!kernel_nsh_exec_nir_el0(&g_el0_pkg_ctx, &mod, inject_ptr, args, i64_cnt > 2U ? 2U : i64_cnt, &ret_val)) {
        status_buf[0] = '\0';
        k_append_str(status_buf, status_cap, "[EL0 ASID=2 Fault Contained!] Execution trapped safely by MMU");
        term_println(status_buf);
        return false;
    }

    if (result_out != NULL) {
        *result_out = ret_val;
    }
    status_buf[0] = '\0';
    k_append_str(status_buf, status_cap, "[EL0 OK] ");
    k_append_str(status_buf, status_cap, fn_name);
    k_append_str(status_buf, status_cap, "(");
    if (i64_cnt >= 1U) {
        k_append_i64(status_buf, status_cap, arg_x0);
    }
    if (i64_cnt >= 2U) {
        k_append_str(status_buf, status_cap, ", 0");
    }
    k_append_str(status_buf, status_cap, ") => ");
    k_append_i64(status_buf, status_cap, ret_val);
    k_append_str(status_buf, status_cap, " | Run in nsh: ");
    k_append_str(status_buf, status_cap, fn_name);
    if (i64_cnt >= 1U) {
        k_append_str(status_buf, status_cap, " ");
        k_append_i64(status_buf, status_cap, arg_x0);
    }
    if (i64_cnt >= 2U) {
        k_append_str(status_buf, status_cap, " 0");
    }
    term_println(status_buf);
    return true;
}

static void ai_agent_auto_tune_studio(uint32_t       agent_pid,
                                      nomos_ui_cap_t inspect_cap,
                                      nomos_ui_cap_t act_cap,
                                      uint32_t*      preset_seq_inout,
                                      char*          agent_status_out,
                                      size_t         status_cap) {
    static const int64_t PRESET_GAIN[3]      = {-6, 2, -1};
    static const int64_t PRESET_CUTOFF[3]    = {1800, 5400, 3600};
    static const char    PRESET_NAMES[3][28] = {
        "Warm (-6dB, 1.8kHz)",
        "Punch (+2dB, 5.4kHz)",
        "Broadcast (-1dB, 3.6kHz)",
    };

    const void* frame_dron = NULL;
    if (nomos_compositor_inspect(&g_compositor, inspect_cap, &frame_dron, NULL) != NOMOS_OK) {
        return;
    }
    uint32_t idx = (*preset_seq_inout) % 3U;
    (*preset_seq_inout)++;

    static const char TARGETS[2][8] = {"gain", "cutoff"};
    int64_t           vals[2]       = {PRESET_GAIN[idx], PRESET_CUTOFF[idx]};
    for (uint32_t i = 0U; i < 2U; ++i) {
        nomos_cap_t icap = NOMOS_CAP_INVALID;
        void*       imem = NULL;
        if (nomos_sys_arena_create(&g_kernel, agent_pid, &icap, &imem) == NOMOS_OK) {
            char itxt[96];
            itxt[0] = '\0';
            k_append_str(itxt, sizeof(itxt), "^UiIntent {:target :");
            k_append_str(itxt, sizeof(itxt), TARGETS[i]);
            k_append_str(itxt, sizeof(itxt), " :op :set-value :value ");
            k_append_i64(itxt, sizeof(itxt), vals[i]);
            k_append_str(itxt, sizeof(itxt), "}");
            if (ndron_parse_text(itxt, k_strlen(itxt), imem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK) {
                (void)nomos_compositor_act(&g_compositor, agent_pid, act_cap, icap);
            } else {
                (void)nomos_sys_cap_drop(&g_kernel, agent_pid, icap);
            }
        }
    }

    agent_status_out[0] = '\0';
    k_append_str(agent_status_out, status_cap, "AI Bus: ");
    k_append_str(agent_status_out, status_cap, PRESET_NAMES[idx]);

    char log_line[96];
    log_line[0] = '\0';
    k_append_str(log_line, sizeof(log_line), "[ai-agent] UiAct -> ");
    k_append_str(log_line, sizeof(log_line), PRESET_NAMES[idx]);
    term_println(log_line);
    uart_puts(log_line);
    uart_putc('\n');
}

static void exec_interactive_nsh_command(const char*       raw_line,
                                         uint32_t          agent_pid,
                                         nomos_ui_cap_t    studio_inspect_cap,
                                         nomos_ui_cap_t    studio_act_cap,
                                         uintptr_t         el0_code_arena,
                                         uintptr_t         el0_stack_arena,
                                         uintptr_t         el0_ro_dron_arena,
                                         uintptr_t         el0_peer_arena,
                                         nomos_theme_id_t* theme_inout,
                                         uint32_t*         agent_seq_inout,
                                         char*             agent_status_buf,
                                         size_t            agent_status_cap) {
    while (*raw_line == ' ' || *raw_line == '\t') {
        raw_line++;
    }
    if (*raw_line == '\0') {
        return;
    }

    char echo_line[300];
    echo_line[0] = '\0';
    k_append_str(echo_line, sizeof(echo_line), "nsh> ");
    k_append_str(echo_line, sizeof(echo_line), raw_line);
    term_println(echo_line);

    if (k_streq(raw_line, "clear")) {
        term_clear();
        return;
    }
    if (k_streq(raw_line, "help")) {
        term_println("Direct packages: fib-c23 12  |  persist-cube 9  |  bred_live 12  |  100 | tri-scm");
        term_println("Compile & save:  compile-c 'sq \"long sq(long x) { return x * x; }\"  ->  sq 15");
        term_println("Workspaces/WM:   ws 1..4 (or F1..F4)  |  tile / float (or F5)  |  save-store  |  poweroff");
        return;
    }
    if (k_streq(raw_line, "tile")) {
        g_compositor.wm_mode = NOMOS_WM_TILED;
        term_println("=> WM: tiled mode (drag splitter dividers to resize panes)");
        return;
    }
    if (k_streq(raw_line, "float")) {
        g_compositor.wm_mode = NOMOS_WM_FLOAT;
        term_println("=> WM: floating mode (drag titlebar to move, bottom-right grip to resize)");
        return;
    }
    if (raw_line[0] == 'w' && raw_line[1] == 's' && raw_line[2] == ' ' && raw_line[3] >= '1' && raw_line[3] <= '4' &&
        raw_line[4] == '\0') {
        uint32_t ws_idx = (uint32_t)(raw_line[3] - '1');
        (void)nomos_compositor_switch_workspace(&g_compositor, ws_idx);
        char wmsg[48];
        wmsg[0] = '\0';
        k_append_str(wmsg, sizeof(wmsg), "=> switched to workspace ");
        k_append_i64(wmsg, sizeof(wmsg), (int64_t)(ws_idx + 1U));
        term_println(wmsg);
        return;
    }
    if (k_streq(raw_line, "el0-test")) {
        run_el0_live_sandbox_demo(el0_code_arena, el0_stack_arena, el0_ro_dron_arena, el0_peer_arena);
        return;
    }
    if (k_streq(raw_line, "theme")) {
        *theme_inout = (nomos_theme_id_t)(((uint32_t)(*theme_inout) + 1U) % 3U);
        term_println("=> switched desktop compositor theme");
        return;
    }
    if (k_streq(raw_line, "agent")) {
        ai_agent_auto_tune_studio(
            agent_pid, studio_inspect_cap, studio_act_cap, agent_seq_inout, agent_status_buf, agent_status_cap);
        return;
    }
    if (k_streq(raw_line, "poweroff") || k_streq(raw_line, "shutdown") || k_streq(raw_line, "quit")) {
        uart_puts("[NOMOS] Interactive poweroff requested — shutting down via PSCI.\n");
        psci_system_off();
    }

    nsh_ref_t    res = NSH_NIL_REF;
    nsh_status_t st  = nomos_nsh_eval_line(&g_nsh, raw_line, &res);
    if (st != NSH_OK) {
        const char* err_msg = "=> error: evaluation failed";
        if (st == NSH_ERR_SYNTAX) {
            err_msg = "=> error: syntax error";
        } else if (st == NSH_ERR_UNBOUND) {
            err_msg = "=> error: unbound symbol (try 'help')";
        } else if (st == NSH_ERR_TYPE) {
            err_msg = "=> error: type mismatch";
        } else if (st == NSH_ERR_ARITY) {
            err_msg = "=> error: arity mismatch";
        } else if (st == NSH_ERR_EXEC) {
            err_msg = "=> error: compile error or EL0 hardware fault contained!";
        }
        term_println(err_msg);
        uart_puts(err_msg);
        uart_putc('\n');
        return;
    }

    /* Format lists of structured DRON tagged/map objects (`ps`, `query-tag 'Package`) one item per line! */
    if (res != NSH_NIL_REF && g_nsh.nodes[res].kind == (uint8_t)NSH_VAL_CONS) {
        nsh_ref_t first_el = g_nsh.nodes[res].car;
        if (first_el != NSH_NIL_REF && (g_nsh.nodes[first_el].kind == (uint8_t)NSH_VAL_TAGGED ||
                                        g_nsh.nodes[first_el].kind == (uint8_t)NSH_VAL_MAP)) {
            nsh_ref_t cur    = res;
            bool      is_fst = true;
            while (cur != NSH_NIL_REF && g_nsh.nodes[cur].kind == (uint8_t)NSH_VAL_CONS) {
                nsh_ref_t item    = g_nsh.nodes[cur].car;
                nsh_ref_t nxt     = g_nsh.nodes[cur].cdr;
                bool      is_last = (nxt == NSH_NIL_REF || g_nsh.nodes[nxt].kind != (uint8_t)NSH_VAL_CONS);
                g_eval_fmt_buf[0] = '\0';
                k_append_str(g_eval_fmt_buf, sizeof(g_eval_fmt_buf), is_fst ? "=> (" : "   ");
                size_t pfx_len = k_strlen(g_eval_fmt_buf);
                size_t wlen    = 0U;
                if (nomos_nsh_format(
                        &g_nsh, item, g_eval_fmt_buf + pfx_len, sizeof(g_eval_fmt_buf) - pfx_len - 2U, &wlen) ==
                    NSH_OK) {
                    if (is_last) {
                        k_append_str(g_eval_fmt_buf, sizeof(g_eval_fmt_buf), ")");
                    }
                    term_println(g_eval_fmt_buf);
                    uart_puts(g_eval_fmt_buf);
                    uart_putc('\n');
                }
                is_fst = false;
                cur    = nxt;
            }
            return;
        }
    }

    g_eval_fmt_buf[0] = '=';
    g_eval_fmt_buf[1] = '>';
    g_eval_fmt_buf[2] = ' ';
    size_t written    = 0U;
    if (nomos_nsh_format(&g_nsh, res, g_eval_fmt_buf + 3U, sizeof(g_eval_fmt_buf) - 3U, &written) == NSH_OK) {
        term_println(g_eval_fmt_buf);
        uart_puts(g_eval_fmt_buf);
        uart_putc('\n');
    } else {
        term_println("=> <result truncated>");
    }
}

void nomos_kmain(void);

__asm__(".section .text.boot,\"ax\"\n"
        ".global _nomos_boot_entry\n"
        "_nomos_boot_entry:\n"
        "    msr daifset, #0xf\n"
        "    mrs x9, CurrentEL\n"
        "    lsr x9, x9, #2\n"
        "    cmp x9, #1\n"
        "    b.ne 1f\n"
        "    mov x10, #(3 << 20)\n"
        "    msr cpacr_el1, x10\n"
        "    isb\n"
        "1:\n"
        "    adrp x11, __bss_start\n"
        "    add  x11, x11, :lo12:__bss_start\n"
        "    adrp x12, __bss_end\n"
        "    add  x12, x12, :lo12:__bss_end\n"
        "2:\n"
        "    cmp  x11, x12\n"
        "    b.hs 3f\n"
        "    str  xzr, [x11], #8\n"
        "    b    2b\n"
        "3:\n"
        "    adrp x13, g_kernel_boot_stack\n"
        "    add  x13, x13, :lo12:g_kernel_boot_stack\n"
        "    add  x13, x13, #131072\n"
        "    mov  sp, x13\n"
        "    bl   nomos_kmain\n"
        "4:\n"
        "    wfi\n"
        "    b    4b\n");

void nomos_kmain(void) {
    uint64_t current_el = 0ULL;
    uint64_t midr       = 0ULL;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(current_el));
    __asm__ volatile("mrs %0, MIDR_EL1" : "=r"(midr));

    uart_puts("\n============================================================\n");
    uart_puts("[NOMOS] Nomos C23 Operating System v0.5.0 (M0-M11 Persistent BLAKE3 OS)\n");
    uart_puts("[NOMOS] Arch: aarch64 | EL=");
    uart_put_u64((current_el >> 2U) & 3ULL);
    uart_puts(" | MIDR=");
    uart_put_hex64(midr);
    uart_puts(" | ArenaQuantum=16384B\n");

    /* Select 11 contiguous 16 KB Arenas guaranteed to lie inside one 2 MB L2 slice */
    const uintptr_t qmask               = (uintptr_t)(NDRON_ARENA_QUANTUM - 1UL);
    uintptr_t       p0                  = ((uintptr_t)g_fine_mmu_pool + qmask) & ~qmask;
    uintptr_t       fine_base           = ((p0 >> 21U) == ((p0 + 11UL * NDRON_ARENA_QUANTUM - 1UL) >> 21U))
                                              ? p0
                                              : ((p0 + (2UL << 20U)) & ~((2UL << 20U) - 1UL));
    uintptr_t       code_slot_probe     = fine_base + 0UL * NDRON_ARENA_QUANTUM;
    uintptr_t       code_slot_notify    = fine_base + 1UL * NDRON_ARENA_QUANTUM;
    uintptr_t       guard_arena_addr    = fine_base + 2UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_code_arena      = fine_base + 3UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_stack_arena     = fine_base + 4UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_ro_dron_arena   = fine_base + 5UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_peer_priv_arena = fine_base + 6UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_pkg_code_arena  = fine_base + 7UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_pkg_stack_arena = fine_base + 8UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_pkg_heap_arena  = fine_base + 9UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_pkg_guard_arena = fine_base + 10UL * NDRON_ARENA_QUANTUM;

    /* M1: ARMv8 Stage-1 EL1 MMU + VBAR_EL1 + Hardware Fault Isolation + Threads */
    KASSERT(nomos_arch_init_vectors_and_mmu(
                fine_base, __bss_start, __bss_end, g_kernel_boot_stack, sizeof(g_kernel_boot_stack)),
            "ARMv8 EL1 MMU init failed");

    uint64_t t0 = nomos_invoke_svc0(NOMOS_SVC_GET_TIMER_TICKS);
    uint64_t hz = nomos_arch_timer_freq();
    KASSERT(hz > 0ULL, "CNTFRQ_EL0 returned 0");

    KASSERT(nomos_arch_protect_16k_arena(guard_arena_addr, false, false, false), "unmap guard arena failed");
    g_expect_mmu_fault           = true;
    volatile uint64_t dummy_read = *(volatile uint64_t*)guard_arena_addr;
    (void)dummy_read;
    KASSERT(g_mmu_fault_count == 1ULL && g_last_fault_far == guard_arena_addr,
            "MMU failed to trap unmapped 16KB Arena access!");
    KASSERT(nomos_arch_protect_16k_arena(guard_arena_addr, true, true, false), "remap guard arena failed");

    uint32_t th1 = nomos_kthread_spawn(worker_strand_entry, (void*)(uintptr_t)1ULL);
    uint32_t th2 = nomos_kthread_spawn(worker_strand_entry, (void*)(uintptr_t)2ULL);
    while (!g_kthreads[th1].finished || !g_kthreads[th2].finished) {
        (void)nomos_invoke_svc0(NOMOS_SVC_THREAD_YIELD);
    }
    KASSERT(g_worker_thread_checksum == 912ULL, "kthread checksum mismatch");
    uart_puts("[NOMOS] M1 MMU + VBAR_EL1 + Threads OK: TimerHz=");
    uart_put_u64(hz);
    uart_putc('\n');

    /* Initialize CSpace & 80 x 16 KB Physical Arenas */
    uint32_t  init_pid      = 0U;
    uintptr_t slabs_addr    = ((uintptr_t)g_phys_arena_pool + qmask) & ~qmask;
    void*     aligned_slabs = (void*)slabs_addr;
    KASSERT(nomos_kernel_init(&g_kernel, aligned_slabs, 80U, &init_pid) == NOMOS_OK, "nomos_kernel_init failed");

    uint32_t store_pid = 0U;
    uint32_t comp_pid  = 0U;
    uint32_t nsh_pid   = 0U;
    uint32_t drv_pid   = 0U;
    uint32_t agent_pid = 0U;
    KASSERT(nomos_sys_spawn(
                &g_kernel, init_pid, "stored", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &store_pid, NULL, NULL) == NOMOS_OK,
            "spawn stored");
    KASSERT(nomos_sys_spawn(
                &g_kernel, init_pid, "compositor", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &comp_pid, NULL, NULL) ==
                NOMOS_OK,
            "spawn comp");
    KASSERT(nomos_sys_spawn(&g_kernel, init_pid, "nsh", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &nsh_pid, NULL, NULL) ==
                NOMOS_OK,
            "spawn nsh");
    KASSERT(
        nomos_sys_spawn(&g_kernel, init_pid, "virtio-drv", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &drv_pid, NULL, NULL) ==
            NOMOS_OK,
        "spawn drv");
    KASSERT(
        nomos_sys_spawn(&g_kernel, init_pid, "ai-agent", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &agent_pid, NULL, NULL) ==
            NOMOS_OK,
        "spawn agent");

    /* M2: compilerd W^X CodeArenas + Portable .nir VirtIO-MMIO Drivers */
    nir_module_t probe_nir;
    nir_module_t notify_nir;
    KASSERT(nomos_build_virtio_probe_nir(&probe_nir) == NIR_OK, "probe_nir");
    KASSERT(nomos_build_virtio_notify_nir(&notify_nir) == NIR_OK, "notify_nir");

    size_t                  probe_bytes  = 0U;
    size_t                  notify_bytes = 0U;
    nomos_virtio_probe_fn_t aot_probe =
        (nomos_virtio_probe_fn_t)compilerd_mint_code_arena(&probe_nir, code_slot_probe, &probe_bytes);
    nomos_virtio_notify_fn_t aot_notify =
        (nomos_virtio_notify_fn_t)compilerd_mint_code_arena(&notify_nir, code_slot_notify, &notify_bytes);

    g_expect_mmu_fault                   = true;
    *(volatile uint32_t*)code_slot_probe = 0xDEADBEEFU;
    KASSERT(g_mmu_fault_count == 2ULL, "W^X R-X write fault not trapped");

    /* Verify M6 cross-ISA x86_64 AOT emission of the exact same .nir driver */
    uint8_t x64_code_probe[1024];
    size_t  x64_probe_bytes = 0U;
    KASSERT(nomos_aot_compile_x86_64(&probe_nir, x64_code_probe, sizeof(x64_code_probe), &x64_probe_bytes) ==
                NOMOS_AOT_OK,
            "M6 NIR->x86_64 cross-AOT failed");

    uintptr_t blk_mmio                          = 0UL;
    uint32_t  blk_ver                           = 0U;
    uintptr_t gpu_mmio                          = 0UL;
    uint32_t  gpu_ver                           = 0U;
    uintptr_t input_mmios[NOMOS_MAX_INPUT_DEVS] = {0};
    uint32_t  input_vers[NOMOS_MAX_INPUT_DEVS]  = {0};
    uint32_t  input_dev_count                   = 0U;

    for (uint32_t slot = 0U; slot < QEMU_VIRTIO_MMIO_SLOTS; ++slot) {
        uintptr_t slot_base = QEMU_VIRTIO_MMIO_BASE + (uintptr_t)slot * QEMU_VIRTIO_MMIO_STRIDE;
        int64_t   packed    = aot_probe(slot_base);
        if (packed != 0) {
            uint32_t ver    = (uint32_t)((uint64_t)packed >> 16U);
            uint32_t dev_id = (uint32_t)((uint64_t)packed & 0xFFFFULL);
            if (dev_id == VIRTIO_DEV_BLK && blk_mmio == 0UL) {
                blk_mmio = slot_base;
                blk_ver  = ver;
            } else if (dev_id == VIRTIO_DEV_GPU && gpu_mmio == 0UL) {
                gpu_mmio = slot_base;
                gpu_ver  = ver;
            } else if (dev_id == VIRTIO_DEV_INPUT && input_dev_count < NOMOS_MAX_INPUT_DEVS) {
                input_mmios[input_dev_count] = slot_base;
                input_vers[input_dev_count]  = ver;
                input_dev_count++;
            }
        }
    }

    nomos_cap_t blk_dma_cap   = NOMOS_CAP_INVALID;
    void*       blk_dma_arena = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, drv_pid, &blk_dma_cap, &blk_dma_arena) == NOMOS_OK, "blk dma");

    nomos_cap_t sb_cap   = NOMOS_CAP_INVALID;
    void*       sb_arena = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, drv_pid, &sb_cap, &sb_arena) == NOMOS_OK, "sb");

    if (blk_mmio != 0UL) {
        KASSERT(nomos_virtio_blk_read_sector(blk_mmio, blk_ver, blk_dma_arena, 0ULL, sb_arena, aot_notify),
                "virtio-blk DMA failed");
        KASSERT(ndron_validate(sb_arena, 512U) == NDRON_OK, "disk superblock DRON v2 invalid");
        uart_puts("[NOMOS] virtio-blk DMA OK: zero-parse ^DiskSuperblock {:version 2027} loaded\n");
    } else {
        static const char FALLBACK_SB[] = "^DiskSuperblock {:version 2027}";
        KASSERT(ndron_parse_text(FALLBACK_SB, sizeof(FALLBACK_SB) - 1U, sb_arena, NDRON_ARENA_QUANTUM, NULL) ==
                    NDRON_OK,
                "fallback sb");
    }
    memcpy((void*)el0_ro_dron_arena, sb_arena, 512U);

    /* M3 & M11: `stored` BLAKE3 Content-Addressed DB + Cross-Reboot `virtio-blk` Journal Recovery! */
    KASSERT(nomos_store_init(&g_store, &g_kernel, store_pid) == NOMOS_OK, "store init");
    g_blk_ctx = (kernel_blk_ctx_t){
        .mmio_base  = blk_mmio,
        .mmio_ver   = blk_ver,
        .dma_arena  = blk_dma_arena,
        .aot_notify = aot_notify,
    };
    g_blk_io = (nomos_blk_io_t){
        .ctx           = &g_blk_ctx,
        .total_sectors = 1024ULL,
        .read_sector   = kernel_blk_read_cb,
        .write_sector  = kernel_blk_write_cb,
    };

    nomos_root_cap_t sys_root            = 0ULL;
    uint32_t         recovered_obj_count = 0U;
    bool             recovered_from_disk =
        (blk_mmio != 0UL &&
         nomos_store_load_block_device(&g_store, &g_blk_io, "sys-root", &sys_root, &recovered_obj_count) == NOMOS_OK);

    nomos_oid_t sb_oid;
    char        sb_hex[65];
    nomos_oid_t pkg_oid;

    if (recovered_from_disk) {
        (void)nomos_sys_cap_drop(&g_kernel, drv_pid, sb_cap);
        nomos_dl_query_t sbq;
        memset(&sbq, 0, sizeof(sbq));
        sbq.clause_count  = 1U;
        sbq.clauses[0].op = NOMOS_DL_TAG_EQ;
        memcpy(sbq.clauses[0].str_val, "DiskSuperblock", 15U);
        uint32_t sb_hits = 0U;
        KASSERT(nomos_store_query(&g_store, &sys_root, 1U, &sbq, &sb_oid, NULL, 1U, &sb_hits) == NOMOS_OK &&
                    sb_hits == 1U,
                "recovered DiskSuperblock query failed");
        nomos_blake3_hex(sb_oid.bytes, sb_hex);
        sb_hex[16] = '\0';

        nomos_dl_query_t pkq;
        memset(&pkq, 0, sizeof(pkq));
        pkq.clause_count  = 2U;
        pkq.clauses[0].op = NOMOS_DL_TAG_EQ;
        memcpy(pkq.clauses[0].str_val, "Package", 8U);
        pkq.clauses[1].op = NOMOS_DL_STR_EQ;
        memcpy(pkq.clauses[1].key, "name", 5U);
        memcpy(pkq.clauses[1].str_val, "studio", 7U);
        uint32_t pk_hits = 0U;
        KASSERT(nomos_store_query(&g_store, &sys_root, 1U, &pkq, &pkg_oid, NULL, 1U, &pk_hits) == NOMOS_OK &&
                    pk_hits >= 1U,
                "recovered studio ^Package query failed");
    } else {
        KASSERT(nomos_store_put(&g_store, drv_pid, &sb_cap, &sb_oid) == NOMOS_OK, "store put sb");
        (void)nomos_sys_cap_drop(&g_kernel, drv_pid, sb_cap);

        nomos_blake3_hex(sb_oid.bytes, sb_hex);
        sb_hex[16] = '\0';

        nomos_cap_t pkg_cap = NOMOS_CAP_INVALID;
        void*       pkg_mem = NULL;
        KASSERT(nomos_sys_arena_create(&g_kernel, init_pid, &pkg_cap, &pkg_mem) == NOMOS_OK, "pkg");
        ndron_builder_t pb;
        ndron_builder_init(&pb, pkg_mem, NDRON_ARENA_QUANTUM);
        uint32_t proot = 0U;
        uint32_t pmap  = 0U;
        uint32_t pkv   = 0U;
        uint32_t dkv   = 0U;
        ndron_alloc_slots(&pb, 1U, &proot);
        ndron_set_tagged(&pb, proot, "Package", 7U, &pmap);
        ndron_set_map(&pb, pmap, 2U, &pkv);
        ndron_set_sym_kind(&pb, pkv + 0U, NDRON_KEYWORD, "name", 4U);
        ndron_set_bytes_kind(&pb, pkv + 16U, NDRON_STRING, "studio", 6U);
        ndron_set_sym_kind(&pb, pkv + 32U, NDRON_KEYWORD, "deps", 4U);
        ndron_set_map(&pb, pkv + 48U, 1U, &dkv);
        ndron_set_sym_kind(&pb, dkv + 0U, NDRON_KEYWORD, "superblock", 10U);
        ndron_set_sym_kind(&pb, dkv + 16U, NDRON_REF, sb_hex, 16U);
        KASSERT(ndron_builder_finish(&pb, proot, NULL, NULL) == NDRON_OK, "pkg finish");

        KASSERT(nomos_store_put(&g_store, init_pid, &pkg_cap, &pkg_oid) == NOMOS_OK, "store put pkg");
        (void)nomos_sys_cap_drop(&g_kernel, init_pid, pkg_cap);
        KASSERT(nomos_store_root_create(&g_store, init_pid, "sys-root", &pkg_oid, &sys_root) == NOMOS_OK,
                "root create");
    }

    uint32_t studio_pid = 0U;
    uint32_t dep_cnt    = 0U;
    KASSERT(nomos_store_spawn_package(&g_store, init_pid, sys_root, &pkg_oid, &studio_pid, &dep_cnt) == NOMOS_OK &&
                dep_cnt == 1U,
            "M3 ^Package sysroot spawn failed");

    nomos_dl_query_t dlq;
    memset(&dlq, 0, sizeof(dlq));
    dlq.clause_count = 1U;
    dlq.clauses[0]   = (nomos_dl_clause_t){.op = NOMOS_DL_TAG_EQ, .str_val = "DiskSuperblock"};
    uint32_t dl_hits = 0U;
    KASSERT(nomos_store_query(&g_store, &sys_root, 1U, &dlq, NULL, NULL, 4U, &dl_hits) == NOMOS_OK && dl_hits == 1U,
            "M3 Datalog query failed");
    uart_puts("[NOMOS] M3 stored BLAKE3 + Datalog + ^Package OK: spawned pid=");
    uart_put_u64(studio_pid);
    uart_puts("(studio)\n");

    /* M8: True Hardware `EL0` Userspace Isolation (`ASID=1` `TTBR0_EL1`) & Preemptive GICv2 Timer! */
    nomos_el0_vas_init(&g_el0_vas_app, 1U /* ASID 1 */, studio_pid);
    /* Map EL0 stack RW+XN, sealed DRON superblock RO+XN, and peer process Arena UNMAPPED (`0ULL`) */
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_app, el0_stack_arena, true, true, true, false), "el0 stack");
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_app, el0_ro_dron_arena, true, true, false, false), "el0 ro dron");
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_app, el0_peer_priv_arena, false, false, false, false),
            "el0 peer unmap");
    *(volatile uint64_t*)el0_peer_priv_arena = 0xCAFEBABE12345678ULL;

    nir_module_t el0_reader_nir;
    build_el0_arena_reader_nir(&el0_reader_nir);
    size_t el0_code_bytes = 0U;
    compilerd_mint_el0_code_arena(&el0_reader_nir, &g_el0_vas_app, el0_code_arena, &el0_code_bytes);

    /* 1. Valid EL0 execution: reads `:version 2027` at byte offset 120 of `^DiskSuperblock` + 2000 => 4027! */
    nomos_el0_result_t el0_ok =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena, el0_stack_arena, el0_ro_dron_arena, 120ULL);
    KASSERT(!el0_ok.faulted && el0_ok.return_val == 4027ULL, "EL0 valid NIR execution failed");

    /* 2. Cross-Process Arena Isolation: EL0 tries to read ungranted `el0_peer_priv_arena` -> EC=0x24 Translation Fault
     */
    nomos_el0_result_t el0_peer_fault =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena, el0_stack_arena, el0_peer_priv_arena, 0ULL);
    KASSERT(el0_peer_fault.faulted && el0_peer_fault.fault_ec == 0x24ULL &&
                el0_peer_fault.fault_far == el0_peer_priv_arena,
            "EL0 cross-process Arena Translation Fault not contained!");

    /* 3. EL0 -> EL1 Kernel Memory Protection: EL0 tries to read `&g_kernel` -> EC=0x24 Permission Fault */
    nomos_el0_result_t el0_kern_fault =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena, el0_stack_arena, (uint64_t)(uintptr_t)&g_kernel, 0ULL);
    KASSERT(el0_kern_fault.faulted && el0_kern_fault.fault_ec == 0x24ULL &&
                el0_kern_fault.fault_far == (uint64_t)(uintptr_t)&g_kernel,
            "EL0 -> EL1 kernel memory Permission Fault not contained!");

    /* 4. EL0 Privileged Instruction Trap: EL0 executes `mrs x0, CurrentEL` (+0x3FE0) -> EC=0x00/0x18 Undefined at EL0
     */
    nomos_el0_result_t el0_priv_fault =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena + 0x3FE0UL, el0_stack_arena, 0ULL, 0ULL);
    KASSERT(el0_priv_fault.faulted && (el0_priv_fault.fault_ec == 0x00ULL || el0_priv_fault.fault_ec == 0x18ULL),
            "EL0 privileged MRS CurrentEL trap not contained!");

    /* 5. Enable GICv2 + Generic Virtual Timer (`INTID 27` @ 250 Hz) & verify hardware preemptive multitasking! */
    nomos_arch_init_gic_timer(hz, 250U);
    g_preempt_enabled = true;
    uint32_t pth_a    = nomos_kthread_spawn(preempt_spinner_entry, (void*)(uintptr_t)1ULL);
    uint32_t pth_b    = nomos_kthread_spawn(preempt_spinner_entry, (void*)(uintptr_t)2ULL);
    while (!g_kthreads[pth_a].finished || !g_kthreads[pth_b].finished) {
        __asm__ volatile("wfi");
    }
    g_preempt_enabled = false;
    KASSERT(g_preempt_progress_a == 2U && g_preempt_progress_b == 2U && g_timer_irq_count >= 2ULL &&
                g_preempt_switch_count >= 2ULL,
            "GICv2 Timer IRQ preemptive scheduling failed!");
    uart_puts("[NOMOS] M8 EL0 Isolation (ASID=1, 3 faults contained) + GICv");
    uart_put_u64(g_gic_version);
    uart_puts(" Preemptive Timer IRQs (");
    uart_put_u64(g_timer_irq_count);
    uart_puts(") OK\n");

    /* M4 & M9: `nsh` Lisp-1 Shell + In-OS C23 & R7RS Scheme -> `.nir` -> `EL0` (`ASID=2`) Compilers! */
    nomos_el0_vas_init(&g_el0_vas_pkg, 2U /* ASID 2 */, nsh_pid);
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_pkg, el0_pkg_stack_arena, true, true, true, false), "pkg stack");
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_pkg, el0_pkg_heap_arena, true, true, true, false), "pkg heap");
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_pkg, el0_pkg_guard_arena, false, false, false, false), "pkg guard");
    g_el0_pkg_ctx = (kernel_el0_pkg_ctx_t){
        .vas         = &g_el0_vas_pkg,
        .code_arena  = el0_pkg_code_arena,
        .stack_arena = el0_pkg_stack_arena,
        .heap_arena  = el0_pkg_heap_arena,
    };

    nomos_nsh_init(&g_nsh, &g_kernel, &g_store, nsh_pid, sys_root);
    nomos_nsh_set_nir_executor(&g_nsh, kernel_nsh_exec_nir_el0, &g_el0_pkg_ctx);
    nomos_nsh_set_persister(&g_nsh, kernel_persist_store_and_bred, NULL);
    nsh_ref_t nsh_res = 0U;
    KASSERT(nomos_nsh_eval_line(&g_nsh, "ps | filter (fn (p) (> (:pid p) 1)) | count", &nsh_res) == NSH_OK,
            "M4 nsh pipeline failed");
    KASSERT(nomos_nsh_as_int(&g_nsh, nsh_res) == 6, "M4 nsh process count mismatch");

    if (!recovered_from_disk) {
        /* Cold Boot 1: Compile C23 & R7RS Scheme `.nir` `^Package`s into `stored`! */
        KASSERT(nomos_nsh_eval_line(&g_nsh,
                                    "compile-c 'fib-c23 \"long fib(long n) { long a = 0; long b = 1; "
                                    "for (long i = 0; i < n; i++) { long t = a + b; a = b; b = t; } return a; }\"",
                                    &nsh_res) == NSH_OK,
                "M9 compile-c fib-c23 failed");
        KASSERT(nomos_nsh_eval_line(&g_nsh,
                                    "compile-scm 'tri-scm \"(define (tri n) (let loop ((i 1) (acc 0)) "
                                    "(if (> i n) acc (loop (+ i 1) (+ acc i)))))\"",
                                    &nsh_res) == NSH_OK,
                "M9 compile-scm tri-scm failed");
        KASSERT(nomos_nsh_eval_line(&g_nsh,
                                    "compile-c 'arena-probe \"long probe(long* mem, long idx) { "
                                    "mem[idx] = 777; return mem[idx]; }\"",
                                    &nsh_res) == NSH_OK,
                "M9 compile-c arena-probe failed");
        KASSERT(nomos_nsh_eval_line(
                    &g_nsh, "compile-c 'persist-cube \"long cube(long x) { return x * x * x; }\"", &nsh_res) == NSH_OK,
                "M11 compile-c persist-cube failed");
    }

    /* Execute `.nir` `^Package`s directly by name in `nsh` (Lisp-1 auto-bound) AND via `run-el0` (`ASID=2`)! */
    KASSERT(nomos_nsh_eval_line(&g_nsh, "fib-c23 12 | add 6", &nsh_res) == NSH_OK &&
                nomos_nsh_as_int(&g_nsh, nsh_res) == 150,
            "M12 direct fib-c23 failed");
    KASSERT(nomos_nsh_eval_line(&g_nsh, "100 | tri-scm", &nsh_res) == NSH_OK &&
                nomos_nsh_as_int(&g_nsh, nsh_res) == 5050,
            "M12 direct tri-scm failed");
    KASSERT(nomos_nsh_eval_line(&g_nsh, "arena-probe 128", &nsh_res) == NSH_OK &&
                nomos_nsh_as_int(&g_nsh, nsh_res) == 777,
            "M9 run-el0 in-bounds manual memory failed");
    uint64_t faults_before = g_el0_contained_faults;
    KASSERT(nomos_nsh_eval_line(&g_nsh, "arena-probe 2048", &nsh_res) == NSH_ERR_EXEC &&
                g_el0_contained_faults == faults_before + 1ULL,
            "M9 run-el0 OOB manual memory fault not contained by ASID=2 MMU!");
    KASSERT(nomos_nsh_eval_line(&g_nsh, "persist-cube 9", &nsh_res) == NSH_OK &&
                nomos_nsh_as_int(&g_nsh, nsh_res) == 729,
            "M11 persist-cube failed!");
    sys_root = g_nsh.active_root_cap;

    if (recovered_from_disk) {
        uart_puts("[NOMOS] M11 Cross-Reboot Recovery OK: BLAKE3-verified ");
        uart_put_u64(recovered_obj_count);
        uart_puts(" objects, persist-cube(9) @ EL0 => 729\n");
    }
    uart_puts("[NOMOS] M4/M9 nsh + C23/Scheme->NIR @ EL0 (ASID=2) OK: fib-c23(12)+6=150, tri-scm(100)=5050\n");

    /* M7: Initialize any attached VirtIO-Input (keyboard / tablet / mouse) HID devices */
    uint32_t active_inputs = 0U;
    for (uint32_t i = 0U; i < input_dev_count; ++i) {
        nomos_cap_t in_dma_cap = NOMOS_CAP_INVALID;
        void*       in_dma_mem = NULL;
        if (nomos_sys_arena_create(&g_kernel, drv_pid, &in_dma_cap, &in_dma_mem) == NOMOS_OK &&
            nomos_virtio_input_init(
                &g_input_devs[active_inputs], input_mmios[i], input_vers[i], in_dma_mem, aot_notify)) {
            active_inputs++;
        }
    }

    /* Use full 2560x1600 Retina scanout for interactive GUI; fast 640x400 scanout in headless CI */
    uint32_t scan_w     = (active_inputs > 0U) ? NOMOS_DESKTOP_W : 640U;
    uint32_t scan_h     = (active_inputs > 0U) ? NOMOS_DESKTOP_H : 400U;
    int32_t  desk_scale = (scan_w >= 1600U) ? 2 : 1;
    nomos_hid_init(&g_hid, (int32_t)scan_w, (int32_t)scan_h);

    /* M5, M7, M10 & M12: Register 3 Windows (`nsh`, `Studio`, `Bred`) under 4-Workspace Tiling/Floating WM */
    uint32_t bred_pid = 0U;
    KASSERT(nomos_sys_spawn(&g_kernel, init_pid, "bred", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &bred_pid, NULL, NULL) ==
                NOMOS_OK,
            "spawn bred");

    nomos_compositor_init(&g_compositor, &g_kernel, comp_pid);
    nomos_compositor_set_scale(&g_compositor, desk_scale);
    nomos_compositor_enable_wm(&g_compositor, (int32_t)scan_w, (int32_t)scan_h, NOMOS_WM_TILED);
    g_compositor.split_x_permille = 580;
    g_compositor.split_y_permille = 460;

    /* Window 1: `Nomos Shell (nsh)` -> slot 1 (Workspaces `1:Split` + `2:Shell` fullscreen) */
    nomos_cap_t nsh_ui_w      = NOMOS_CAP_INVALID;
    nomos_cap_t nsh_ui_r_app  = NOMOS_CAP_INVALID;
    nomos_cap_t nsh_ui_r_comp = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_slot_create(&g_kernel, nsh_pid, &nsh_ui_w, &nsh_ui_r_app) == NOMOS_OK, "nsh ui slot");
    KASSERT(nomos_sys_slot_share_reader(&g_kernel, nsh_pid, nsh_ui_r_app, comp_pid, &nsh_ui_r_comp) == NOMOS_OK,
            "nsh ui share");
    nomos_cap_t nsh_ev_send = NOMOS_CAP_INVALID;
    nomos_cap_t nsh_ev_b    = NOMOS_CAP_INVALID;
    nomos_cap_t nsh_ev_recv = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_chan_create(&g_kernel, comp_pid, 8U, &nsh_ev_send, &nsh_ev_b) == NOMOS_OK, "nsh ev ch");
    KASSERT(nomos_sys_chan_grant_ep(&g_kernel, comp_pid, nsh_ev_b, nsh_pid, &nsh_ev_recv) == NOMOS_OK, "nsh ev grant");
    KASSERT(nomos_compositor_register_window(&g_compositor, nsh_pid, nsh_ui_r_comp, nsh_ev_send, NULL, NULL) ==
                NOMOS_OK,
            "reg nsh win");
    const uint32_t nsh_win_slot = 1U;
    (void)nomos_compositor_set_window_workspaces(&g_compositor, nsh_win_slot, (uint8_t)((1U << 0) | (1U << 1)));
    (void)nomos_compositor_set_window_pos(&g_compositor, nsh_win_slot, 18 * desk_scale, 36 * desk_scale);
    (void)nomos_compositor_set_window_size(&g_compositor, nsh_win_slot, 690 * desk_scale, 340 * desk_scale);
    nomos_ui_client_init(&g_nsh_ui, &g_kernel, nsh_pid, nsh_ui_w, nsh_ev_recv);
    nomos_ui_set_scale(&g_nsh_ui, desk_scale);

    /* Window 2: `Signal Studio + EL0 Supervisor` -> slot 2 (Workspaces `1:Split` + `4:Studio` fullscreen) */
    nomos_cap_t ui_w      = NOMOS_CAP_INVALID;
    nomos_cap_t ui_r_app  = NOMOS_CAP_INVALID;
    nomos_cap_t ui_r_comp = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_slot_create(&g_kernel, studio_pid, &ui_w, &ui_r_app) == NOMOS_OK, "ui slot");
    KASSERT(nomos_sys_slot_share_reader(&g_kernel, studio_pid, ui_r_app, comp_pid, &ui_r_comp) == NOMOS_OK,
            "ui share");

    nomos_cap_t ev_send = NOMOS_CAP_INVALID;
    nomos_cap_t ev_b    = NOMOS_CAP_INVALID;
    nomos_cap_t ev_recv = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_chan_create(&g_kernel, comp_pid, 8U, &ev_send, &ev_b) == NOMOS_OK, "ev ch");
    KASSERT(nomos_sys_chan_grant_ep(&g_kernel, comp_pid, ev_b, studio_pid, &ev_recv) == NOMOS_OK, "ev grant");

    nomos_ui_cap_t ui_inspect_cap = 0ULL;
    nomos_ui_cap_t ui_act_cap     = 0ULL;
    KASSERT(nomos_compositor_register_window(
                &g_compositor, studio_pid, ui_r_comp, ev_send, &ui_inspect_cap, &ui_act_cap) == NOMOS_OK,
            "reg studio win");
    const uint32_t studio_win_slot = 2U;
    (void)nomos_compositor_set_window_workspaces(&g_compositor, studio_win_slot, (uint8_t)((1U << 0) | (1U << 3)));
    (void)nomos_compositor_set_window_pos(&g_compositor, studio_win_slot, 770 * desk_scale, 36 * desk_scale);
    (void)nomos_compositor_set_window_size(&g_compositor, studio_win_slot, 490 * desk_scale, 740 * desk_scale);

    nomos_ui_client_init(&g_studio_ui, &g_kernel, studio_pid, ui_w, ev_recv);
    nomos_ui_set_scale(&g_studio_ui, desk_scale);
    int64_t gain_db   = -12;
    int64_t cutoff_hz = 2400;

    int32_t st_x = 0, st_y = 0, st_w = 480 * desk_scale, st_h = 740 * desk_scale;
    (void)nomos_compositor_get_window_rect(&g_compositor, studio_win_slot, &st_x, &st_y, &st_w, &st_h, NULL);
    nomos_ui_begin(&g_studio_ui, "Signal Studio + EL0 Supervisor", st_x, st_y, st_w, st_h);
    (void)nomos_ui_canvas_spirv(&g_studio_ui,
                                ":viz",
                                st_w - 16 * desk_scale,
                                80 * desk_scale,
                                SPIRV_STUDIO_SPECTRUM,
                                sizeof(SPIRV_STUDIO_SPECTRUM) / 4U,
                                0xFF15243BU);
    (void)nomos_ui_slider(&g_studio_ui, ":gain", "Gain (dB)", &gain_db, -60, 6);
    (void)nomos_ui_slider(&g_studio_ui, ":cutoff", "Cutoff (Hz)", &cutoff_hz, 200, 8000);
    KASSERT(nomos_ui_end(&g_studio_ui, NULL) == NOMOS_OK, "ui end 1");

    /* AI Agent inspects `^UiFrame` and dispatches `:set-value -3` intent */
    const void* agent_uiframe = NULL;
    KASSERT(nomos_compositor_inspect(&g_compositor, ui_inspect_cap, &agent_uiframe, NULL) == NOMOS_OK,
            "agent inspect");
    nomos_cap_t intent_cap = NOMOS_CAP_INVALID;
    void*       intent_mem = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, agent_pid, &intent_cap, &intent_mem) == NOMOS_OK, "intent arena");
    static const char INTENT_TXT[] = "^UiIntent {:target :gain :op :set-value :value -3}";
    KASSERT(ndron_parse_text(INTENT_TXT, sizeof(INTENT_TXT) - 1U, intent_mem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK,
            "intent parse");
    KASSERT(nomos_compositor_act(&g_compositor, agent_pid, ui_act_cap, intent_cap) == NOMOS_OK, "agent act");

    nomos_ui_begin(&g_studio_ui, "Signal Studio + EL0 Supervisor", st_x, st_y, st_w, st_h);
    (void)nomos_ui_canvas_spirv(&g_studio_ui,
                                ":viz",
                                st_w - 16 * desk_scale,
                                80 * desk_scale,
                                SPIRV_STUDIO_SPECTRUM,
                                sizeof(SPIRV_STUDIO_SPECTRUM) / 4U,
                                0xFF15243BU);
    bool slider_updated = nomos_ui_slider(&g_studio_ui, ":gain", "Gain (dB)", &gain_db, -60, 6);
    (void)nomos_ui_slider(&g_studio_ui, ":cutoff", "Cutoff (Hz)", &cutoff_hz, 200, 8000);
    KASSERT(slider_updated && gain_db == -3, "AI agent UiAct slider update failed");
    KASSERT(nomos_ui_end(&g_studio_ui, NULL) == NOMOS_OK, "ui end 2");

    /* Window 3: `Bred Code Editor` -> slot 3 (Workspaces `1:Split` + `3:Bred` fullscreen) */
    nomos_cap_t bred_ui_w      = NOMOS_CAP_INVALID;
    nomos_cap_t bred_ui_r_app  = NOMOS_CAP_INVALID;
    nomos_cap_t bred_ui_r_comp = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_slot_create(&g_kernel, bred_pid, &bred_ui_w, &bred_ui_r_app) == NOMOS_OK, "bred ui slot");
    KASSERT(nomos_sys_slot_share_reader(&g_kernel, bred_pid, bred_ui_r_app, comp_pid, &bred_ui_r_comp) == NOMOS_OK,
            "bred ui share");
    nomos_cap_t bred_ev_send = NOMOS_CAP_INVALID;
    nomos_cap_t bred_ev_b    = NOMOS_CAP_INVALID;
    nomos_cap_t bred_ev_recv = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_chan_create(&g_kernel, comp_pid, 8U, &bred_ev_send, &bred_ev_b) == NOMOS_OK, "bred ev ch");
    KASSERT(nomos_sys_chan_grant_ep(&g_kernel, comp_pid, bred_ev_b, bred_pid, &bred_ev_recv) == NOMOS_OK,
            "bred ev grant");
    KASSERT(nomos_compositor_register_window(&g_compositor, bred_pid, bred_ui_r_comp, bred_ev_send, NULL, NULL) ==
                NOMOS_OK,
            "reg bred win");
    const uint32_t bred_win_slot = 3U;
    (void)nomos_compositor_set_window_workspaces(&g_compositor, bred_win_slot, (uint8_t)((1U << 0) | (1U << 2)));
    (void)nomos_compositor_set_window_pos(&g_compositor, bred_win_slot, 48 * desk_scale, 356 * desk_scale);
    (void)nomos_compositor_set_window_size(&g_compositor, bred_win_slot, 710 * desk_scale, 420 * desk_scale);
    nomos_ui_client_init(&g_bred_ui, &g_kernel, bred_pid, bred_ui_w, bred_ev_recv);
    nomos_ui_set_scale(&g_bred_ui, desk_scale);

    nomos_cap_t bred_buf_w      = NOMOS_CAP_INVALID;
    nomos_cap_t bred_buf_r_app  = NOMOS_CAP_INVALID;
    nomos_cap_t bred_buf_r_comp = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_slot_create(&g_kernel, bred_pid, &bred_buf_w, &bred_buf_r_app) == NOMOS_OK, "bred buf slot");
    KASSERT(nomos_sys_slot_share_reader(&g_kernel, bred_pid, bred_buf_r_app, comp_pid, &bred_buf_r_comp) == NOMOS_OK,
            "bred buf share");

    nomos_bred_init(&g_bred, "bred_live.c", NOMOS_BRED_LANG_C23);
    g_bred.visible_rows = 14U;
    bool restored_bred  = false;
    if (recovered_from_disk) {
        nomos_dl_query_t tbq;
        memset(&tbq, 0, sizeof(tbq));
        tbq.clause_count  = 1U;
        tbq.clauses[0].op = NOMOS_DL_TAG_EQ;
        memcpy(tbq.clauses[0].str_val, "TextBuffer", 11U);
        const void* tb_arenas[8];
        uint32_t    tb_hits = 0U;
        if (nomos_store_query(&g_store, &g_nsh.active_root_cap, 1U, &tbq, NULL, tb_arenas, 8U, &tb_hits) == NOMOS_OK &&
            tb_hits > 0U) {
            uint32_t last_tb = (tb_hits <= 8U ? tb_hits : 8U) - 1U;
            if (nomos_bred_load_dron(&g_bred, tb_arenas[last_tb], NDRON_ARENA_QUANTUM) == NOMOS_OK) {
                g_bred.visible_rows = 14U;
                restored_bred       = true;
            }
        }
    }
    if (!restored_bred) {
        nomos_bred_set_text(&g_bred, BRED_C23_TEMPLATE);
        nomos_bred_set_cursor(&g_bred, 2U, 13U);
    }
    KASSERT(nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL) == NOMOS_OK, "bred publish");

    /* Seed initial nsh scrollback banner BEFORE compiling Bred so `[EL0 OK] ... | Run in nsh:` appears below banner */
    term_println("Nomos Lisp-1 Shell (nsh) - Workspaces 1..4 (Top Bar / F1..F4) | Drag Splitters to Resize");
    term_println("  fib-c23 12  |  persist-cube 9  |  bred_live 12  |  query-tag 'Package  |  help");
    term_println("------------------------------------------------------------------------------------");
    if (recovered_from_disk) {
        term_println("[boot] M11 Cross-Reboot Recovery: BLAKE3-verified store & Bred buffer from virtio-blk!");
    } else {
        term_println("[boot] M11 Checkpoint: formatted & persisted BLAKE3 store to virtio-blk!");
    }

    int64_t bred_arg_x0   = 12;
    int64_t bred_boot_ret = 0;
    char    bred_status[144];
    bred_status[0] = '\0';
    KASSERT(compile_and_run_bred_el0(bred_arg_x0, &bred_boot_ret, bred_status, sizeof(bred_status)),
            "M10 Bred live -> NIR -> EL0 compile/run failed!");
    if (!restored_bred) {
        KASSERT(bred_boot_ret == 144, "M10 Bred default template result mismatch");
    }

    if (!recovered_from_disk && blk_mmio != 0UL) {
        KASSERT(nomos_nsh_eval_line(&g_nsh, "save-store", &nsh_res) == NSH_OK &&
                    nomos_nsh_as_int(&g_nsh, nsh_res) >= 8,
                "M11 virtio-blk store checkpoint failed!");
        uart_puts("[NOMOS] M11 virtio-blk Checkpoint OK: persisted ");
        uart_put_u64(g_store.obj_count);
        uart_puts(" objects (");
        uart_put_u64((uint64_t)nomos_nsh_as_int(&g_nsh, nsh_res));
        uart_puts(" sectors) to disk\n");
    }

    static const char BRED_BTN_ID_BUF[4][12]  = {":b-run", ":b-c23", ":b-scm", ":b-undo"};
    static const char BRED_BTN_LBL_BUF[4][24] = {
        "Compile & Save @ EL0", "C23 Template", "Scheme Template", "Undo (Ctrl+Z)"};
    const char* bred_btn_ids[4];
    const char* bred_btn_labels[4];
    for (uint32_t b = 0U; b < 4U; ++b) {
        bred_btn_ids[b]    = BRED_BTN_ID_BUF[b];
        bred_btn_labels[b] = BRED_BTN_LBL_BUF[b];
    }

    int32_t br_x = 0, br_y = 0, br_w = 700 * desk_scale, br_h = 400 * desk_scale;
    (void)nomos_compositor_get_window_rect(&g_compositor, bred_win_slot, &br_x, &br_y, &br_w, &br_h, NULL);
    int32_t init_ed_h = (br_h - 120 * desk_scale) > (56 * desk_scale) ? (br_h - 120 * desk_scale) : (56 * desk_scale);
    nomos_ui_begin(&g_bred_ui, "Bred Live NIR IDE - ^TextBuffer -> EL0", br_x, br_y, br_w, br_h);
    (void)nomos_ui_button_row(&g_bred_ui, 4U, bred_btn_ids, bred_btn_labels, NULL);
    (void)nomos_ui_slider(&g_bred_ui, ":b-arg", "EL0 Arg x0", &bred_arg_x0, 0, 40);
    (void)nomos_ui_text_editor_ex(&g_bred_ui, ":editor", nomos_cap_slot(bred_buf_r_comp), init_ed_h, NULL, NULL);
    nomos_ui_label(&g_bred_ui, ":b-stat", bred_status, 0xFF4C8DFFU);
    KASSERT(nomos_ui_end(&g_bred_ui, NULL) == NOMOS_OK, "bred ui end");

    static const char NSH_BTN_ID_BUF[5][12]  = {":q-ps", ":q-fib", ":q-save", ":q-pkgs", ":q-clear"};
    static const char NSH_BTN_LBL_BUF[5][14] = {"ps", "fib-c23 12", "save-store", "packages", "clear"};
    const char*       nsh_btn_ids[5];
    const char*       nsh_btn_labels[5];
    for (uint32_t b = 0U; b < 5U; ++b) {
        nsh_btn_ids[b]    = NSH_BTN_ID_BUF[b];
        nsh_btn_labels[b] = NSH_BTN_LBL_BUF[b];
    }
    render_nsh_ui_frame(nsh_win_slot, nsh_btn_ids, nsh_btn_labels, NULL, "", 0U, true, 0xFF4C8DFFU);
    KASSERT(nomos_ui_end(&g_nsh_ui, NULL) == NOMOS_OK, "nsh ui end");
    (void)nomos_compositor_bring_to_front(&g_compositor, nsh_win_slot);

    uint32_t drawn_widgets = 0U;
    KASSERT(nomos_compositor_render_desktop(&g_compositor,
                                            NOMOS_THEME_MIDNIGHT,
                                            "NOMOS v0.6",
                                            "Procs: 7  |  60 Hz  |  EL0 + AI Bus: Ready",
                                            g_hid.cursor_x,
                                            g_hid.cursor_y,
                                            false,
                                            0U,
                                            g_desktop_fb,
                                            scan_w,
                                            scan_h,
                                            &drawn_widgets) == NOMOS_OK &&
                drawn_widgets > 4U,
            "compositor desktop render failed");

    nomos_cap_t gpu_dma_cap   = NOMOS_CAP_INVALID;
    void*       gpu_dma_arena = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, drv_pid, &gpu_dma_cap, &gpu_dma_arena) == NOMOS_OK, "gpu dma");
    if (gpu_mmio != 0UL) {
        KASSERT(nomos_virtio_gpu_init(
                    &g_gpu_dev, gpu_mmio, gpu_ver, gpu_dma_arena, g_desktop_fb, scan_w, scan_h, aot_notify),
                "virtio-gpu 2D scanout init failed");
    }
    uart_puts("[NOMOS] M5 Compositor + SPIR-V + AI Bus + virtio-gpu 2D Scanout OK\n");

    /* M6: Capability-Scoped Networking (`netd`) + Cross-ISA `x86_64` AOT */
    nomos_netd_init(&g_netd);
    nomos_net_cap_t net_cap = 0ULL;
    KASSERT(
        nomos_netd_mint_root(
            &g_netd, nomos_ipv4_pack(10, 42, 0, 0), 16U, 443U, 443U, NOMOS_PROTO_HTTPS, "exokomodo.com", &net_cap) ==
            NOMOS_OK,
        "netd mint");
    nomos_cap_t net_req_cap = NOMOS_CAP_INVALID;
    void*       net_req_mem = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, studio_pid, &net_req_cap, &net_req_mem) == NOMOS_OK, "net req");
    static const char NET_REQ[] = "^NetConnect {:host \"api.exokomodo.com\" :ip (10 42 1 9) :port 443 :proto :https}";
    KASSERT(ndron_parse_text(NET_REQ, sizeof(NET_REQ) - 1U, net_req_mem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK,
            "net parse");
    KASSERT(nomos_netd_authorize_dron(&g_netd, net_cap, net_req_mem) == NOMOS_OK, "netd authorize failed");
    (void)nomos_sys_cap_drop(&g_kernel, studio_pid, net_req_cap);
    uart_puts("[NOMOS] M6 netd CIDR/Domain Capability + NIR->x86_64 Cross-AOT (");
    uart_put_u64(x64_probe_bytes);
    uart_puts("B) OK\n");

    uint64_t elapsed_ticks = nomos_arch_timer_ticks() - t0;
    uart_puts("[NOMOS] SELF-TEST PASS: M0-M11 Full OS Stack Verified (");
    uart_put_u64(elapsed_ticks);
    uart_puts(" ticks)\n");

    /* Headless CI boot (no VirtIO-Input HID devices attached): clean PSCI poweroff */
    if (active_inputs == 0U || !g_gpu_dev.initialized) {
        uart_puts("[NOMOS] BOOT OK — Powering off cleanly via PSCI SYSTEM_OFF.\n");
        uart_puts("============================================================\n");
        psci_system_off();
    }

    /* Interactive 2560x1600 Retina Graphical Desktop Session (`make run`) */
    uart_puts("[NOMOS] M7/M8 Interactive Retina Desktop Active (2560x1600 @ 60Hz, ");
    uart_put_u64(active_inputs);
    uart_puts(" VirtIO-HID devices + EL0 Supervisor)\n");
    uart_puts("============================================================\n");
    uart_puts("nsh> ");

    nomos_theme_id_t active_theme  = NOMOS_THEME_MIDNIGHT;
    uint32_t         worker_seq    = 1U;
    uint32_t         agent_seq     = 0U;
    uint32_t         frame_counter = 1U;
    uint64_t         frame_ticks   = hz / 60ULL;
    if (frame_ticks == 0ULL) {
        frame_ticks = 100000ULL;
    }
    uint64_t next_frame_due = nomos_arch_timer_ticks() + frame_ticks;

    char store_badge[64];
    store_badge[0] = '\0';
    k_append_str(store_badge, sizeof(store_badge), "Store: @blake3/");
    k_append_str(store_badge, sizeof(store_badge), sb_hex);

    char agent_status[64];
    agent_status[0] = '\0';
    k_append_str(agent_status, sizeof(agent_status), "AI Bus: UiAct :gain -> -3 dB");

    for (;;) {
        nomos_hid_begin_frame(&g_hid);
        bool saw_pointer = false;

        for (uint32_t d = 0U; d < active_inputs; ++d) {
            virtio_input_event_t ev;
            while (nomos_virtio_input_poll(&g_input_devs[d], &ev)) {
                nomos_hid_process_event(&g_hid, &ev);
                if (ev.type == NOMOS_EV_ABS || ev.type == NOMOS_EV_REL ||
                    (ev.type == NOMOS_EV_KEY && ev.code == NOMOS_BTN_LEFT)) {
                    saw_pointer = true;
                }
            }
        }

        char uch = '\0';
        while (uart_try_getc(&uch)) {
            nomos_hid_push_char(&g_hid, uch);
        }

        if (saw_pointer || g_hid.left_down || g_hid.left_just_pressed) {
            (void)nomos_compositor_pointer_event(
                &g_compositor, g_hid.cursor_x, g_hid.cursor_y, g_hid.left_down, g_hid.left_just_pressed, NULL);
        }

        char kch       = '\0';
        bool bred_edit = false;
        while (nomos_hid_pop_char(&g_hid, &kch)) {
            uint8_t uk = (uint8_t)kch;
            /* Global Workspace (`F1..F4` / `Ctrl+1..4`) & Tiling/Float (`F5` / `Ctrl+\`) Hotkeys */
            if (uk >= NOMOS_HID_KEY_WS1 && uk <= NOMOS_HID_KEY_WS4) {
                (void)nomos_compositor_switch_workspace(&g_compositor, (uint32_t)(uk - NOMOS_HID_KEY_WS1));
                continue;
            }
            if (uk == NOMOS_HID_KEY_WM_TOGGLE) {
                nomos_compositor_toggle_wm_mode(&g_compositor);
                continue;
            }

            if (g_compositor.focused_slot == bred_win_slot) {
                if (nomos_bred_handle_key(&g_bred, kch)) {
                    bred_edit = true;
                }
                continue;
            }
            if (kch == '\b' || uk == NOMOS_HID_KEY_DEL_FWD) {
                if (g_cmd_len > 0U) {
                    g_cmd_len--;
                    g_cmd_buf[g_cmd_len] = '\0';
                    uart_puts("\b \b");
                }
            } else if (kch == '\n') {
                uart_putc('\n');
                g_cmd_buf[g_cmd_len] = '\0';
                exec_interactive_nsh_command(g_cmd_buf,
                                             agent_pid,
                                             ui_inspect_cap,
                                             ui_act_cap,
                                             el0_code_arena,
                                             el0_stack_arena,
                                             el0_ro_dron_arena,
                                             el0_peer_priv_arena,
                                             &active_theme,
                                             &agent_seq,
                                             agent_status,
                                             sizeof(agent_status));
                g_cmd_len    = 0U;
                g_cmd_buf[0] = '\0';
                uart_puts("nsh> ");
            } else if (uk >= 0x20U && uk <= 0x7EU && g_cmd_len + 1U < sizeof(g_cmd_buf)) {
                g_cmd_buf[g_cmd_len++] = kch;
                g_cmd_buf[g_cmd_len]   = '\0';
                uart_putc(kch);
            }
        }
        if (bred_edit) {
            (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
        }

        uint64_t now = nomos_arch_timer_ticks();
        if (now < next_frame_due) {
            for (volatile uint32_t pause = 0U; pause < 4000U; ++pause) {
                __asm__ volatile("yield");
            }
            continue;
        }
        next_frame_due = now + frame_ticks;
        frame_counter++;

        /* 1. Immediate-mode tick for Window 1: `Nomos Shell (nsh)` (dynamic reflow + strict clipping) */
        nomos_ui_theme_t th          = nomos_ui_get_theme(active_theme);
        int32_t          nsh_btn_idx = -1;
        render_nsh_ui_frame(nsh_win_slot,
                            nsh_btn_ids,
                            nsh_btn_labels,
                            &nsh_btn_idx,
                            g_cmd_buf,
                            g_cmd_len,
                            ((frame_counter / 20U) & 1U) == 0U,
                            th.accent);
        if (nsh_btn_idx >= 0) {
            const char* quick_cmd = NULL;
            if (nsh_btn_idx == 0) {
                quick_cmd = "ps";
            } else if (nsh_btn_idx == 1) {
                quick_cmd = "fib-c23 12";
            } else if (nsh_btn_idx == 2) {
                quick_cmd = "save-store";
            } else if (nsh_btn_idx == 3) {
                quick_cmd = "query-tag 'Package";
            } else if (nsh_btn_idx == 4) {
                quick_cmd = "clear";
            }
            if (quick_cmd != NULL) {
                exec_interactive_nsh_command(quick_cmd,
                                             agent_pid,
                                             ui_inspect_cap,
                                             ui_act_cap,
                                             el0_code_arena,
                                             el0_stack_arena,
                                             el0_ro_dron_arena,
                                             el0_peer_priv_arena,
                                             &active_theme,
                                             &agent_seq,
                                             agent_status,
                                             sizeof(agent_status));
            }
        }
        (void)nomos_ui_end(&g_nsh_ui, NULL);

        /* 2. Immediate-mode tick for Window 3: `Bred Live NIR IDE` (dynamic height & visible_rows reflow) */
        int32_t  bred_btn_idx = -1;
        uint32_t clk_ln       = 0U;
        uint32_t clk_col      = 0U;
        int32_t  bx = 96, by = 686, bw = 1440, bh = 882;
        (void)nomos_compositor_get_window_rect(&g_compositor, bred_win_slot, &bx, &by, &bw, &bh, NULL);
        int32_t  ed_h     = (bh - 120 * desk_scale) > (56 * desk_scale) ? (bh - 120 * desk_scale) : (56 * desk_scale);
        uint32_t ed_vrows = (uint32_t)((ed_h - 10 * desk_scale) / (19 * desk_scale));
        ed_vrows          = ed_vrows > 2U ? ed_vrows : 2U;
        if (g_bred.visible_rows != ed_vrows) {
            g_bred.visible_rows = ed_vrows;
            (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
        }

        nomos_ui_begin(&g_bred_ui, "Bred Live NIR IDE - ^TextBuffer -> EL0", bx, by, bw, bh);
        if (nomos_ui_button_row(&g_bred_ui, 4U, bred_btn_ids, bred_btn_labels, &bred_btn_idx)) {
            if (bred_btn_idx == 0) {
                if (compile_and_run_bred_el0(bred_arg_x0, NULL, bred_status, sizeof(bred_status))) {
                    uint32_t secs = 0U;
                    if (kernel_persist_store_and_bred(NULL, &secs)) {
                        k_append_str(bred_status, sizeof(bred_status), " [Saved]");
                    }
                }
            } else if (bred_btn_idx == 1) {
                nomos_bred_init(&g_bred, "bred_live.c", NOMOS_BRED_LANG_C23);
                g_bred.visible_rows = ed_vrows;
                nomos_bred_set_text(&g_bred, BRED_C23_TEMPLATE);
                (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
            } else if (bred_btn_idx == 2) {
                nomos_bred_init(&g_bred, "bred_live.scm", NOMOS_BRED_LANG_SCHEME);
                g_bred.visible_rows = ed_vrows;
                nomos_bred_set_text(&g_bred, BRED_SCM_TEMPLATE);
                (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
            } else if (bred_btn_idx == 3) {
                if (nomos_bred_undo(&g_bred)) {
                    (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
                }
            }
        }
        (void)nomos_ui_slider(&g_bred_ui, ":b-arg", "EL0 Arg x0", &bred_arg_x0, 0, 40);
        if (nomos_ui_text_editor_ex(&g_bred_ui, ":editor", nomos_cap_slot(bred_buf_r_comp), ed_h, &clk_ln, &clk_col)) {
            nomos_bred_set_cursor(&g_bred, clk_ln, clk_col);
            (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
        }
        nomos_ui_label(&g_bred_ui, ":b-stat", bred_status, th.accent);
        (void)nomos_ui_end(&g_bred_ui, NULL);

        /* 3. Immediate-mode tick for Window 2: `Signal Studio + EL0 Supervisor` (dynamic width/height reflow) */
        char el0_badge[80];
        el0_badge[0] = '\0';
        k_append_str(el0_badge, sizeof(el0_badge), "EL0 ASID=1 Contained Faults: ");
        k_append_i64(el0_badge, sizeof(el0_badge), (int64_t)g_el0_contained_faults);

        char irq_badge[80];
        irq_badge[0] = '\0';
        k_append_str(irq_badge, sizeof(irq_badge), "GICv");
        k_append_i64(irq_badge, sizeof(irq_badge), (int64_t)g_gic_version);
        k_append_str(irq_badge, sizeof(irq_badge), " Timer IRQs (250 Hz): ");
        k_append_i64(irq_badge, sizeof(irq_badge), (int64_t)g_timer_irq_count);

        int32_t sx = 1580, sy = 76, sw = 952, sh_px = 1492;
        (void)nomos_compositor_get_window_rect(&g_compositor, studio_win_slot, &sx, &sy, &sw, &sh_px, NULL);
        int32_t canvas_w = (sw > 32 * desk_scale) ? (sw - 16 * desk_scale) : (32 * desk_scale);
        int32_t canvas_h = sh_px - 364 * desk_scale;
        if (canvas_h > 150 * desk_scale) {
            canvas_h = 150 * desk_scale;
        }
        if (canvas_h < 44 * desk_scale) {
            canvas_h = 44 * desk_scale;
        }

        nomos_ui_begin(&g_studio_ui, "Signal Studio + EL0 Supervisor", sx, sy, sw, sh_px);
        (void)nomos_ui_canvas_spirv(&g_studio_ui,
                                    ":viz",
                                    canvas_w,
                                    canvas_h,
                                    SPIRV_STUDIO_SPECTRUM,
                                    sizeof(SPIRV_STUDIO_SPECTRUM) / 4U,
                                    0xFF15243BU);
        (void)nomos_ui_slider(&g_studio_ui, ":gain", "Gain (dB)", &gain_db, -60, 6);
        (void)nomos_ui_slider(&g_studio_ui, ":cutoff", "Cutoff (Hz)", &cutoff_hz, 200, 8000);
        nomos_ui_label(&g_studio_ui, ":st-oid", store_badge, 0U);
        nomos_ui_label(&g_studio_ui, ":st-el0", el0_badge, th.accent);
        nomos_ui_label(&g_studio_ui, ":st-irq", irq_badge, 0U);
        nomos_ui_label(&g_studio_ui, ":st-net", "Net Cap: 10.42.0.0/16 :443 https", 0U);
        nomos_ui_label(&g_studio_ui, ":st-ai", agent_status, th.accent);

        if (nomos_ui_button(&g_studio_ui, ":btn-ai", "AI Agent: Auto-Tune UI")) {
            ai_agent_auto_tune_studio(
                agent_pid, ui_inspect_cap, ui_act_cap, &agent_seq, agent_status, sizeof(agent_status));
        }
        if (nomos_ui_button(&g_studio_ui, ":btn-el0", "Run EL0 NIR Sandbox + Trap Test")) {
            run_el0_live_sandbox_demo(el0_code_arena, el0_stack_arena, el0_ro_dron_arena, el0_peer_priv_arena);
        }
        if (nomos_ui_button(&g_studio_ui, ":btn-theme", "Switch Desktop Theme")) {
            active_theme = (nomos_theme_id_t)(((uint32_t)active_theme + 1U) % 3U);
            term_println("[compositor] Switched OS theme");
        }
        if (nomos_ui_button(&g_studio_ui, ":btn-spawn", "Spawn Isolated Process")) {
            char wname[24];
            wname[0] = '\0';
            k_append_str(wname, sizeof(wname), "worker-");
            k_append_i64(wname, sizeof(wname), (int64_t)worker_seq++);
            uint32_t wpid = 0U;
            if (nomos_sys_spawn(&g_kernel, init_pid, wname, NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &wpid, NULL, NULL) ==
                NOMOS_OK) {
                char sp_msg[64];
                sp_msg[0] = '\0';
                k_append_str(sp_msg, sizeof(sp_msg), "[kernel] Spawned ");
                k_append_str(sp_msg, sizeof(sp_msg), wname);
                k_append_str(sp_msg, sizeof(sp_msg), " (pid=");
                k_append_i64(sp_msg, sizeof(sp_msg), (int64_t)wpid);
                k_append_str(sp_msg, sizeof(sp_msg), ")");
                term_println(sp_msg);
            } else {
                term_println("[kernel] Process table full (max 32)");
            }
        }
        if (nomos_ui_button(&g_studio_ui, ":btn-off", "Power Off Nomos")) {
            uart_puts("\n[NOMOS] Power Off clicked in GUI — shutting down via PSCI.\n");
            psci_system_off();
        }
        (void)nomos_ui_end(&g_studio_ui, NULL);

        /* 3. Composite 2560x1600 Retina desktop & flush to VirtIO-GPU scanout */
        static const char THEME_NAMES[3][12] = {"Midnight", "Paper", "Contrast"};
        char              right_bar[96];
        right_bar[0] = '\0';
        k_append_str(right_bar, sizeof(right_bar), "Procs: ");
        k_append_i64(right_bar, sizeof(right_bar), (int64_t)count_active_procs());
        k_append_str(right_bar, sizeof(right_bar), "  |  IRQs: ");
        k_append_i64(right_bar, sizeof(right_bar), (int64_t)g_timer_irq_count);
        k_append_str(right_bar, sizeof(right_bar), "  |  Theme: ");
        k_append_str(right_bar, sizeof(right_bar), THEME_NAMES[(uint32_t)active_theme % 3U]);

        uint32_t anim_phase = frame_counter + (uint32_t)(gain_db + 60);
        (void)nomos_compositor_render_desktop(&g_compositor,
                                              active_theme,
                                              "NOMOS v0.6",
                                              right_bar,
                                              g_hid.cursor_x,
                                              g_hid.cursor_y,
                                              g_hid.left_down,
                                              anim_phase,
                                              g_desktop_fb,
                                              NOMOS_DESKTOP_W,
                                              NOMOS_DESKTOP_H,
                                              NULL);
        (void)nomos_virtio_gpu_flush(&g_gpu_dev, 0U, 0U, NOMOS_DESKTOP_W, NOMOS_DESKTOP_H);
    }
}
