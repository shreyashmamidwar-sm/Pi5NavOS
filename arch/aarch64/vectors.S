/*
 * 16-entry AArch64 VBAR_EL1 exception vector table (2 KiB aligned).
 * Saves trap_frame_t on stack and dispatches to kernel/exceptions.c.
 */
.section .text.vectors, "ax"
.align 11
.global vectors

.macro VECTOR_ENTRY handler, slot
.align 7
    sub     sp, sp, #(36 * 8)
    stp     x0,  x1,  [sp, #(0  * 8)]
    stp     x2,  x3,  [sp, #(2  * 8)]
    stp     x4,  x5,  [sp, #(4  * 8)]
    stp     x6,  x7,  [sp, #(6  * 8)]
    stp     x8,  x9,  [sp, #(8  * 8)]
    stp     x10, x11, [sp, #(10 * 8)]
    stp     x12, x13, [sp, #(12 * 8)]
    stp     x14, x15, [sp, #(14 * 8)]
    stp     x16, x17, [sp, #(16 * 8)]
    stp     x18, x19, [sp, #(18 * 8)]
    stp     x20, x21, [sp, #(20 * 8)]
    stp     x22, x23, [sp, #(22 * 8)]
    stp     x24, x25, [sp, #(24 * 8)]
    stp     x26, x27, [sp, #(26 * 8)]
    stp     x28, x29, [sp, #(28 * 8)]
    str     x30,      [sp, #(30 * 8)]
    add     x9, sp, #(36 * 8)
    str     x9,       [sp, #(31 * 8)]
    mrs     x9, elr_el1
    mrs     x10, spsr_el1
    stp     x9, x10,  [sp, #(32 * 8)]
    mrs     x9, esr_el1
    mrs     x10, far_el1
    stp     x9, x10,  [sp, #(34 * 8)]

    mov     x0, sp
    mov     x1, #\slot
    bl      \handler

    ldp     x9, x10,  [sp, #(32 * 8)]
    msr     elr_el1, x9
    msr     spsr_el1, x10
    ldp     x0,  x1,  [sp, #(0  * 8)]
    ldp     x2,  x3,  [sp, #(2  * 8)]
    ldp     x4,  x5,  [sp, #(4  * 8)]
    ldp     x6,  x7,  [sp, #(6  * 8)]
    ldp     x8,  x9,  [sp, #(8  * 8)]
    ldp     x10, x11, [sp, #(10 * 8)]
    ldp     x12, x13, [sp, #(12 * 8)]
    ldp     x14, x15, [sp, #(14 * 8)]
    ldp     x16, x17, [sp, #(16 * 8)]
    ldp     x18, x19, [sp, #(18 * 8)]
    ldp     x20, x21, [sp, #(20 * 8)]
    ldp     x22, x23, [sp, #(22 * 8)]
    ldp     x24, x25, [sp, #(24 * 8)]
    ldp     x26, x27, [sp, #(26 * 8)]
    ldp     x28, x29, [sp, #(28 * 8)]
    ldr     x30,      [sp, #(30 * 8)]
    add     sp, sp, #(36 * 8)
    eret
.endm

vectors:
    /* Current EL with SP0 */
    VECTOR_ENTRY exc_handle_sync,   0
    VECTOR_ENTRY exc_handle_irq,    1
    VECTOR_ENTRY exc_handle_fiq,    2
    VECTOR_ENTRY exc_handle_serror, 3

    /* Current EL with SPx */
    VECTOR_ENTRY exc_handle_sync,   4
    VECTOR_ENTRY exc_handle_irq,    5
    VECTOR_ENTRY exc_handle_fiq,    6
    VECTOR_ENTRY exc_handle_serror, 7

    /* Lower EL using AArch64 */
    VECTOR_ENTRY exc_handle_sync,   8
    VECTOR_ENTRY exc_handle_irq,    9
    VECTOR_ENTRY exc_handle_fiq,    10
    VECTOR_ENTRY exc_handle_serror, 11

    /* Lower EL using AArch32 */
    VECTOR_ENTRY exc_handle_sync,   12
    VECTOR_ENTRY exc_handle_irq,    13
    VECTOR_ENTRY exc_handle_fiq,    14
    VECTOR_ENTRY exc_handle_serror, 15
