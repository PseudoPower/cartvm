/*
 * Run guest images built from ELF files, each a pair <name>.ro.bin and
 * <name>.rw.bin, until ecall 93, both uncut and in single steps.
 *
 *   run_image riscv <name>...      a0 must be 0; otherwise it is a case number
 *   run_image workload <name>...   a0 must equal the host's own checksum
 */
#include "test.h"
#include "guest/workload.h"

enum { RW_SIZE = 256 * 1024 };

static uint8_t *read_file(const char *name, const char *suffix, uint32_t capacity, uint32_t *size)
{
    char path[1024];
    CHECK(snprintf(path, sizeof path, "%s%s", name, suffix) < (int)sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        exit(1);
    }
    uint8_t *data = calloc(1, capacity);
    CHECK(data);
    *size = (uint32_t)fread(data, 1, capacity, f);
    CHECK(feof(f) && !ferror(f));
    fclose(f);
    return data;
}

static uint32_t run(const char *name, uint32_t slice, uint64_t *total)
{
    uint32_t ro_size, rw_size, used;
    uint8_t *ro = read_file(name, ".ro.bin", 1024 * 1024, &ro_size);
    uint8_t *rw = read_file(name, ".rw.bin", RW_SIZE + 1, &rw_size);
    cvm_t vm = {
        .pc = RO_BASE,
        .ro = ro, .ro_base = RO_BASE, .ro_size = ro_size,
        .rw = rw, .rw_base = RW_BASE, .rw_size = RW_SIZE,
    };
    cvm_stop_t stop;

    *total = 0;
    do {
        stop = cvm_run(&vm, slice, &used);
        *total += used;
    } while (stop == CVM_BUDGET && *total < 1000000000u);

    if (stop != CVM_ECALL || vm.x[17] != 93u) {
        fprintf(stderr, "%s: stop %d, fault %d at pc 0x%08x, address 0x%08x\n", name, (int)stop,
                (int)vm.fault, (unsigned)vm.pc, (unsigned)vm.fault_addr);
        exit(1);
    }
    free(ro);
    free(rw);
    return vm.x[10];
}

int main(int argc, char **argv)
{
    CHECK(argc >= 3);
    const bool riscv = strcmp(argv[1], "riscv") == 0;
    const uint32_t want = riscv ? 0 : workload();
    int failed = 0;

    for (int i = 2; i < argc; i++) {
        uint64_t whole, steps;
        const uint32_t got = run(argv[i], UINT32_MAX, &whole);
        const uint32_t again = run(argv[i], 1, &steps);
        const char *base = strrchr(argv[i], '/');
        CHECK(got == again && whole == steps);
        if (got != want) failed++;
        printf("%-4s %s, %llu instructions", got == want ? "ok" : "FAIL", base ? base + 1 : argv[i],
               (unsigned long long)whole);
        if (got != want) printf(riscv ? ", case %u" : ", checksum 0x%08x", (unsigned)got);
        putchar('\n');
    }
    return failed != 0;
}
