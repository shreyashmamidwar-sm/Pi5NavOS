#include "platform.h"
#include "kernel.h"

void console_init(void) {
    pl011_init(UART_CONSOLE_BASE, UART_CONSOLE_CLK_HZ, 115200u);
}

void kputc(char c) {
    if (c == '\n') {
        pl011_putc(UART_CONSOLE_BASE, '\r');
    }
    pl011_putc(UART_CONSOLE_BASE, c);
}

void kputs(const char *s) {
    if (!s) return;
    while (*s) {
        kputc(*s++);
    }
}

static void kput_uint(uint64_t v, uint32_t base, int width, char pad, bool upper) {
    static const char lo[] = "0123456789abcdef";
    static const char hi[] = "0123456789ABCDEF";
    const char *digits = upper ? hi : lo;
    char buf[32];
    int len = 0;
    if (v == 0u) {
        buf[len++] = '0';
    } else {
        while (v > 0u && len < 31) {
            buf[len++] = digits[v % base];
            v /= base;
        }
    }
    for (int i = len; i < width; i++) {
        kputc(pad);
    }
    while (len > 0) {
        kputc(buf[--len]);
    }
}

void kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') {
            kputc(*p);
            continue;
        }
        p++;
        char pad = ' ';
        int width = 0;
        if (*p == '0') {
            pad = '0';
            p++;
        }
        while (*p >= '0' && *p <= '9') {
            width = width * 10 + (*p - '0');
            p++;
        }
        bool is_long = false;
        while (*p == 'l') {
            is_long = true;
            p++;
        }
        switch (*p) {
        case '%': kputc('%'); break;
        case 'c': kputc((char)va_arg(ap, int)); break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            kputs(s ? s : "(null)");
            break;
        }
        case 'd': {
            int64_t v = is_long ? va_arg(ap, int64_t) : (int64_t)va_arg(ap, int);
            if (v < 0) {
                kputc('-');
                uint64_t uv = (uint64_t)(-(v + 1)) + 1u;
                kput_uint(uv, 10u, width > 0 ? width - 1 : 0, pad, false);
            } else {
                kput_uint((uint64_t)v, 10u, width, pad, false);
            }
            break;
        }
        case 'u': {
            uint64_t v = is_long ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, uint32_t);
            kput_uint(v, 10u, width, pad, false);
            break;
        }
        case 'x': {
            uint64_t v = is_long ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, uint32_t);
            kput_uint(v, 16u, width, pad, false);
            break;
        }
        case 'X': {
            uint64_t v = is_long ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, uint32_t);
            kput_uint(v, 16u, width, pad, true);
            break;
        }
        case 'p': {
            uint64_t v = (uint64_t)(uintptr_t)va_arg(ap, void *);
            kputs("0x");
            kput_uint(v, 16u, 16, '0', false);
            break;
        }
        default:
            kputc('%');
            kputc(*p);
            break;
        }
    }
    va_end(ap);
}

void khexdump(const void *data, size_t len) {
    const uint8_t *b = (const uint8_t *)data;
    for (size_t i = 0; i < len; i += 16u) {
        kprintf("%08x: ", (uint32_t)i);
        for (size_t j = 0; j < 16u; j++) {
            if (i + j < len) kprintf("%02x ", b[i + j]);
            else kputs("   ");
        }
        kputs("\n");
    }
}

NORETURN void kpanic(const char *msg) {
    __asm__ volatile("msr daifset, #0xF" : : : "memory");
    kprintf("\n[PANIC] %s\n", msg ? msg : "fatal kernel error");
    for (;;) {
        wfe();
    }
}
