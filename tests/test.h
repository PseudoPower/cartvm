#ifndef CARTVM_TEST_H
#define CARTVM_TEST_H

#include "cartvm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The address layout CartOS uses. */
#define RO_BASE 0x10000000u
#define RW_BASE 0x20000000u

/* Unlike assert, active in release builds too. */
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #cond); \
            abort();                                                         \
        }                                                                    \
    } while (0)

/* xorshift32: reproducible on every platform. State must not be 0. */
static inline uint32_t rnd(uint32_t *s)
{
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s;
}

/* Instruction encoders. */
static inline uint32_t enc_r(uint32_t f7, uint32_t rs2, uint32_t rs1, uint32_t f3, uint32_t rd, uint32_t op)
{
    return f7 << 25 | rs2 << 20 | rs1 << 15 | f3 << 12 | rd << 7 | op;
}
static inline uint32_t enc_i(int32_t imm, uint32_t rs1, uint32_t f3, uint32_t rd, uint32_t op)
{
    return ((uint32_t)imm & 0xfffu) << 20 | rs1 << 15 | f3 << 12 | rd << 7 | op;
}
static inline uint32_t enc_s(int32_t imm, uint32_t rs2, uint32_t rs1, uint32_t f3)
{
    const uint32_t u = (uint32_t)imm;
    return enc_r(u >> 5 & 0x7fu, rs2, rs1, f3, u & 31u, 0x23);
}
static inline uint32_t enc_b(int32_t imm, uint32_t rs2, uint32_t rs1, uint32_t f3)
{
    const uint32_t u = (uint32_t)imm;
    return enc_r((u >> 12 & 1u) << 6 | (u >> 5 & 0x3fu), rs2, rs1, f3,
                 (u & 0x1eu) | (u >> 11 & 1u), 0x63);
}
static inline uint32_t enc_j(int32_t imm, uint32_t rd)
{
    const uint32_t u = (uint32_t)imm;
    return (u >> 20 & 1u) << 31 | (u >> 1 & 0x3ffu) << 21 | (u >> 11 & 1u) << 20 |
           (u & 0xff000u) | rd << 7 | 0x6f;
}

#define ADDI(rd, rs1, imm) enc_i(imm, rs1, 0, rd, 0x13)
#define LUI(rd, hi)        ((uint32_t)(hi) | (uint32_t)(rd) << 7 | 0x37u)
#define JALR(rd, rs1, imm) enc_i(imm, rs1, 0, rd, 0x67)
#define NOP                ADDI(0, 0, 0)
#define ECALL              0x00000073u
#define EBREAK             0x00100073u

/*
 * Run one program uncut, then again in single steps and in random slices, and
 * require identical results. Ecalls are answered from the register file.
 * `init` supplies x[] and pc. Buffers are allocated at their exact size so
 * that a sanitizer catches any access outside a segment.
 */
void check_slices(const uint8_t *ro, uint32_t ro_size, const uint8_t *rw, uint32_t rw_size,
                  const cvm_t *init, uint32_t max_insns, uint32_t seed);

#endif /* CARTVM_TEST_H */
