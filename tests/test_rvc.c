/* Every 16-bit encoding behaves like the 32-bit instruction it stands for. */
#include "expand.h"

enum { RW_SIZE = 4096 };

static uint32_t g_rw[2][RW_SIZE / 4];

static cvm_t run_one(uint32_t ins, const uint32_t *regs, int slot, cvm_stop_t *stop, uint32_t *used)
{
    static uint32_t code[2][4];
    for (uint32_t i = 0; i < RW_SIZE / 4; i++) g_rw[slot][i] = i * 0x9e3779b9u;
    code[slot][0] = ins;
    cvm_t vm = {
        .pc = RO_BASE,
        .ro = (const uint8_t *)code[slot], .ro_base = RO_BASE, .ro_size = 16,
        .rw = (uint8_t *)g_rw[slot], .rw_base = RW_BASE, .rw_size = RW_SIZE,
    };
    memcpy(vm.x, regs, sizeof vm.x);
    *stop = cvm_run(&vm, 1, used);
    return vm;
}

int main(void)
{
    uint32_t seed = 0x2545f491u, legal = 0;

    for (uint32_t h = 0; h < 0x10000u; h++) {
        if ((h & 3u) == 3u) continue;
        const uint32_t full = expand(h);
        legal += full != 0;

        for (int round = 0; round < 6; round++) {
            uint32_t regs[32] = {0};
            for (int i = 1; i < 32; i++) {
                switch (round % 3) {
                case 0: regs[i] = RW_BASE + rnd(&seed) % RW_SIZE; break; /* valid pointers */
                case 1: regs[i] = rnd(&seed); break;
                default: regs[i] = rnd(&seed) % 3u - 1u; break;          /* -1, 0, 1 */
                }
            }
            cvm_stop_t cs, fs;
            uint32_t cu, fu;
            const cvm_t c = run_one(h, regs, 0, &cs, &cu);
            /* 0 is itself an illegal instruction, so it covers that case. */
            const cvm_t f = run_one(full, regs, 1, &fs, &fu);

            CHECK(cs == fs && cu == fu);
            CHECK(c.fault == f.fault && c.fault_addr == f.fault_addr);
            CHECK(full != 0 || c.fault == CVM_FAULT_ILLEGAL);
            CHECK(memcmp(g_rw[0], g_rw[1], RW_SIZE) == 0);

            /* Only fall-through and link addresses differ, by 2. */
            const uint32_t op = full & 0x7fu;
            const bool links = (op == 0x6fu || op == 0x67u) && (full >> 7 & 31u) == 1u;
            for (uint32_t r = 0; r < 32; r++) {
                const uint32_t want = links && r == 1 ? RO_BASE + 2u : f.x[r];
                CHECK(c.x[r] == want);
            }
            const bool jumps = op == 0x6fu || op == 0x63u || op == 0x67u;
            if (f.pc != RO_BASE + 4u) CHECK(c.pc == f.pc); /* jumped or faulted */
            else CHECK(c.pc == RO_BASE + 2u || (jumps && c.pc == RO_BASE + 4u));
        }
    }
    printf("rvc: ok, %u legal encodings\n", (unsigned)legal);
    return 0;
}
