/* Generated programs that loop, call, touch memory and trap, cut into slices. */
#include "test.h"

enum { MAX_HALVES = 600, RW_SIZE = 4096, PROGRAMS = 3000, MAX_INSNS = 3000 };

/* x2 and x3 always hold valid pointers; generated code never writes them. */
static uint32_t pick_rd(uint32_t *s)
{
    const uint32_t r = rnd(s) % 32u;
    return r == 2u || r == 3u ? 4u : r;
}

static uint32_t gen32(uint32_t *s, int32_t jump)
{
    static const uint32_t load_f3[] = { 0, 1, 2, 4, 5 };
    static const uint32_t branch_f3[] = { 0, 1, 4, 5, 6, 7 };
    const uint32_t rd = pick_rd(s), a = rnd(s) % 32u, b = rnd(s) % 32u, f3 = rnd(s) % 8u;
    const uint32_t ptr = 2u + rnd(s) % 2u;
    const int32_t imm = (int32_t)(rnd(s) % 4096u) - 2048, near = (int32_t)(rnd(s) % 2000u) - 1000;

    switch (rnd(s) % 16u) {
    case 0: case 1: case 2:
        if (f3 == 1) return enc_r(0, b, a, 1, rd, 0x13);
        if (f3 == 5) return enc_r(rnd(s) & 0x20u, b, a, 5, rd, 0x13);
        return enc_i(imm, a, f3, rd, 0x13);
    case 3: case 4: return enc_r(0, b, a, f3, rd, 0x33);
    case 5: return enc_r(0x20, b, a, rnd(s) % 2u ? 5 : 0, rd, 0x33);
    case 6: case 7: return enc_r(1, b, a, f3, rd, 0x33);
    case 8: case 9: return enc_i(near, ptr, load_f3[rnd(s) % 5u], rd, 0x03);
    case 10: case 11: return enc_s(near, b, ptr, rnd(s) % 3u);
    case 12: return enc_b(jump, b, a, branch_f3[rnd(s) % 6u]);
    case 13: return rnd(s) % 4u ? enc_b(jump, b, a, branch_f3[rnd(s) % 6u]) : enc_j(jump, rd);
    case 14: return (rnd(s) & 0xfffff000u) | rd << 7 | (rnd(s) % 2u ? 0x37u : 0x17u);
    default:
        if (rnd(s) % 4u == 0) return ECALL;
        return rnd(s) % 64u ? NOP : rnd(s) % 2u ? EBREAK : rnd(s);
    }
}

#if CVM_ENABLE_RVC
static uint32_t gen16(uint32_t *s)
{
    const uint32_t rd = pick_rd(s), r = rnd(s), imm = r & 0x107cu;
    switch (rnd(s) % 6u) {
    case 0: return 0x0001u | rd << 7 | imm;            /* c.addi */
    case 1: return 0x4001u | rd << 7 | imm;            /* c.li */
    case 2: return 0x8c01u | (r & 0x03fcu);            /* c.sub/xor/or/and */
    case 3: return 0x4002u | (rd ? rd : 5u) << 7 | imm; /* c.lwsp */
    case 4: return 0xc002u | (r & 0x1ffcu);            /* c.swsp */
    default: return 0x8002u | (rd ? rd : 5u) << 7 | (r & 0x1000u) | 0x24u; /* c.mv/add x9 */
    }
}
#endif

int main(void)
{
    uint32_t s = 0x9e3779b9u;

    for (int n = 0; n < PROGRAMS; n++) {
        uint16_t code[MAX_HALVES + 2];
        uint32_t starts[MAX_HALVES], count = 0, len = 0;
        uint8_t rw[RW_SIZE];
        const uint32_t size = 20u + rnd(&s) % (MAX_HALVES - 20u);

        /* Lay out instruction sizes first, so jumps can aim at real starts. */
        while (len < size) {
            starts[count++] = len;
            len += CVM_ENABLE_RVC && rnd(&s) % 2u ? 1u : 2u;
        }
        for (uint32_t i = 0; i < count; i++) {
            const uint32_t at = starts[i], width = (i + 1 < count ? starts[i + 1] : len) - at;
#if CVM_ENABLE_RVC
            if (width == 1u) {
                code[at] = (uint16_t)gen16(&s);
                continue;
            }
#endif
            CHECK(width == 2u);
            const int32_t jump = 2 * ((int32_t)starts[rnd(&s) % count] - (int32_t)at);
            const uint32_t ins = gen32(&s, jump);
            code[at] = (uint16_t)ins;
            code[at + 1] = (uint16_t)(ins >> 16);
        }
        for (uint32_t i = 0; i < RW_SIZE; i++) rw[i] = (uint8_t)rnd(&s);

        cvm_t vm = { .pc = RO_BASE, .ro_base = RO_BASE, .rw_base = RW_BASE };
        for (int i = 1; i < 32; i++) vm.x[i] = rnd(&s) >> rnd(&s) % 32u;
        vm.x[2] = RW_BASE + 1024u + rnd(&s) % 1024u;
        vm.x[3] = RW_BASE + 2048u;
        check_slices((const uint8_t *)code, len * 2u, rw, RW_SIZE, &vm, MAX_INSNS, rnd(&s));
    }
    printf("random: ok, %d programs\n", PROGRAMS);
    return 0;
}
