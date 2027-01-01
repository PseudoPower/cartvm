/* Segment limits, faults, budgets and the pointer functions. */
#include "test.h"

#define MAX_CODE 16

static uint32_t g_code[MAX_CODE];
static uint32_t g_data[16]; /* 64 bytes */

static cvm_t make(const uint32_t *code, uint32_t count)
{
    CHECK(count <= MAX_CODE);
    memcpy(g_code, code, count * 4u);
    for (uint32_t i = 0; i < 16; i++) g_data[i] = 0x80818283u + i * 0x04040404u;
    return (cvm_t){
        .pc = RO_BASE,
        .ro = (const uint8_t *)g_code, .ro_base = RO_BASE, .ro_size = count * 4u,
        .rw = (uint8_t *)g_data, .rw_base = RW_BASE, .rw_size = sizeof g_data,
    };
}

/* The instruction at pc must fault and leave everything else untouched. */
static void expect_fault(cvm_t *vm, cvm_fault_t fault, uint32_t addr)
{
    const cvm_t before = *vm;
    uint8_t data[sizeof g_data];
    uint32_t used = 99;
    memcpy(data, g_data, sizeof data);
    CHECK(cvm_run(vm, 1, &used) == CVM_FAULT);
    CHECK(used == 0);
    CHECK(vm->fault == fault && vm->fault_addr == addr);
    CHECK(vm->pc == before.pc);
    CHECK(memcmp(vm->x, before.x, sizeof vm->x) == 0);
    CHECK(memcmp(g_data, data, sizeof data) == 0);

    /* A fault is sticky, whatever the budget. */
    CHECK(cvm_run(vm, 0, &used) == CVM_FAULT && used == 0);
    CHECK(cvm_run(vm, 100, NULL) == CVM_FAULT);
    CHECK(vm->pc == before.pc && vm->fault == fault);
}

static void test_budget(void)
{
    const uint32_t code[] = { ADDI(1, 1, 1), ADDI(1, 1, 1), ECALL, ADDI(1, 1, 1), EBREAK };
    cvm_t vm = make(code, 5);
    uint32_t used = 99;

    CHECK(cvm_run(&vm, 0, &used) == CVM_BUDGET && used == 0);
    CHECK(vm.pc == RO_BASE && vm.x[1] == 0);

    CHECK(cvm_run(&vm, 1, &used) == CVM_BUDGET && used == 1 && vm.x[1] == 1);
    CHECK(vm.x[0] == 0);

    /* An ecall on the last permitted instruction is still reported. */
    CHECK(cvm_run(&vm, 2, &used) == CVM_ECALL && used == 2);
    CHECK(vm.pc == RO_BASE + 12u && vm.x[1] == 2);

    /* Exactly enough budget: the fault belongs to the next call. */
    CHECK(cvm_run(&vm, 1, &used) == CVM_BUDGET && used == 1 && vm.x[1] == 3);
    CHECK(cvm_run(&vm, 1, &used) == CVM_FAULT && used == 0);
    CHECK(vm.fault == CVM_FAULT_BREAK && vm.fault_addr == RO_BASE + 16u);

    /* The caller may recover explicitly. */
    vm.fault = CVM_FAULT_NONE;
    vm.pc = RO_BASE;
    CHECK(cvm_run(&vm, UINT32_MAX, &used) == CVM_ECALL && used == 3);
}

/* Every displacement and immediate, including the far ones compilers rarely
 * emit for small programs. */
static void test_immediates(void)
{
    uint32_t ins = 0;
    cvm_t vm = make(&ins, 1);
    const cvm_t start = vm;

#define STEP() do { vm = start; CHECK(cvm_run(&vm, 1, NULL) == CVM_BUDGET); } while (0)
    for (int32_t imm = -4096; imm < 4096; imm += 2) {
        g_code[0] = enc_b(imm, 0, 0, 0);
        STEP();
        CHECK(vm.pc == RO_BASE + (uint32_t)imm);
    }
    for (int32_t imm = -(1 << 20); imm < 1 << 20; imm += 2) {
        g_code[0] = enc_j(imm, 1);
        STEP();
        CHECK(vm.pc == RO_BASE + (uint32_t)imm && vm.x[1] == RO_BASE + 4u);
    }
    for (int32_t imm = -2048; imm < 2048; imm++) {
        g_code[0] = ADDI(1, 0, imm);
        STEP();
        CHECK(vm.x[1] == (uint32_t)imm);
        g_code[0] = JALR(0, 0, imm);
        STEP();
        CHECK(vm.pc == ((uint32_t)imm & ~1u));
        g_code[0] = enc_s(imm, 0, 5, 0);
        vm = start;
        vm.x[5] = RW_BASE + 2048u;
        CHECK(cvm_run(&vm, 1, NULL) == (imm < -1984 ? CVM_BUDGET : CVM_FAULT));
        if (vm.fault) CHECK(vm.fault_addr == RW_BASE + 2048u + (uint32_t)imm);
    }
    for (uint32_t hi = 0; hi < 1u << 20; hi++) {
        g_code[0] = LUI(1, hi << 12);
        STEP();
        CHECK(vm.x[1] == hi << 12);
        g_code[0] = hi << 12 | 1u << 7 | 0x17u; /* auipc */
        STEP();
        CHECK(vm.x[1] == RO_BASE + (hi << 12));
    }
#undef STEP

    /* The caller cannot make x0 nonzero. */
    g_code[0] = ADDI(1, 0, 1);
    vm = start;
    vm.x[0] = 7;
    CHECK(cvm_run(&vm, 1, NULL) == CVM_BUDGET && vm.x[1] == 1 && vm.x[0] == 0);
}

static void test_fetch(void)
{
    const uint32_t code[] = { JALR(1, 5, 0), NOP };
    const uint32_t bad[] = { 0, 4, RW_BASE, RO_BASE - 4u, RO_BASE + 8u, 0xfffffffcu };

    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        cvm_t vm = make(code, 2);
        vm.pc = bad[i];
        expect_fault(&vm, CVM_FAULT_FETCH, bad[i]);

        /* A jump there completes; its target faults. */
        vm = make(code, 2);
        vm.x[5] = bad[i] | 1u; /* jalr clears bit 0 */
        CHECK(cvm_run(&vm, 1, NULL) == CVM_BUDGET);
        CHECK(vm.pc == bad[i] && vm.x[1] == RO_BASE + 4u);
        expect_fault(&vm, CVM_FAULT_FETCH, bad[i]);
    }

    cvm_t vm = make(code, 2);
    vm.pc = RO_BASE + 1u;
    expect_fault(&vm, CVM_FAULT_FETCH, RO_BASE + 1u);

    /* Falling off the end. */
    vm = make(code, 2);
    vm.pc = RO_BASE + 4u;
    CHECK(cvm_run(&vm, 1, NULL) == CVM_BUDGET);
    expect_fault(&vm, CVM_FAULT_FETCH, RO_BASE + 8u);

    /* No code at all. */
    vm = make(code, 2);
    vm.ro = NULL;
    vm.ro_size = 0;
    expect_fault(&vm, CVM_FAULT_FETCH, RO_BASE);

#if CVM_ENABLE_RVC
    /* A 32-bit instruction cut short by the end of the segment. */
    for (uint32_t size = 5; size < 8; size++) {
        vm = make(code, 2);
        vm.ro_size = size;
        vm.pc = RO_BASE + 4u;
        expect_fault(&vm, CVM_FAULT_FETCH, RO_BASE + 4u);
    }

    /* Half an instruction at the end of an odd-sized segment. */
    const uint32_t c_nops = 0x00010001u;
    vm = make(&c_nops, 1);
    vm.ro_size = 3;
    CHECK(cvm_run(&vm, 1, NULL) == CVM_BUDGET);
    expect_fault(&vm, CVM_FAULT_FETCH, RO_BASE + 2u);

    /* A 32-bit instruction at an address that is only 2-byte aligned. */
    const uint32_t addi = ADDI(3, 0, 42);
    const uint32_t split[] = { addi << 16 | 0x0001u, 0x00010000u | addi >> 16 };
    vm = make(split, 2);
    CHECK(cvm_run(&vm, 3, NULL) == CVM_BUDGET);
    CHECK(vm.x[3] == 42 && vm.pc == RO_BASE + 8u);
#else
    vm = make(code, 2);
    vm.pc = RO_BASE + 2u;
    expect_fault(&vm, CVM_FAULT_FETCH, RO_BASE + 2u);

    const uint32_t c_nop = 0x00010001u;
    vm = make(&c_nop, 1);
    expect_fault(&vm, CVM_FAULT_ILLEGAL, RO_BASE);
#endif
}

static void test_data_access(void)
{
    static const struct { uint32_t f3, len; } loads[] = { {0, 1}, {1, 2}, {2, 4}, {4, 1}, {5, 2} };

    for (size_t i = 0; i < 5; i++) {
        const uint32_t f3 = loads[i].f3, len = loads[i].len;
        const uint32_t code[] = { enc_i(0, 5, f3, 6, 0x03), NOP, NOP, NOP };
        const struct { uint32_t base, size; } seg[] = { {RO_BASE, 16}, {RW_BASE, 64} };

        for (size_t s = 0; s < 2; s++) {
            const uint32_t base = seg[s].base, end = base + seg[s].size;
            /* Every offset, aligned or not, agrees with a byte-wise read. */
            for (uint32_t addr = base; addr <= end - len; addr++) {
                cvm_t vm = make(code, 4);
                const uint8_t *p = cvm_read_ptr(&vm, addr, len);
                uint32_t want = 0;
                CHECK(p);
                for (uint32_t b = 0; b < len; b++) want |= (uint32_t)p[b] << 8u * b;
                if (f3 == 0 && want & 0x80u) want |= 0xffffff00u;
                if (f3 == 1 && want & 0x8000u) want |= 0xffff0000u;
                vm.x[5] = addr;
                CHECK(cvm_run(&vm, 1, NULL) == CVM_BUDGET && vm.x[6] == want);
            }
            /* Straddling either end, or just past it. */
            for (uint32_t addr = end - len + 1u; addr <= end; addr++) {
                cvm_t vm = make(code, 4);
                vm.x[5] = addr;
                expect_fault(&vm, CVM_FAULT_LOAD, addr);
            }
            for (uint32_t addr = base - len; addr < base; addr++) {
                cvm_t vm = make(code, 4);
                vm.x[5] = addr;
                expect_fault(&vm, CVM_FAULT_LOAD, addr);
            }
        }
        /* Null, and a range that wraps around the address space. */
        const uint32_t bad[] = { 0, 1, 0xffffffffu, 0u - len };
        for (size_t b = 0; b < 4; b++) {
            cvm_t vm = make(code, 4);
            vm.x[5] = bad[b];
            expect_fault(&vm, CVM_FAULT_LOAD, bad[b]);
        }
    }

    for (uint32_t f3 = 0; f3 <= 2; f3++) {
        const uint32_t len = 1u << f3, value = 0xa1b2c3d4u;
        const uint32_t code[] = { enc_s(0, 6, 5, f3) };
        for (uint32_t off = 0; off <= 64u - len; off++) {
            cvm_t vm = make(code, 1);
            uint8_t want[64];
            memcpy(want, g_data, 64);
            for (uint32_t b = 0; b < len; b++) want[off + b] = (uint8_t)(value >> 8u * b);
            vm.x[5] = RW_BASE + off;
            vm.x[6] = value;
            CHECK(cvm_run(&vm, 1, NULL) == CVM_BUDGET);
            CHECK(memcmp(g_data, want, 64) == 0);
        }
        /* Includes the read-only segment: code can never be changed. */
        const uint32_t bad[] = { 0, RO_BASE, RW_BASE - 1u, RW_BASE + 65u - len,
                                 RW_BASE + 64u, 0xffffffffu, 0u - len };
        for (size_t b = 0; b < sizeof bad / sizeof bad[0]; b++) {
            cvm_t vm = make(code, 1);
            vm.x[5] = bad[b];
            vm.x[6] = value;
            expect_fault(&vm, CVM_FAULT_STORE, bad[b]);
        }
    }

    /* The offset is added modulo 2^32 before the check. */
    const uint32_t wrap[] = { enc_i(-4, 5, 2, 6, 0x03) };
    cvm_t vm = make(wrap, 1);
    vm.x[5] = 0;
    expect_fault(&vm, CVM_FAULT_LOAD, 0xfffffffcu);

    /* A load into x0 still checks its address. */
    const uint32_t to_x0[] = { enc_i(0, 5, 2, 0, 0x03) };
    vm = make(to_x0, 1);
    vm.x[5] = RW_BASE;
    CHECK(cvm_run(&vm, 1, NULL) == CVM_BUDGET && vm.x[0] == 0);
    vm = make(to_x0, 1);
    expect_fault(&vm, CVM_FAULT_LOAD, 0);
}

/* The stack sits at the bottom of the writable segment: recursion without end
 * must run into the hole below instead of overwriting data. */
static void test_stack_overflow(void)
{
    const uint32_t code[] = { ADDI(2, 2, -16), enc_s(12, 1, 2, 2), enc_j(-8, 1) };
    cvm_t vm = make(code, 3);
    uint32_t used = 0;
    vm.x[2] = RW_BASE + 32u;
    CHECK(cvm_run(&vm, 1000, &used) == CVM_FAULT);
    CHECK(vm.fault == CVM_FAULT_STORE && vm.fault_addr == RW_BASE - 4u);
    CHECK(used == 7);
    for (uint32_t i = 8; i < 16; i++) CHECK(g_data[i] == 0x80818283u + i * 0x04040404u);
}

static void test_illegal(void)
{
    static const uint32_t bad[] = {
        0xffffffffu, 0x0000001fu, 0x0000007fu,
        0x0000100fu,                   /* fence.i */
        0x30200073u, 0x10500073u,      /* mret, wfi */
        0xc0001073u, 0xc0002073u,      /* csrrw, rdcycle */
        0x000000f3u, 0x00008073u,      /* ecall with rd or rs1 set */
        0x0000202fu, 0x1000202fu,      /* amoadd.w, lr.w */
        0x00002007u, 0x00002027u, 0x00000053u, 0x00000043u, /* flw, fsw, fadd.s, fmadd.s */
        0x00003003u, 0x00006003u, 0x00007003u, /* ld, lwu, reserved load */
        0x00003023u, 0x00007023u,      /* sd, reserved store */
        0x00002063u, 0x00003063u,      /* reserved branches */
        0x00001067u,                   /* jalr with funct3 */
        0x02001013u, 0x02005013u, 0x42005013u, 0x80005013u, /* bad shift encodings */
        0x0000001bu, 0x0000003bu,      /* RV64 addiw, addw */
        0x40001033u, 0x40007033u, 0x04000033u, 0x80000033u, /* bad funct7 */
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        cvm_t vm = make(&bad[i], 1);
        expect_fault(&vm, CVM_FAULT_ILLEGAL, RO_BASE);
    }
    const uint32_t code[] = { EBREAK };
    cvm_t vm = make(code, 1);
    expect_fault(&vm, CVM_FAULT_BREAK, RO_BASE);

    /* All fence encodings with funct3 0 are no-ops. */
    const uint32_t fences[] = { 0x0ff0000fu, 0x8330000fu, 0x0100000fu, 0xffff8f8fu };
    for (size_t i = 0; i < 4; i++) {
        vm = make(&fences[i], 1);
        CHECK(cvm_run(&vm, 1, NULL) == CVM_BUDGET && vm.pc == RO_BASE + 4u);
        for (int r = 0; r < 32; r++) CHECK(vm.x[r] == 0);
    }
}

static void test_pointers(void)
{
    const uint32_t code[] = { NOP, NOP };
    const cvm_t vm = make(code, 2);

    CHECK(cvm_read_ptr(&vm, RO_BASE, 8) == g_code);
    CHECK(cvm_read_ptr(&vm, RW_BASE + 3u, 61) == (uint8_t *)g_data + 3);
    CHECK(cvm_write_ptr(&vm, RW_BASE, 64) == g_data);
    CHECK(cvm_write_ptr(&vm, RW_BASE + 63u, 1) == (uint8_t *)g_data + 63);

    CHECK(!cvm_write_ptr(&vm, RO_BASE, 1));
    CHECK(!cvm_read_ptr(&vm, 0, 1));
    CHECK(!cvm_read_ptr(&vm, RO_BASE, 9) && !cvm_read_ptr(&vm, RO_BASE - 1u, 2));
    CHECK(!cvm_read_ptr(&vm, RW_BASE + 64u, 1));
    /* A length chosen so that addr + len wraps back into the segment. */
    CHECK(!cvm_read_ptr(&vm, RW_BASE + 8u, 0xfffffffcu));
    CHECK(!cvm_write_ptr(&vm, RW_BASE + 8u, UINT32_MAX));
    CHECK(!cvm_write_ptr(&vm, RW_BASE - 8u, 16));

    /* An empty range never yields a pointer, wherever it is. */
    const uint32_t anywhere[] = { 0, RO_BASE, RO_BASE + 8u, RW_BASE, RW_BASE + 64u, RW_BASE + 65u };
    for (size_t i = 0; i < sizeof anywhere / sizeof anywhere[0]; i++)
        CHECK(!cvm_read_ptr(&vm, anywhere[i], 0) && !cvm_write_ptr(&vm, anywhere[i], 0));

    /* A segment that ends exactly at the top of the address space: address 0
     * follows it, and must stay unmapped. */
    cvm_t top = vm;
    top.rw_base = 0u - 64u;
    CHECK(cvm_write_ptr(&top, 0u - 4u, 4) == (uint8_t *)g_data + 60);
    for (uint32_t len = 0; len < 3; len++)
        CHECK(!cvm_read_ptr(&top, 0, len) && !cvm_write_ptr(&top, 0, len));
    CHECK(!cvm_write_ptr(&top, 0u - 4u, 5) && !cvm_write_ptr(&top, 0u - 1u, 2));

    /* Empty segments, with and without a host pointer. */
    cvm_t empty = vm;
    empty.ro_size = empty.rw_size = 0;
    for (int i = 0; i < 2; i++) {
        for (uint32_t len = 0; len < 2; len++) {
            CHECK(!cvm_read_ptr(&empty, RO_BASE, len) && !cvm_read_ptr(&empty, RW_BASE, len));
            CHECK(!cvm_write_ptr(&empty, RW_BASE, len));
        }
        empty.ro = empty.rw = NULL;
    }
}

int main(void)
{
    test_budget();
    test_immediates();
    test_fetch();
    test_data_access();
    test_stack_overflow();
    test_illegal();
    test_pointers();
    puts("unit: ok");
    return 0;
}
