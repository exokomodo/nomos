#ifndef NOMOS_KERNEL_UART_PL011_H
#define NOMOS_KERNEL_UART_PL011_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PL011_UART0_BASE 0x09000000UL
#define PL011_UARTDR 0x00U
#define PL011_UARTFR 0x18U
#define PL011_FR_RXFE (1U << 4)
#define PL011_FR_TXFF (1U << 5)

#define QEMU_VIRTIO_MMIO_BASE 0x0A000000UL
#define QEMU_VIRTIO_MMIO_STRIDE 0x200UL
#define QEMU_VIRTIO_MMIO_SLOTS 32U

#define PSCI_0_2_FN_SYSTEM_OFF 0x84000008UL

inline static void mmio_write32(uintptr_t addr, uint32_t val) { *(volatile uint32_t*)addr = val; }

inline static uint32_t mmio_read32(uintptr_t addr) { return *(volatile uint32_t*)addr; }

void                           uart_putc(char c);
bool                           uart_try_getc(char* ch_out);
void                           uart_puts(const char* s);
void                           uart_put_hex64(uint64_t v);
void                           uart_put_u64(uint64_t v);
__attribute__((noreturn)) void psci_system_off(void);
void                           nomos_arch_report_fatal_fault(uint64_t ec, uint64_t esr, uint64_t elr, uint64_t far);
__attribute__((noreturn)) void k_panic(const char* msg);

#define KASSERT(cond, msg) \
    do {                   \
        if (!(cond))       \
            k_panic(msg);  \
    } while (0)

#endif /* NOMOS_KERNEL_UART_PL011_H */
