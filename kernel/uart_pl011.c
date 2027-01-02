#include "uart_pl011.h"

void uart_putc(char c) {
    if (c == '\n') {
        while ((mmio_read32(PL011_UART0_BASE + PL011_UARTFR) & PL011_FR_TXFF) != 0U) {
        }
        mmio_write32(PL011_UART0_BASE + PL011_UARTDR, (uint32_t)'\r');
    }
    while ((mmio_read32(PL011_UART0_BASE + PL011_UARTFR) & PL011_FR_TXFF) != 0U) {
    }
    mmio_write32(PL011_UART0_BASE + PL011_UARTDR, (uint32_t)(uint8_t)c);
}

bool uart_try_getc(char* ch_out) {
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

void uart_puts(const char* s) {
    while (*s != '\0') {
        uart_putc(*s++);
    }
}

void uart_put_hex64(uint64_t v) {
    static const char HEX[] = "0123456789abcdef";
    uart_puts("0x");
    for (int shift = 60; shift >= 0; shift -= 4) {
        uart_putc(HEX[(v >> (unsigned)shift) & 0xFULL]);
    }
}

void uart_put_u64(uint64_t v) {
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

__attribute__((noreturn)) void psci_system_off(void) {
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

__attribute__((noreturn)) void k_panic(const char* msg) {
    uart_puts("[NOMOS] PANIC: ");
    uart_puts(msg);
    uart_putc('\n');
    psci_system_off();
}
