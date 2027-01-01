#include "test.h"

typedef struct {
    cvm_t      vm;
    uint8_t   *rw;
    cvm_stop_t stop;
    uint32_t   total;
    uint32_t   ecalls;
} result_t;

static uint8_t *dup_bytes(const uint8_t *src, uint32_t size)
{
    uint8_t *p = malloc(size ? size : 1u);
    CHECK(p);
    if (size) memcpy(p, src, size);
    return p;
}

/* slice: 0 = as much as possible, 1 = single steps, 2 = random lengths. */
static result_t run(const uint8_t *ro, const uint8_t *rw, uint32_t rw_size,
                    const cvm_t *init, uint32_t max_insns, int slice, uint32_t seed)
{
    result_t r = { .vm = *init };
    r.rw = dup_bytes(rw, rw_size);
    r.vm.ro = ro;
    r.vm.rw = r.rw;
    r.vm.rw_size = rw_size;

    for (;;) {
        const uint32_t left = max_insns - r.total;
        uint32_t n = slice == 0 ? left : slice == 1 ? 1u : rnd(&seed) % 40u;
        uint32_t used = UINT32_MAX;
        if (n > left) n = left;
        r.stop = cvm_run(&r.vm, n, &used);
        CHECK(used <= n);
        CHECK(r.stop == CVM_FAULT || r.vm.fault == CVM_FAULT_NONE);
        r.total += used;
        if (r.stop == CVM_FAULT) {
            CHECK(r.vm.fault != CVM_FAULT_NONE);
            break;
        }
        if (r.stop == CVM_ECALL) {
            CHECK(used > 0);
            r.ecalls++;
            r.vm.x[10] = r.vm.x[10] * 31u + r.vm.x[17] + r.ecalls;
        } else {
            CHECK(used == n);
        }
        if (r.total == max_insns) break;
    }
    return r;
}

void check_slices(const uint8_t *ro, uint32_t ro_size, const uint8_t *rw, uint32_t rw_size,
                  const cvm_t *init, uint32_t max_insns, uint32_t seed)
{
    uint8_t *code = dup_bytes(ro, ro_size);
    cvm_t start = *init;
    start.ro_size = ro_size;

    const result_t whole = run(code, rw, rw_size, &start, max_insns, 0, seed);
    for (int slice = 1; slice <= 2; slice++) {
        const result_t cut = run(code, rw, rw_size, &start, max_insns, slice, seed);
        /* An uncut run may see the fault that follows its last instruction
         * only if budget is left, so both stop in the same way. */
        CHECK(cut.stop == whole.stop);
        CHECK(cut.total == whole.total);
        CHECK(cut.ecalls == whole.ecalls);
        CHECK(cut.vm.pc == whole.vm.pc);
        CHECK(cut.vm.fault == whole.vm.fault);
        CHECK(cut.vm.fault_addr == whole.vm.fault_addr);
        CHECK(memcmp(cut.vm.x, whole.vm.x, sizeof cut.vm.x) == 0);
        CHECK(rw_size == 0 || memcmp(cut.rw, whole.rw, rw_size) == 0);
        free(cut.rw);
    }
    CHECK(ro_size == 0 || memcmp(code, ro, ro_size) == 0);
    free(whole.rw);
    free(code);
}
