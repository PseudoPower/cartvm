/* Freestanding support, and the guest's main function. */
#include "workload.h"

#include <stddef.h>

/* The compiler may emit calls to these. */
void *memcpy(void *restrict d, const void *restrict s, size_t n);
void *memset(void *d, int c, size_t n);

void *memcpy(void *restrict d, const void *restrict s, size_t n)
{
    for (size_t i = 0; i < n; i++) ((uint8_t *)d)[i] = ((const uint8_t *)s)[i];
    return d;
}

void *memset(void *d, int c, size_t n)
{
    for (size_t i = 0; i < n; i++) ((uint8_t *)d)[i] = (uint8_t)c;
    return d;
}

uint32_t guest_main(void);

#ifndef CARTVM_NESTED
uint32_t guest_main(void) { return workload(); }
#else
/* cartvm running inside cartvm: the workload image is executed by a guest copy
 * of the interpreter. Returns the same checksum. */
#include "cartvm.h"

__asm__(".section .rodata\n.balign 4\n"
        "inner_ro: .incbin \"" CARTVM_NESTED ".ro.bin\"\ninner_ro_end:\n.balign 4\n"
        "inner_rw: .incbin \"" CARTVM_NESTED ".rw.bin\"\ninner_rw_end:\n.previous\n");
extern const uint8_t inner_ro[], inner_ro_end[], inner_rw[], inner_rw_end[];

uint32_t guest_main(void)
{
    static uint32_t rw[32 * 1024 / 4];
    static cvm_t vm;
    memcpy(rw, inner_rw, (size_t)(inner_rw_end - inner_rw));
    vm.ro = inner_ro;
    vm.ro_base = vm.pc = 0x10000000u;
    vm.ro_size = (uint32_t)(inner_ro_end - inner_ro);
    vm.rw = (uint8_t *)rw;
    vm.rw_base = 0x20000000u;
    vm.rw_size = sizeof rw;
    return cvm_run(&vm, UINT32_MAX, NULL) == CVM_ECALL && vm.x[17] == 93 ? vm.x[10] : 0;
}
#endif
