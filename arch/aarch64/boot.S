/*
 * Pi5NavOS AArch64 entry point (_start)
 * Handles EL2 -> EL1h drop, FP/NEON enable, secondary core parking,
 * BSS zeroing, VBAR_EL1 installation, identity MMU enable, and jump to kmain.
 */
.section .text.boot, "ax"
.global _start
.global smp_release_addr

_start:
    /* Preserve DTB physical pointer passed in x0 */
    mov     x19, x0

    /* Park secondary cores (Aff0 != 0) */
    mrs     x1, mpidr_el1
    and     x1, x1, #0xFF
    cbnz    x1, .Lpark_secondary

    /* Drop from EL2 -> EL1h if entered at EL2 */
    mrs     x1, CurrentEL
    lsr     x1, x1, #2
    cmp     x1, #2
    b.ne    .Lcheck_el1

    /* Enable AArch64 execution in EL1 (HCR_EL2.RW = 1) */
    mov     x2, #(1 << 31)
    msr     hcr_el2, x2

    /* Allow EL1 access to physical timer & counter (CNTHCTL_EL2.EL1PCTEN|EL1PCEN) */
    mov     x2, #0x3
    msr     cnthctl_el2, x2
    msr     cntvoff_el2, xzr

    /* Do not trap FP/SIMD or SVE in EL2 */
    msr     cptr_el2, xzr

    /* Prepare EL1h with DAIF masked */
    mov     x2, #0x3C5
    msr     spsr_el2, x2
    adr     x2, .Lin_el1
    msr     elr_el2, x2
    isb
    eret

.Lcheck_el1:
    cmp     x1, #1
    b.eq    .Lin_el1
    /* Unexpected EL (e.g. EL3): halt safely */
    b       .Lhalt

.Lin_el1:
    /* Mask interrupts until GIC + timer are configured */
    msr     daifset, #0xF

    /* Enable FP/SIMD/NEON at EL1 (CPACR_EL1.FPEN = 0b11) */
    mov     x2, #(3 << 20)
    msr     cpacr_el1, x2
    isb

    /* Set primary core 0 stack (16-byte aligned) */
    ldr     x2, =_stack_core0_top
    mov     sp, x2

    /* Install exception vector table (2 KiB aligned) */
    ldr     x2, =vectors
    msr     vbar_el1, x2
    isb

    /* Zero .bss */
    ldr     x2, =_bss_start
    ldr     x3, =_bss_end
.Lzero_bss:
    cmp     x2, x3
    b.hs    .Lzero_done
    str     xzr, [x2], #8
    b       .Lzero_bss
.Lzero_done:

    /* Initialize identity-mapped L1 page tables & enable MMU + caches */
    bl      mmu_init_identity

    /* Call C kernel entry: kmain(dtb_phys) */
    mov     x0, x19
    bl      kmain

.Lhalt:
    wfe
    b       .Lhalt

.Lpark_secondary:
    /* Secondary cores spin quietly until Phase 3 SMP worker release */
    adr     x2, smp_release_addr
.Lpark_loop:
    wfe
    ldr     x3, [x2]
    cbz     x3, .Lpark_loop
    br      x3

.section .data
.align 3
smp_release_addr:
    .quad 0
