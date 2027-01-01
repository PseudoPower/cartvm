/* Call guest_main, then report its result through ecall 93. */
    .section .text.init
    .globl _start
_start:
    la   sp, __stack_top
    call guest_main
    li   a7, 93
    ecall
    ebreak
