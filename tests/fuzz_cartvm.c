/*
 * Arbitrary code, registers and memory must never leave the two segments, and
 * slicing must never change a result. Built as a libFuzzer target with
 * CARTVM_FUZZER=ON; otherwise it runs a fixed number of generated inputs.
 */
#include "test.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    /* 0: rw size, 1: rw base choice, 2-3: pc offset, 4-5: seed,
     * 6-37: one byte per register, then code; its tail also seeds rw. */
    enum { HEAD = 38, MAX_CODE = 4096 };
    if (size < HEAD) return 0;
    const uint8_t *code = data + HEAD;
    const uint32_t code_size = size - HEAD > MAX_CODE ? MAX_CODE : (uint32_t)(size - HEAD);

    uint8_t rw[255 * 4];
    const uint32_t rw_size = data[0] * 4u - (data[0] ? data[1] >> 6 : 0u);
    for (uint32_t i = 0; i < rw_size; i++) rw[i] = data[size - 1 - i % size];

    /* The last choice ends the segment exactly at the top of the address space. */
    static const uint32_t bases[] = { RW_BASE, RO_BASE + 0x1000u, 4u };
    cvm_t vm = { .ro_base = RO_BASE };
    const uint32_t choice = data[1] & 3u;
    vm.rw_base = choice < 3u ? bases[choice] : 0u - ((rw_size + 3u) & ~3u);
    if (rw_size == 0) vm.rw_base = RW_BASE;
    /* Mostly inside the code, sometimes just past it or misaligned. */
    vm.pc = RO_BASE + (data[2] | (uint32_t)data[3] << 8) % (code_size + 4u);

    for (int i = 1; i < 32; i++) {
        const uint32_t v = data[6 + i];
        switch (v >> 6) {
        case 0: vm.x[i] = v; break;
        case 1: vm.x[i] = vm.rw_base + (v & 63u) * 16u; break;
        case 2: vm.x[i] = RO_BASE + (v & 63u) * 2u; break;
        default: vm.x[i] = v * 0xfe01fe01u; break;
        }
    }
    check_slices(code, code_size, rw, rw_size, &vm, 2000, (data[4] | (uint32_t)data[5] << 8) + 1u);
    return 0;
}

#ifndef CARTVM_LIBFUZZER
/* Fields that decode, with everything else left to chance. */
static uint32_t likely_ins(uint32_t *s)
{
    static const uint32_t ops[] = { 0x03, 0x13, 0x13, 0x17, 0x23, 0x33, 0x33, 0x37, 0x63, 0x67, 0x6f };
    static const uint32_t f7[] = { 0x00, 0x01, 0x20, 0x00 };
    const uint32_t op = ops[rnd(s) % (sizeof ops / sizeof ops[0])];
    uint32_t ins = (rnd(s) & ~0x7fu) | op;
    switch (op) {
    case 0x03: ins &= 0x07ffbfffu; break;  /* short offset, f3 0-3 */
    case 0x23: ins &= 0x07ffbfffu; break;
    case 0x33: ins = (ins & 0x01ffffffu) | f7[rnd(s) % 4u] << 25; break;
    case 0x63: ins &= 0x01ffffffu; break;  /* short forward branch */
    case 0x67: ins &= 0x007f8fffu; break;
    case 0x6f: ins &= 0x03f00fffu; break;  /* short forward jump */
    default: break;
    }
    return ins;
}

int main(void)
{
    enum { INPUTS = 60000, HEAD = 38, WORDS = 64 };
    uint32_t s = 0x6d2b79f5u;
    for (int n = 0; n < INPUTS; n++) {
        uint8_t data[HEAD + WORDS * 4];
        const uint32_t size = HEAD + rnd(&s) % (WORDS * 4u + 1u);
        for (uint32_t i = 0; i < size; i++) data[i] = (uint8_t)(rnd(&s) >> 11);
        if (n % 4) {
            data[2] = data[3] = 0;
            for (uint32_t i = HEAD; i + 4u <= size; i += 4u) {
                const uint32_t ins = likely_ins(&s);
                memcpy(data + i, &ins, 4);
            }
        }
        LLVMFuzzerTestOneInput(data, size);
    }
    printf("fuzz: ok, %d inputs\n", INPUTS);
    return 0;
}
#endif
