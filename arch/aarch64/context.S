/*
 * Callee-saved AArch64 context switch:
 *   void cpu_context_switch(uint64_t *old_sp, uint64_t new_sp);
 */
.section .text, "ax"
.global cpu_context_switch

cpu_context_switch:
    /* Save callee-saved registers (x19..x30) + sp */
    sub     sp, sp, #(12 * 8)
    stp     x19, x20, [sp, #(0 * 8)]
    stp     x21, x22, [sp, #(2 * 8)]
    stp     x23, x24, [sp, #(4 * 8)]
    stp     x25, x26, [sp, #(6 * 8)]
    stp     x27, x28, [sp, #(8 * 8)]
    stp     x29, x30, [sp, #(10 * 8)]
    mov     x2, sp
    str     x2, [x0]

    /* Load next task stack & restore callee-saved registers */
    mov     sp, x1
    ldp     x19, x20, [sp, #(0 * 8)]
    ldp     x21, x22, [sp, #(2 * 8)]
    ldp     x23, x24, [sp, #(4 * 8)]
    ldp     x25, x26, [sp, #(6 * 8)]
    ldp     x27, x28, [sp, #(8 * 8)]
    ldp     x29, x30, [sp, #(10 * 8)]
    add     sp, sp, #(12 * 8)
    ret
