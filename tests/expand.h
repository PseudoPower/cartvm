#ifndef CARTVM_TEST_EXPAND_H
#define CARTVM_TEST_EXPAND_H

/*
 * Reference for compressed instructions: maps each to the 32-bit instruction
 * the specification defines it as, or 0 if illegal on RV32IMC. Immediates are
 * spelled as in the specification's tables, independently of the interpreter.
 */
#include "test.h"

/* places[i] is the immediate bit held by instruction bit `top - i`; -1 skips. */
static inline uint32_t scatter(uint32_t h, int top, const int *places, int n)
{
    uint32_t imm = 0;
    for (int i = 0; i < n; i++)
        if (places[i] >= 0) imm |= (h >> (top - i) & 1u) << places[i];
    return imm;
}
#define IMM(h, top, ...) \
    scatter(h, top, (const int[]){ __VA_ARGS__ }, (int)(sizeof((const int[]){ __VA_ARGS__ }) / sizeof(int)))

static inline int32_t sext(uint32_t v, int bits)
{
    return (v >> (bits - 1) & 1u) ? (int32_t)v - (int32_t)(1u << bits) : (int32_t)v;
}

static inline uint32_t expand(uint32_t h)
{
    const uint32_t f3 = h >> 13 & 7u, b12 = h >> 12 & 1u;
    const uint32_t rd = h >> 7 & 31u, rs2 = h >> 2 & 31u;
    const uint32_t rs1c = 8u + (h >> 7 & 7u), rs2c = 8u + (h >> 2 & 7u);
    const int32_t imm6 = sext(IMM(h, 12, 5, -1, -1, -1, -1, -1, 4, 3, 2, 1, 0), 6);
    const int32_t lw_imm = (int32_t)IMM(h, 12, 5, 4, 3, -1, -1, -1, 2, 6);

    switch (h & 3u) {
    case 0:
        if (f3 == 0) {
            const int32_t imm = (int32_t)IMM(h, 12, 5, 4, 9, 8, 7, 6, 2, 3);
            return imm ? ADDI(rs2c, 2, imm) : 0;
        }
        if (f3 == 2) return enc_i(lw_imm, rs1c, 2, rs2c, 0x03);
        if (f3 == 6) return enc_s(lw_imm, rs2c, rs1c, 2);
        return 0;
    case 1:
        switch (f3) {
        case 0: return ADDI(rd, rd, imm6);
        case 1:
        case 5:
            return enc_j(sext(IMM(h, 12, 11, 4, 9, 8, 10, 6, 7, 3, 2, 1, 5), 12), f3 == 1 ? 1 : 0);
        case 2: return ADDI(rd, 0, imm6);
        case 3:
            if (rd == 2) {
                const int32_t imm = sext(IMM(h, 12, 9, -1, -1, -1, -1, -1, 4, 6, 8, 7, 5), 10);
                return imm ? ADDI(2, 2, imm) : 0;
            }
            return imm6 ? LUI(rd, (uint32_t)imm6 << 12) : 0;
        case 4:
            switch (h >> 10 & 3u) {
            case 0: return b12 ? 0 : enc_r(0x00, rs2, rs1c, 5, rs1c, 0x13);
            case 1: return b12 ? 0 : enc_r(0x20, rs2, rs1c, 5, rs1c, 0x13);
            case 2: return enc_i(imm6, rs1c, 7, rs1c, 0x13);
            default: break;
            }
            if (b12) return 0;
            switch (h >> 5 & 3u) {
            case 0: return enc_r(0x20, rs2c, rs1c, 0, rs1c, 0x33);
            case 1: return enc_r(0, rs2c, rs1c, 4, rs1c, 0x33);
            case 2: return enc_r(0, rs2c, rs1c, 6, rs1c, 0x33);
            default: return enc_r(0, rs2c, rs1c, 7, rs1c, 0x33);
            }
        default:
            return enc_b(sext(IMM(h, 12, 8, 4, 3, -1, -1, -1, 7, 6, 2, 1, 5), 9), 0, rs1c, f3 == 6 ? 0 : 1);
        }
    default:
        switch (f3) {
        case 0: return b12 ? 0 : enc_r(0, rs2, rd, 1, rd, 0x13);
        case 2: return rd ? enc_i((int32_t)IMM(h, 12, 5, -1, -1, -1, -1, -1, 4, 3, 2, 7, 6), 2, 2, rd, 0x03) : 0;
        case 4:
            if (rs2) return enc_r(0, rs2, b12 ? rd : 0, 0, rd, 0x33);
            if (rd) return JALR(b12, rd, 0);
            return b12 ? EBREAK : 0;
        case 6: return enc_s((int32_t)IMM(h, 12, 5, 4, 3, 2, 7, 6), rs2, 2, 2);
        default: return 0;
        }
    }
}

#endif /* CARTVM_TEST_EXPAND_H */
