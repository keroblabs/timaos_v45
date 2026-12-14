/*
 * Cortex-M7 PendSV context switch.
 *
 * The hardware exception frame contains r0-r3, r12, lr, pc and xPSR.
 * This handler adds r4-r11 and EXC_RETURN, plus s16-s31 when the outgoing
 * context owns an extended floating-point frame.
 */

    .syntax unified
    .cpu cortex-m7
    .fpu fpv5-d16
    .thumb

    .section .text.fiber_port_activate_psp,"ax",%progbits
    .p2align 2
    .global fiber_port_activate_psp
    .type fiber_port_activate_psp, %function
    .thumb_func
fiber_port_activate_psp:
    /* Preserve the caller's live stack while switching Thread mode to PSP. */
    mov     r1, sp
    msr     psp, r1
    mrs     r1, control
    orr     r1, r1, #2
    msr     control, r1
    isb
    msr     msp, r0
    bx      lr
    .size fiber_port_activate_psp, .-fiber_port_activate_psp

    .section .text.PendSV_Handler,"ax",%progbits
    .p2align 2
    .global PendSV_Handler
    .type PendSV_Handler, %function
    .extern fiber_port_sched_swap
    .thumb_func
PendSV_Handler:
    mrs     r2, primask
    cpsid   i
    mrs     r0, psp

    tst     lr, #0x10
    it      eq
    vstmdbeq r0!, {s16-s31}

    stmdb   r0!, {r4-r11}
    str     lr, [r0, #-4]!

    push    {r2, r3}
    bl      fiber_port_sched_swap
    pop     {r2, r3}

    ldr     r3, [r0], #4
    ldmia   r0!, {r4-r11}

    tst     r3, #0x10
    it      eq
    vldmiaeq r0!, {s16-s31}

    msr     psp, r0
    isb
    mov     lr, r3
    msr     primask, r2
    bx      lr

    .size PendSV_Handler, .-PendSV_Handler
