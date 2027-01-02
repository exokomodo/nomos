#ifndef NOMOS_KERNEL_MMU_ARM64_H
#define NOMOS_KERNEL_MMU_ARM64_H

#include <nomos/aot_arm64.h>
#include <nomos/ndron.h>
#include <nomos/nir.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ARMv8 Page Table Descriptor Bits (4 KB Granule) */
#define ARM64_PTE_VALID (1ULL << 0)
#define ARM64_PTE_TABLE (1ULL << 1) /* L1/L2 -> next-level table */
#define ARM64_PTE_PAGE (1ULL << 1)  /* L3 4 KB page */
#define ARM64_PTE_ATTR_DEVICE (0ULL << 2)
#define ARM64_PTE_ATTR_NORMAL (1ULL << 2)
#define ARM64_PTE_AP_RW_EL1 (0ULL << 6) /* EL1 RW, EL0 No Access */
#define ARM64_PTE_AP_RW_EL0 (1ULL << 6) /* EL1 RW, EL0 RW */
#define ARM64_PTE_AP_RO_EL1 (2ULL << 6) /* EL1 RO, EL0 No Access */
#define ARM64_PTE_AP_RO_EL0 (3ULL << 6) /* EL1 RO, EL0 RO */
#define ARM64_PTE_SH_INNER (3ULL << 8)
#define ARM64_PTE_AF (1ULL << 10)
#define ARM64_PTE_NG (1ULL << 11) /* Non-Global: ASID-scoped in TLB */
#define ARM64_PTE_PXN (1ULL << 53)
#define ARM64_PTE_UXN (1ULL << 54)
#define ARM64_PTE_XN (ARM64_PTE_PXN | ARM64_PTE_UXN)

#define NOMOS_EL0_MAX_L3_TABLES 6U

/* Per-process ASID-tagged EL0 User Virtual Address Space (supports multi-L2 Arena mapping) */
typedef struct nomos_el0_vas {
    uint16_t asid;
    uint32_t owner_pid;
    uint8_t  l3_count;
    uint16_t l3_l2_indices[NOMOS_EL0_MAX_L3_TABLES];
    uint64_t l1[512] __attribute__((aligned(4096)));
    uint64_t l2_ram[512] __attribute__((aligned(4096)));
    uint64_t l3_tables[NOMOS_EL0_MAX_L3_TABLES][512] __attribute__((aligned(4096)));
} nomos_el0_vas_t;

void dcache_clean_inval_range(const void* start, size_t len);
void nomos_arch_restore_kernel_ttbr0(void);

bool nomos_arch_init_vectors_and_mmu(
    uintptr_t fine_region_addr, const void* bss_lo, const void* bss_hi, const void* stack_lo, size_t stack_bytes);

bool nomos_arch_protect_16k_arena(uintptr_t addr_16k, bool readable, bool writable, bool executable);

void nomos_el0_vas_init(nomos_el0_vas_t* vas, uint16_t asid, uint32_t owner_pid);

bool nomos_el0_vas_map_16k_arena(
    nomos_el0_vas_t* vas, uintptr_t addr_16k, bool mapped, bool el0_readable, bool el0_writable, bool el0_executable);

void* compilerd_mint_code_arena(const nir_module_t* mod, uintptr_t slot_16k_addr, size_t* code_bytes_out);

void compilerd_mint_el0_code_arena(const nir_module_t* mod,
                                   nomos_el0_vas_t*    vas,
                                   uintptr_t           code_arena_16k,
                                   size_t*             emitted_out);

void build_el0_arena_reader_nir(nir_module_t* mod);

#endif /* NOMOS_KERNEL_MMU_ARM64_H */
