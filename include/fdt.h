#pragma once
#include "types.h"

typedef struct {
    uint64_t mem_base;
    uint64_t mem_size;
    char     model[64];
    char     stdout_path[64];
    uint32_t fb_addr;
    uint32_t fb_width;
    uint32_t fb_height;
    uint32_t fb_pitch;
    bool     valid;
} fdt_info_t;

status_t fdt_parse(uintptr_t dtb_phys, fdt_info_t *out);
