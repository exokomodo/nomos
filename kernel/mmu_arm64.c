#include "mmu_arm64.h"

#include "kstring.h"
#include "kthread.h"
#include "trap_gic_arm64.h"
#include "uart_pl011.h"

/* Kernel supervisor page tables (ASID 0) covering 0x0000_0000 .. 0x7FFF_FFFF */
static uint64_t  g_mmu_l1[512] __attribute__((aligned(4096)));
static uint64_t  g_mmu_l2_ram[512] __attribute__((aligned(4096)));
static uint64_t  g_mmu_l3_fine[512] __attribute__((aligned(4096)));
static uintptr_t g_fine_l2_base  = 0U;
static uint32_t  g_fine_l2_index = 0U;

void dcache_clean_inval_range(const void* start, size_t len) {
    uintptr_t p   = (uintptr_t)start & ~63UL;
    uintptr_t end = (uintptr_t)start + len;
    for (; p < end; p += 64UL) {
        __asm__ volatile("dc civac, %0" : : "r"(p) : "memory");
    }
    __asm__ volatile("dsb ish" : : : "memory");
}

void nomos_arch_restore_kernel_ttbr0(void) {
    __asm__ volatile("msr ttbr0_el1, %0; isb" : : "r"((uint64_t)(uintptr_t)g_mmu_l1) : "memory");
}

bool nomos_arch_init_vectors_and_mmu(
    uintptr_t fine_region_addr, const void* bss_lo, const void* bss_hi, const void* stack_lo, size_t stack_bytes) {
    nomos_kthread_init_boot_thread();
    __asm__ volatile("msr cntv_ctl_el0, %0; msr cntp_ctl_el0, %0" : : "r"(0ULL));
    __asm__ volatile("msr vbar_el1, %0; isb" : : "r"((uintptr_t)_nomos_vector_table) : "memory");

    uint64_t mmfr0 = 0ULL;
    __asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(mmfr0));
    if ((mmfr0 & 0xFULL) == 0xFULL) {
        return false;
    }

    for (size_t i = 0U; i < 512U; ++i) {
        g_mmu_l1[i]     = 0ULL;
        uint64_t pa_2m  = 0x40000000ULL + ((uint64_t)i << 21U);
        g_mmu_l2_ram[i] = pa_2m | ARM64_PTE_VALID | ARM64_PTE_ATTR_NORMAL | ARM64_PTE_AP_RW_EL1 | ARM64_PTE_SH_INNER |
                          ARM64_PTE_AF | ARM64_PTE_NG | ARM64_PTE_UXN;
    }

    g_mmu_l1[0] = 0x00000000ULL | ARM64_PTE_VALID | ARM64_PTE_ATTR_DEVICE | ARM64_PTE_AP_RW_EL1 | ARM64_PTE_AF |
                  ARM64_PTE_NG | ARM64_PTE_XN;
    g_mmu_l1[1] = ((uint64_t)(uintptr_t)g_mmu_l2_ram) | ARM64_PTE_VALID | ARM64_PTE_TABLE;

    g_fine_l2_index = (uint32_t)((fine_region_addr - 0x40000000UL) >> 21U);
    g_fine_l2_base  = 0x40000000UL + ((uintptr_t)g_fine_l2_index << 21U);
    for (size_t p = 0U; p < 512U; ++p) {
        uint64_t pa_4k   = (uint64_t)g_fine_l2_base + ((uint64_t)p << 12U);
        g_mmu_l3_fine[p] = pa_4k | ARM64_PTE_VALID | ARM64_PTE_PAGE | ARM64_PTE_ATTR_NORMAL | ARM64_PTE_AP_RW_EL1 |
                           ARM64_PTE_SH_INNER | ARM64_PTE_AF | ARM64_PTE_NG | ARM64_PTE_UXN;
    }
    g_mmu_l2_ram[g_fine_l2_index] = ((uint64_t)(uintptr_t)g_mmu_l3_fine) | ARM64_PTE_VALID | ARM64_PTE_TABLE;

    dcache_clean_inval_range(g_mmu_l1, sizeof(g_mmu_l1));
    dcache_clean_inval_range(g_mmu_l2_ram, sizeof(g_mmu_l2_ram));
    dcache_clean_inval_range(g_mmu_l3_fine, sizeof(g_mmu_l3_fine));
    if ((uintptr_t)bss_hi > (uintptr_t)bss_lo) {
        dcache_clean_inval_range(bss_lo, (size_t)((uintptr_t)bss_hi - (uintptr_t)bss_lo));
    }
    if (stack_lo != NULL && stack_bytes > 0U) {
        dcache_clean_inval_range(stack_lo, stack_bytes);
    }

    uint64_t mair      = 0x000000000000FF00ULL;
    uint64_t tcr       = 25ULL | (1ULL << 8U) | (1ULL << 10U) | (3ULL << 12U) | (2ULL << 32U);
    uint64_t tmp_sctlr = 0ULL;
    __asm__ volatile("mrs %0, sctlr_el1\n"
                     "bic %0, %0, #1\n"
                     "bic %0, %0, #(1 << 2)\n"
                     "msr sctlr_el1, %0\n"
                     "isb\n"
                     "msr mair_el1, %1\n"
                     "msr tcr_el1, %2\n"
                     "msr ttbr0_el1, %3\n"
                     "isb\n"
                     "tlbi vmalle1\n"
                     "ic iallu\n"
                     "dsb ish\n"
                     "isb\n"
                     "orr %0, %0, #1\n"
                     "orr %0, %0, #(1 << 2)\n"
                     "orr %0, %0, #(1 << 12)\n"
                     "msr sctlr_el1, %0\n"
                     "isb\n"
                     : "=&r"(tmp_sctlr)
                     : "r"(mair), "r"(tcr), "r"((uint64_t)(uintptr_t)g_mmu_l1)
                     : "memory");
    return true;
}

bool nomos_arch_protect_16k_arena(uintptr_t addr_16k, bool readable, bool writable, bool executable) {
    if ((addr_16k & 0x3FFFUL) != 0UL || addr_16k < g_fine_l2_base ||
        addr_16k + 16384UL > g_fine_l2_base + (2UL << 20U)) {
        return false;
    }
    if (writable && executable) {
        return false;
    }
    uint32_t first_p = (uint32_t)((addr_16k - g_fine_l2_base) >> 12U);
    for (uint32_t i = 0U; i < 4U; ++i) {
        uintptr_t va = addr_16k + ((uintptr_t)i << 12U);
        if (!readable) {
            g_mmu_l3_fine[first_p + i] = 0ULL;
        } else {
            uint64_t pte = (uint64_t)va | ARM64_PTE_VALID | ARM64_PTE_PAGE | ARM64_PTE_ATTR_NORMAL |
                           ARM64_PTE_SH_INNER | ARM64_PTE_AF | ARM64_PTE_NG;
            pte |= writable ? ARM64_PTE_AP_RW_EL1 : ARM64_PTE_AP_RO_EL1;
            if (!executable) {
                pte |= ARM64_PTE_XN;
            } else {
                pte |= ARM64_PTE_UXN; /* EL1-only CodeArena: never executable from EL0 */
            }
            g_mmu_l3_fine[first_p + i] = pte;
        }
        __asm__ volatile("dsb ishst; tlbi vaae1is, %0" : : "r"(va >> 12U) : "memory");
    }
    __asm__ volatile("dsb ish" : : : "memory");
    if (executable) {
        __asm__ volatile("ic iallu; dsb ish" : : : "memory");
    }
    __asm__ volatile("isb" : : : "memory");
    return true;
}

static int el0_vas_ensure_l3_table(nomos_el0_vas_t* vas, uint32_t l2_idx) {
    for (uint8_t t = 0U; t < vas->l3_count; ++t) {
        if (vas->l3_l2_indices[t] == (uint16_t)l2_idx) {
            return (int)t;
        }
    }
    if (vas->l3_count >= NOMOS_EL0_MAX_L3_TABLES || l2_idx >= 512U) {
        return -1;
    }
    uint8_t   t           = vas->l3_count++;
    uintptr_t l2_base     = 0x40000000UL + ((uintptr_t)l2_idx << 21U);
    vas->l3_l2_indices[t] = (uint16_t)l2_idx;
    for (size_t p = 0U; p < 512U; ++p) {
        uint64_t pa_4k       = (uint64_t)l2_base + ((uint64_t)p << 12U);
        vas->l3_tables[t][p] = pa_4k | ARM64_PTE_VALID | ARM64_PTE_PAGE | ARM64_PTE_ATTR_NORMAL | ARM64_PTE_AP_RW_EL1 |
                               ARM64_PTE_SH_INNER | ARM64_PTE_AF | ARM64_PTE_NG | ARM64_PTE_UXN;
    }
    dcache_clean_inval_range(vas->l3_tables[t], sizeof(vas->l3_tables[t]));
    vas->l2_ram[l2_idx] = ((uint64_t)(uintptr_t)vas->l3_tables[t]) | ARM64_PTE_VALID | ARM64_PTE_TABLE;
    dcache_clean_inval_range(&vas->l2_ram[l2_idx], sizeof(uint64_t));
    return (int)t;
}

void nomos_el0_vas_init(nomos_el0_vas_t* vas, uint16_t asid, uint32_t owner_pid) {
    vas->asid      = (uint16_t)(asid & 0xFFU);
    vas->owner_pid = owner_pid;
    vas->l3_count  = 0U;

    for (size_t i = 0U; i < 512U; ++i) {
        vas->l1[i]     = 0ULL;
        uint64_t pa_2m = 0x40000000ULL + ((uint64_t)i << 21U);
        vas->l2_ram[i] = pa_2m | ARM64_PTE_VALID | ARM64_PTE_ATTR_NORMAL | ARM64_PTE_AP_RW_EL1 | ARM64_PTE_SH_INNER |
                         ARM64_PTE_AF | ARM64_PTE_NG | ARM64_PTE_UXN;
    }
    vas->l1[0] = 0x00000000ULL | ARM64_PTE_VALID | ARM64_PTE_ATTR_DEVICE | ARM64_PTE_AP_RW_EL1 | ARM64_PTE_AF |
                 ARM64_PTE_NG | ARM64_PTE_XN;
    vas->l1[1] = ((uint64_t)(uintptr_t)vas->l2_ram) | ARM64_PTE_VALID | ARM64_PTE_TABLE;

    (void)el0_vas_ensure_l3_table(vas, g_fine_l2_index);

    dcache_clean_inval_range(vas->l1, sizeof(vas->l1));
    dcache_clean_inval_range(vas->l2_ram, sizeof(vas->l2_ram));
    uint64_t asid_arg = ((uint64_t)vas->asid) << 48U;
    __asm__ volatile("dsb ish; tlbi aside1is, %0; dsb ish; isb" : : "r"(asid_arg) : "memory");
}

bool nomos_el0_vas_map_16k_arena(
    nomos_el0_vas_t* vas, uintptr_t addr_16k, bool mapped, bool el0_readable, bool el0_writable, bool el0_executable) {
    if (vas == NULL || (addr_16k & 0x3FFFUL) != 0UL || addr_16k < 0x40000000UL || addr_16k + 16384UL > 0x80000000UL) {
        return false;
    }
    if (el0_writable && el0_executable) {
        return false;
    }
    uint32_t  l2_idx  = (uint32_t)((addr_16k - 0x40000000UL) >> 21U);
    uintptr_t l2_base = 0x40000000UL + ((uintptr_t)l2_idx << 21U);
    int       t       = el0_vas_ensure_l3_table(vas, l2_idx);
    if (t < 0) {
        return false;
    }
    uint32_t first_p = (uint32_t)((addr_16k - l2_base) >> 12U);
    for (uint32_t i = 0U; i < 4U; ++i) {
        uintptr_t va = addr_16k + ((uintptr_t)i << 12U);
        if (!mapped) {
            vas->l3_tables[t][first_p + i] = 0ULL;
        } else {
            uint64_t pte = (uint64_t)va | ARM64_PTE_VALID | ARM64_PTE_PAGE | ARM64_PTE_ATTR_NORMAL |
                           ARM64_PTE_SH_INNER | ARM64_PTE_AF | ARM64_PTE_NG;
            if (!el0_readable) {
                pte |= ARM64_PTE_AP_RW_EL1 | ARM64_PTE_XN;
            } else if (el0_writable) {
                pte |= ARM64_PTE_AP_RW_EL0 | ARM64_PTE_XN;
            } else if (el0_executable) {
                pte |= ARM64_PTE_AP_RO_EL0 | ARM64_PTE_PXN;
            } else {
                pte |= ARM64_PTE_AP_RO_EL0 | ARM64_PTE_XN;
            }
            vas->l3_tables[t][first_p + i] = pte;
        }
    }
    dcache_clean_inval_range(&vas->l3_tables[t][first_p], 4U * sizeof(uint64_t));
    uint64_t asid_arg = ((uint64_t)vas->asid) << 48U;
    __asm__ volatile("dsb ish; tlbi aside1is, %0; dsb ish" : : "r"(asid_arg) : "memory");
    if (el0_executable) {
        __asm__ volatile("ic iallu; dsb ish" : : : "memory");
    }
    __asm__ volatile("isb" : : : "memory");
    return true;
}

void* compilerd_mint_code_arena(const nir_module_t* mod, uintptr_t slot_16k_addr, size_t* code_bytes_out) {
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

void build_el0_arena_reader_nir(nir_module_t* mod) {
    nir_type_t params[2] = {NIR_TY_PTR, NIR_TY_I64};
    nir_module_init(mod, NIR_MOD_DEFAULT, NIR_TY_I64, 2U, params);
    uint16_t b0 = 0U;
    KASSERT(nir_add_block(mod, &b0) == NIR_OK, "el0 nir block");
    uint16_t addr   = 0U;
    uint16_t loaded = 0U;
    uint16_t bias   = 0U;
    uint16_t sum    = 0U;
    nir_emit_ptr_offset(mod, 0U, 1U, &addr);
    nir_emit_load(mod, NIR_OP_LOAD_I64, addr, 0, &loaded);
    nir_emit_const_i64(mod, 2000, &bias);
    nir_emit_binop(mod, NIR_OP_ADD, loaded, bias, &sum);
    nir_emit_ret(mod, sum);
    KASSERT(nir_verify(mod, NULL) == NIR_OK, "el0 nir verify");
}

void compilerd_mint_el0_code_arena(const nir_module_t* mod,
                                   nomos_el0_vas_t*    vas,
                                   uintptr_t           code_arena_16k,
                                   size_t*             emitted_out) {
    KASSERT(nomos_arch_protect_16k_arena(code_arena_16k, true, true, false), "EL0 CodeArena stage RW");
    memset((void*)code_arena_16k, 0, NDRON_ARENA_QUANTUM);
    size_t emitted = 0U;
    KASSERT(nomos_aot_compile_arm64(mod, (uint8_t*)code_arena_16k, 0x3FE0U, &emitted) == NOMOS_AOT_OK,
            "EL0 NIR->arm64 AOT failed");

    uint32_t* exit_stub = (uint32_t*)(void*)(code_arena_16k + 0x3FF0UL);
    exit_stub[0]        = 0xD2800008U | ((uint32_t)NOMOS_SVC_USER_EXIT << 5U);
    exit_stub[1]        = 0xD4000001U; /* svc #0 */

    uint32_t* priv_probe = (uint32_t*)(void*)(code_arena_16k + 0x3FE0UL);
    priv_probe[0]        = 0xD5384240U; /* mrs x0, CurrentEL */
    priv_probe[1]        = 0xD65F03C0U; /* ret */

    dcache_clean_inval_range((const void*)code_arena_16k, NDRON_ARENA_QUANTUM);
    KASSERT(nomos_arch_protect_16k_arena(code_arena_16k, true, false, false), "EL1 lock CodeArena RO+XN");
    KASSERT(nomos_el0_vas_map_16k_arena(vas, code_arena_16k, true, true, false, true), "EL0 CodeArena R-X+PXN");
    if (emitted_out != NULL) {
        *emitted_out = emitted;
    }
}
