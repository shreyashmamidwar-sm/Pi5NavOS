ENTRY(_start)

MEMORY
{
    RAM (rwx) : ORIGIN = @LOAD_ADDR@, LENGTH = 64M
}

SECTIONS
{
    . = @LOAD_ADDR@;
    _kernel_start = .;

    .text.boot : ALIGN(4096) {
        KEEP(*(.text.boot))
    } > RAM

    .text : ALIGN(4096) {
        _text_start = .;
        *(.text .text.*)
        *(.text.vectors)
        . = ALIGN(4096);
        _text_end = .;
    } > RAM

    .rodata : ALIGN(4096) {
        _rodata_start = .;
        *(.rodata .rodata.*)
        . = ALIGN(4096);
        _rodata_end = .;
    } > RAM

    .data : ALIGN(4096) {
        _data_start = .;
        *(.data .data.*)
        . = ALIGN(4096);
        _data_end = .;
    } > RAM

    .bss (NOLOAD) : ALIGN(4096) {
        _bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4096);
        _bss_end = .;
    } > RAM

    /* Dedicated page tables (4 x 4 KiB aligned) */
    .pgtables (NOLOAD) : ALIGN(4096) {
        _pgtables_start = .;
        . += 0x10000; /* 64 KiB reserved for L1/L2 translation tables */
        _pgtables_end = .;
    } > RAM

    /* Primary core 0 stack + parked secondary core stacks */
    .stacks (NOLOAD) : ALIGN(4096) {
        _stacks_start = .;
        . += 0x10000; /* 64 KiB core 0 stack */
        _stack_core0_top = .;
        . += 0x4000;  /* 16 KiB core 1 */
        _stack_core1_top = .;
        . += 0x4000;  /* 16 KiB core 2 */
        _stack_core2_top = .;
        . += 0x4000;  /* 16 KiB core 3 */
        _stack_core3_top = .;
    } > RAM

    /* Dynamic heap / PMM starts cleanly after kernel image */
    . = ALIGN(4096);
    _kernel_end = .;

    /DISCARD/ : {
        *(.comment)
        *(.eh_frame*)
        *(.note*)
    }
}
