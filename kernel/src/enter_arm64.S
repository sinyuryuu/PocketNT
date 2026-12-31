#ifdef __aarch64__
// void pn_enter(const uint64_t regs[33]);  x0..x30, sp, pc
// Loads the Windows register state and jumps to it. x16 and x17 are intra-procedure
// scratch registers in the Windows ABI, so they carry no state into the new context.
    .text
    .global pn_enter
    .type pn_enter, %function
    .p2align 2
pn_enter:
    mov     x16, x0
    ldr     x17, [x16, #31*8]
    mov     sp, x17
    ldp     x0, x1, [x16, #0]
    ldp     x2, x3, [x16, #16]
    ldp     x4, x5, [x16, #32]
    ldp     x6, x7, [x16, #48]
    ldp     x8, x9, [x16, #64]
    ldp     x10, x11, [x16, #80]
    ldp     x12, x13, [x16, #96]
    ldr     x14, [x16, #112]
    ldr     x15, [x16, #120]
    ldp     x18, x19, [x16, #144]
    ldp     x20, x21, [x16, #160]
    ldp     x22, x23, [x16, #176]
    ldp     x24, x25, [x16, #192]
    ldp     x26, x27, [x16, #208]
    ldp     x28, x29, [x16, #224]
    ldr     x30, [x16, #240]
    ldr     x17, [x16, #256]
    br      x17
    .size pn_enter, .-pn_enter

// int pn_save(uint64_t regs[23]), void pn_back(const uint64_t regs[23]): Jump in thread.hpp.
    .global pn_save
    .type pn_save, %function
    .p2align 2
pn_save:
    stp     x18, x19, [x0, #0]
    stp     x20, x21, [x0, #16]
    stp     x22, x23, [x0, #32]
    stp     x24, x25, [x0, #48]
    stp     x26, x27, [x0, #64]
    stp     x28, x29, [x0, #80]
    mov     x9, sp
    stp     x30, x9, [x0, #96]
    stp     d8, d9, [x0, #112]
    stp     d10, d11, [x0, #128]
    stp     d12, d13, [x0, #144]
    stp     d14, d15, [x0, #160]
    mov     w0, #0
    ret
    .size pn_save, .-pn_save

    .global pn_back
    .type pn_back, %function
    .p2align 2
pn_back:
    ldp     x18, x19, [x0, #0]
    ldp     x20, x21, [x0, #16]
    ldp     x22, x23, [x0, #32]
    ldp     x24, x25, [x0, #48]
    ldp     x26, x27, [x0, #64]
    ldp     x28, x29, [x0, #80]
    ldp     x30, x9, [x0, #96]
    ldp     d8, d9, [x0, #112]
    ldp     d10, d11, [x0, #128]
    ldp     d12, d13, [x0, #144]
    ldp     d14, d15, [x0, #160]
    mov     sp, x9
    mov     w0, #1
    ret
    .size pn_back, .-pn_back

    .section .note.GNU-stack,"",%progbits
#endif
