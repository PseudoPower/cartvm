#ifndef CARTVM_H
#define CARTVM_H

/*
 * cartvm: an embeddable RV32IMC interpreter.
 *
 * All state lives in cvm_t and the writable segment. The library keeps no
 * globals, allocates nothing, never reads a clock and never calls back.
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 0 drops compressed instructions: they then fault, and every instruction
 * address must be 4-byte aligned. Library and users must agree on it. */
#ifndef CVM_ENABLE_RVC
#define CVM_ENABLE_RVC 1
#endif

typedef enum {
    CVM_BUDGET, /* max_insns used up; call again to continue */
    CVM_ECALL,  /* stopped after an ecall; pc is at the next instruction */
    CVM_FAULT   /* cannot continue; see fault and fault_addr */
} cvm_stop_t;

typedef enum {
    CVM_FAULT_NONE,
    CVM_FAULT_FETCH,
    CVM_FAULT_LOAD,
    CVM_FAULT_STORE,
    CVM_FAULT_ILLEGAL, /* undefined or unsupported instruction */
    CVM_FAULT_BREAK    /* ebreak */
} cvm_fault_t;

/*
 * The caller zeroes this, fills in both segments and sets pc and registers.
 * It may change x[] and pc whenever cvm_run is not running.
 *
 * ro, rw, ro_base and rw_base must be multiples of 4. The segments must not
 * overlap or extend past address 0xffffffff. A segment may be empty.
 * Every other guest address is unmapped.
 */
typedef struct {
    uint32_t       x[32]; /* x[0] is forced to 0 */
    uint32_t       pc;
    const uint8_t *ro; /* code and constants: fetch and load */
    uint32_t       ro_base, ro_size;
    uint8_t       *rw; /* stack and data: load and store, never fetch */
    uint32_t       rw_base, rw_size;
    cvm_fault_t    fault;
    uint32_t       fault_addr; /* target of the fetch, load or store; else pc */
} cvm_t;

/*
 * Execute at most max_insns instructions.
 *
 * *used (optional) receives the number completed. An ecall counts as one; a
 * faulting instruction does not count, changes no register or memory, and
 * leaves pc on itself. A jump to a bad address completes, and the fetch at its
 * target faults.
 *
 * Splitting a run into any sequence of smaller ones gives the same registers,
 * memory and instruction total. After a fault, every further call returns
 * CVM_FAULT until the caller clears fault.
 */
cvm_stop_t cvm_run(cvm_t *vm, uint32_t max_insns, uint32_t *used);

/*
 * Translate a guest range to host memory, or return NULL unless all of it lies
 * in one segment. Only the writable segment yields a writable pointer. The
 * result has no particular alignment.
 *
 * An empty range has no memory to point to, so len 0 always returns NULL.
 * Callers that accept empty buffers must test for that first, and must not
 * reject the address: one past the end of a segment is valid there in C.
 */
const void *cvm_read_ptr(const cvm_t *vm, uint32_t addr, uint32_t len);
void       *cvm_write_ptr(const cvm_t *vm, uint32_t addr, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* CARTVM_H */
