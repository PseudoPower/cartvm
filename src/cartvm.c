#include "cartvm.h"

#include <stddef.h>

#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "cartvm supports little-endian hosts only"
#endif

/* Arithmetic right shift of a 32-bit pattern. */
#define ASR(v, n) ((uint32_t)((int32_t)(v) >> (n)))

/* True if [off, off + len) lies in a segment of `size` bytes. An address below
 * the segment wraps to a large off, so one comparison covers both ends. */
static inline bool in_range(uint32_t off, uint32_t size, uint32_t len)
{
    return off <= size && len <= size - off;
}

/* Word access is split by host alignment so that the common case compiles to
 * one instruction on targets without unaligned access. */
static inline uint32_t get32(const uint8_t *p)
{
    uint32_t v;
    if (((uintptr_t)p & 3u) == 0) __builtin_memcpy(&v, __builtin_assume_aligned(p, 4), 4);
    else __builtin_memcpy(&v, p, 4);
    return v;
}

/* Instruction addresses and both code bases are at least 2-byte aligned. */
static inline uint32_t fetch16(const uint8_t *p)
{
    uint16_t v;
    __builtin_memcpy(&v, __builtin_assume_aligned(p, 2), 2);
    return v;
}

static inline uint32_t get16(const uint8_t *p)
{
    uint16_t v;
    if (((uintptr_t)p & 1u) == 0) __builtin_memcpy(&v, __builtin_assume_aligned(p, 2), 2);
    else __builtin_memcpy(&v, p, 2);
    return v;
}

static inline void put32(uint8_t *p, uint32_t v)
{
    if (((uintptr_t)p & 3u) == 0) __builtin_memcpy(__builtin_assume_aligned(p, 4), &v, 4);
    else __builtin_memcpy(p, &v, 4);
}

static inline void put16(uint8_t *p, uint32_t v)
{
    const uint16_t h = (uint16_t)v;
    if (((uintptr_t)p & 1u) == 0) __builtin_memcpy(__builtin_assume_aligned(p, 2), &h, 2);
    else __builtin_memcpy(p, &h, 2);
}

/* For accesses of at least one byte, so an empty segment never matches. */
static inline const uint8_t *load_at(const cvm_t *vm, uint32_t addr, uint32_t len)
{
    uint32_t off = addr - vm->rw_base;
    if (in_range(off, vm->rw_size, len)) return vm->rw + off;
    off = addr - vm->ro_base;
    if (in_range(off, vm->ro_size, len)) return vm->ro + off;
    return NULL;
}

static inline uint8_t *store_at(const cvm_t *vm, uint32_t addr, uint32_t len)
{
    const uint32_t off = addr - vm->rw_base;
    return in_range(off, vm->rw_size, len) ? vm->rw + off : NULL;
}

const void *cvm_read_ptr(const cvm_t *vm, uint32_t addr, uint32_t len)
{
    const void *p = cvm_write_ptr(vm, addr, len);
    if (p) return p;
    const uint32_t off = addr - vm->ro_base;
    return vm->ro && in_range(off, vm->ro_size, len) ? vm->ro + off : NULL;
}

void *cvm_write_ptr(const cvm_t *vm, uint32_t addr, uint32_t len)
{
    return vm->rw ? store_at(vm, addr, len) : NULL;
}

static uint32_t mul_div(uint32_t op, uint32_t a, uint32_t b)
{
    const int32_t sa = (int32_t)a, sb = (int32_t)b;
    const bool overflow = a == 0x80000000u && b == 0xffffffffu;
    switch (op) {
    case 0: return a * b;
    case 1: return (uint32_t)((uint64_t)((int64_t)sa * sb) >> 32);
    case 2: return (uint32_t)((uint64_t)((int64_t)sa * (int64_t)b) >> 32);
    case 3: return (uint32_t)(((uint64_t)a * b) >> 32);
    case 4: return b == 0 ? 0xffffffffu : overflow ? a : (uint32_t)(sa / sb);
    case 5: return b == 0 ? 0xffffffffu : a / b;
    case 6: return b == 0 ? a : overflow ? 0 : (uint32_t)(sa % sb);
    default: return b == 0 ? a : a % b;
    }
}

cvm_stop_t cvm_run(cvm_t *vm, uint32_t max_insns, uint32_t *used)
{
    uint32_t *const x = vm->x;
    const uint8_t *const ro = vm->ro;
    const uint32_t ro_base = vm->ro_base;
    uint32_t pc = vm->pc;
    uint32_t left = max_insns;
    uint32_t addr = 0; /* faulting address */
    cvm_fault_t fault = CVM_FAULT_NONE;
    cvm_stop_t stop = CVM_BUDGET;

#if CVM_ENABLE_RVC
    const uint32_t code_size = vm->ro_size & ~1u;
    const uint32_t align_mask = 1u;
#else
    const uint32_t code_size = vm->ro_size & ~3u;
    const uint32_t align_mask = 3u;
#endif

    if (used) *used = 0;
    if (vm->fault != CVM_FAULT_NONE) return CVM_FAULT;
    x[0] = 0;

    for (; left != 0; left--) {
        const uint32_t off = pc - ro_base;
        uint32_t next, rd, value, ins;

        if (off >= code_size || (pc & align_mask)) goto fetch_fault;
        ins = fetch16(ro + off);

        if ((ins & 3u) != 3u) {
#if CVM_ENABLE_RVC
            /* rd/rs1 in full and rs2; the 3-bit forms select x8-x15. */
            const uint32_t r1 = (ins >> 7) & 31u, r2 = (ins >> 2) & 31u;
            const uint32_t p1 = 8u + (r1 & 7u), p2 = 8u + (r2 & 7u);
            const uint32_t imm6 = (ASR(ins << 19, 26) & ~31u) | r2;
            const uint8_t *src;
            uint8_t *dst;

            next = pc + 2u;
            switch ((ins & 3u) << 3 | ins >> 13) {
            case 000: /* c.addi4spn; an all-zero halfword lands here too */
                value = (ins >> 7 & 0x30u) | (ins >> 1 & 0x3c0u) |
                        (ins >> 4 & 0x4u) | (ins >> 2 & 0x8u);
                if (value == 0) goto illegal;
                rd = p2;
                value += x[2];
                break;
            case 002: /* c.lw */
                addr = x[p1] + ((ins >> 7 & 0x38u) | (ins >> 4 & 0x4u) | (ins << 1 & 0x40u));
                if (!(src = load_at(vm, addr, 4))) goto load_fault;
                rd = p2;
                value = get32(src);
                break;
            case 006: /* c.sw */
                addr = x[p1] + ((ins >> 7 & 0x38u) | (ins >> 4 & 0x4u) | (ins << 1 & 0x40u));
                if (!(dst = store_at(vm, addr, 4))) goto store_fault;
                put32(dst, x[p2]);
                pc = next;
                continue;
            case 010: /* c.addi, c.nop */
                rd = r1;
                value = x[r1] + imm6;
                break;
            case 011: /* c.jal */
            case 015: /* c.j */
                addr = pc + ((ASR(ins << 19, 20) & ~0x7ffu) | (ins >> 7 & 0x10u) |
                             (ins >> 1 & 0x300u) | (ins << 2 & 0x400u) |
                             (ins >> 1 & 0x40u) | (ins << 1 & 0x80u) |
                             (ins >> 2 & 0xeu) | (ins << 3 & 0x20u));
                if (ins >> 15 == 0) x[1] = next;
                pc = addr;
                continue;
            case 012: /* c.li */
                rd = r1;
                value = imm6;
                break;
            case 013: /* c.addi16sp, c.lui */
                if (imm6 == 0) goto illegal;
                rd = r1;
                if (r1 == 2u)
                    value = x[2] + ((ASR(ins << 19, 22) & ~0x1ffu) | (ins >> 2 & 0x10u) |
                                    (ins << 1 & 0x40u) | (ins << 4 & 0x180u) |
                                    (ins << 3 & 0x20u));
                else
                    value = imm6 << 12;
                break;
            case 014:
                rd = p1;
                switch (ins >> 10 & 3u) {
                case 0: /* c.srli */
                    if (ins & 0x1000u) goto illegal;
                    value = x[p1] >> r2;
                    break;
                case 1: /* c.srai */
                    if (ins & 0x1000u) goto illegal;
                    value = ASR(x[p1], r2);
                    break;
                case 2: /* c.andi */
                    value = x[p1] & imm6;
                    break;
                default:
                    if (ins & 0x1000u) goto illegal;
                    switch (ins >> 5 & 3u) {
                    case 0: value = x[p1] - x[p2]; break;
                    case 1: value = x[p1] ^ x[p2]; break;
                    case 2: value = x[p1] | x[p2]; break;
                    default: value = x[p1] & x[p2]; break;
                    }
                    break;
                }
                break;
            case 016: /* c.beqz */
            case 017: /* c.bnez */
                if ((x[p1] == 0) == ((ins & 0x2000u) == 0))
                    next = pc + ((ASR(ins << 19, 23) & ~0xffu) | (ins >> 7 & 0x18u) |
                                 (ins << 1 & 0xc0u) | (ins >> 2 & 0x6u) |
                                 (ins << 3 & 0x20u));
                pc = next;
                continue;
            case 020: /* c.slli */
                if (ins & 0x1000u) goto illegal;
                rd = r1;
                value = x[r1] << r2;
                break;
            case 022: /* c.lwsp */
                if (r1 == 0) goto illegal;
                addr = x[2] + ((ins >> 7 & 0x20u) | (ins >> 2 & 0x1cu) | (ins << 4 & 0xc0u));
                if (!(src = load_at(vm, addr, 4))) goto load_fault;
                rd = r1;
                value = get32(src);
                break;
            case 024:
                if (r2 != 0) { /* c.mv, c.add */
                    rd = r1;
                    value = x[r2] + (ins & 0x1000u ? x[r1] : 0);
                    break;
                }
                if (r1 == 0) {
                    if (ins & 0x1000u) goto breakpoint;
                    goto illegal;
                }
                addr = x[r1] & ~1u; /* read before c.jalr writes ra */
                if (ins & 0x1000u) x[1] = next;
                pc = addr;
                continue;
            case 026: /* c.swsp */
                addr = x[2] + ((ins >> 7 & 0x3cu) | (ins >> 1 & 0xc0u));
                if (!(dst = store_at(vm, addr, 4))) goto store_fault;
                put32(dst, x[r2]);
                pc = next;
                continue;
            default: /* floating point and reserved */
                goto illegal;
            }
#else
            goto illegal;
#endif
        } else {
            if (code_size - off < 4u) goto fetch_fault;
            ins |= fetch16(ro + off + 2u) << 16;

            const uint32_t a = x[ins >> 15 & 31u];
            const uint32_t rs2 = ins >> 20 & 31u;
            const uint32_t f3 = ins >> 12 & 7u;

            rd = ins >> 7 & 31u;
            next = pc + 4u;
            switch (ins >> 2 & 31u) {
            case 0x00: { /* load */
                const uint8_t *src;
                addr = a + ASR(ins, 20);
                if (f3 == 3u || f3 > 5u) goto illegal;
                if (!(src = load_at(vm, addr, 1u << (f3 & 3u)))) goto load_fault;
                switch (f3) {
                case 0: value = (uint32_t)(int32_t)(int8_t)*src; break;
                case 1: value = (uint32_t)(int32_t)(int16_t)get16(src); break;
                case 2: value = get32(src); break;
                case 4: value = *src; break;
                default: value = get16(src); break;
                }
                break;
            }
            case 0x08: { /* store */
                uint8_t *dst;
                addr = a + ((ASR(ins, 20) & ~31u) | rd);
                if (f3 > 2u) goto illegal;
                if (!(dst = store_at(vm, addr, 1u << f3))) goto store_fault;
                value = x[rs2];
                if (f3 == 2u) put32(dst, value);
                else if (f3 == 1u) put16(dst, value);
                else *dst = (uint8_t)value;
                pc = next;
                continue;
            }
            case 0x03: /* fence, and reserved fences; fence.i is unsupported */
                if (f3 != 0) goto illegal;
                pc = next;
                continue;
            case 0x04: { /* register-immediate */
                const uint32_t imm = ASR(ins, 20);
                switch (f3) {
                case 0: value = a + imm; break;
                case 1:
                    if (ins >> 25) goto illegal;
                    value = a << rs2;
                    break;
                case 2: value = (int32_t)a < (int32_t)imm; break;
                case 3: value = a < imm; break;
                case 4: value = a ^ imm; break;
                case 5:
                    if (ins >> 25 == 0) value = a >> rs2;
                    else if (ins >> 25 == 0x20u) value = ASR(a, rs2);
                    else goto illegal;
                    break;
                case 6: value = a | imm; break;
                default: value = a & imm; break;
                }
                break;
            }
            case 0x05: /* auipc */
                value = pc + (ins & 0xfffff000u);
                break;
            case 0x0d: /* lui */
                value = ins & 0xfffff000u;
                break;
            case 0x0c: { /* register-register */
                const uint32_t b = x[rs2], f7 = ins >> 25;
                if (f7 == 1u) {
                    value = mul_div(f3, a, b);
                    break;
                }
                if (f7 == 0x20u) {
                    if (f3 == 0) value = a - b;
                    else if (f3 == 5u) value = ASR(a, b & 31u);
                    else goto illegal;
                    break;
                }
                if (f7 != 0) goto illegal;
                switch (f3) {
                case 0: value = a + b; break;
                case 1: value = a << (b & 31u); break;
                case 2: value = (int32_t)a < (int32_t)b; break;
                case 3: value = a < b; break;
                case 4: value = a ^ b; break;
                case 5: value = a >> (b & 31u); break;
                case 6: value = a | b; break;
                default: value = a & b; break;
                }
                break;
            }
            case 0x18: { /* branch */
                const uint32_t b = x[rs2];
                bool taken;
                switch (f3 >> 1) {
                case 0: taken = a == b; break;
                case 2: taken = (int32_t)a < (int32_t)b; break;
                case 3: taken = a < b; break;
                default: goto illegal;
                }
                if (taken != (f3 & 1u))
                    next = pc + ((ASR(ins, 19) & ~0xfffu) | (ins << 4 & 0x800u) |
                                 (ins >> 20 & 0x7e0u) | (ins >> 7 & 0x1eu));
                pc = next;
                continue;
            }
            case 0x19: /* jalr */
                if (f3 != 0) goto illegal;
                value = next;
                next = (a + ASR(ins, 20)) & ~1u;
                break;
            case 0x1b: /* jal */
                value = next;
                next = pc + ((ASR(ins, 11) & ~0xfffffu) | (ins & 0xff000u) |
                             (ins >> 9 & 0x800u) | (ins >> 20 & 0x7feu));
                break;
            case 0x1c: /* system */
                if (ins == 0x00100073u) goto breakpoint;
                if (ins != 0x00000073u) goto illegal;
                pc = next;
                left--;
                stop = CVM_ECALL;
                goto out;
            default:
                goto illegal;
            }
        }

        x[rd] = value;
        x[0] = 0;
        pc = next;
    }
    goto out;

fetch_fault:
    fault = CVM_FAULT_FETCH;
    addr = pc;
    goto faulted;
load_fault:
    fault = CVM_FAULT_LOAD;
    goto faulted;
store_fault:
    fault = CVM_FAULT_STORE;
    goto faulted;
illegal:
    fault = CVM_FAULT_ILLEGAL;
    addr = pc;
    goto faulted;
breakpoint:
    fault = CVM_FAULT_BREAK;
    addr = pc;
faulted:
    vm->fault = fault;
    vm->fault_addr = addr;
    stop = CVM_FAULT;
out:
    vm->pc = pc;
    if (used) *used = max_insns - left;
    return stop;
}
