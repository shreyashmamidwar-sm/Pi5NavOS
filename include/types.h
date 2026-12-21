#pragma once

typedef signed char        int8_t;
typedef short              int16_t;
typedef int                int32_t;
typedef long long          int64_t;

typedef unsigned char      uint8_t;
typedef unsigned short     uint16_t;
typedef unsigned int       uint32_t;
typedef unsigned long long uint64_t;

typedef unsigned long      size_t;
typedef long               ssize_t;
typedef unsigned long      uintptr_t;
typedef long               intptr_t;

typedef _Bool              bool;
#define true  ((bool)1)
#define false ((bool)0)
#define NULL  ((void *)0)

typedef __builtin_va_list  va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type)   __builtin_va_arg(ap, type)
#define va_end(ap)         __builtin_va_end(ap)

#define ALIGN_UP(x, a)     (((x) + ((a) - 1u)) & ~((a) - 1u))
#define ALIGN_DOWN(x, a)   ((x) & ~((a) - 1u))
#define ARRAY_LEN(a)       (sizeof(a) / sizeof((a)[0]))
#define UNUSED(x)          ((void)(x))
#define PACKED             __attribute__((packed))
#define ALIGNED(n)         __attribute__((aligned(n)))
#define NORETURN           __attribute__((noreturn))

/* Status codes */
typedef int32_t status_t;
#define STATUS_OK           (0)
#define STATUS_ERR_INVALID  (-1)
#define STATUS_ERR_BOUNDS   (-2)
#define STATUS_ERR_NOMEM    (-3)
#define STATUS_ERR_IO       (-4)
#define STATUS_ERR_TIMEOUT  (-5)
#define STATUS_ERR_CRC      (-6)
#define STATUS_ERR_AUTH     (-7)
#define STATUS_ERR_ROLLBACK (-8)
#define STATUS_ERR_DENIED   (-9)
#define STATUS_ERR_FULL     (-10)
#define STATUS_ERR_RO       (-11)
#define STATUS_ERR_UNSUPP   (-12)

static inline uint32_t mmio_read32(uintptr_t addr) {
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    return v;
}

static inline void mmio_write32(uintptr_t addr, uint32_t val) {
    __asm__ volatile("str %w0, [%1]" : : "r"(val), "r"(addr) : "memory");
}

static inline uint16_t read_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static inline uint64_t read_be64(const uint8_t *p) {
    return ((uint64_t)read_be32(p) << 32) | (uint64_t)read_be32(p + 4);
}

static inline uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t read_le64(const uint8_t *p) {
    return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}

static inline void write_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline void write_le64(uint8_t *p, uint64_t v) {
    write_le32(p, (uint32_t)(v & 0xFFFFFFFFu));
    write_le32(p + 4, (uint32_t)(v >> 32));
}

static inline void dsb_sy(void) { __asm__ volatile("dsb sy" : : : "memory"); }
static inline void isb(void)    { __asm__ volatile("isb"    : : : "memory"); }
static inline void wfe(void)    { __asm__ volatile("wfe"    : : : "memory"); }
static inline void wfi(void)    { __asm__ volatile("wfi"    : : : "memory"); }
static inline void sev(void)    { __asm__ volatile("sev"    : : : "memory"); }
