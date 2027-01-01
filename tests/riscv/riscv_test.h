/*
 * Environment for the official riscv-tests ISA suites, in place of the
 * machine-mode one they ship with. Results go to the host through ecall 93:
 * a0 is 0 on success, or the number of the failed case.
 */
#ifndef CARTVM_RISCV_TEST_H
#define CARTVM_RISCV_TEST_H

#define TESTNUM gp
#define RVTEST_RV32U
#define RVTEST_RV64U

#define RVTEST_CODE_BEGIN \
    .section .text.init; \
    .globl _start; \
_start:

#define RVTEST_CODE_END ebreak

#define RVTEST_PASS  li a0, 0; li a7, 93; ecall;
#define RVTEST_FAIL  mv a0, TESTNUM; li a7, 93; ecall;

/* rvc.S keeps the data it writes inside .text, which cartvm never allows.
 * The build redirects its two uses of that data to this copy. */
#define RVTEST_DATA_BEGIN \
    .align 4; \
rw_data: \
    .dword 0xfedcba9876543210; \
    .dword 0xfedcba9876543210;
#define RVTEST_DATA_END

#endif
