/*
 * Ordinary C, compiled for both the host and the guest. Equal checksums mean
 * the compiler, libgcc's 64-bit helpers and cartvm agree on all of it.
 */
#include "workload.h"

static uint32_t next(uint32_t *s)
{
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s;
}

static uint32_t mix(uint32_t h, uint32_t v)
{
    h ^= v;
    return (h << 7 | h >> 25) * 0x01000193u;
}

static void sort(int32_t *v, int lo, int hi)
{
    while (lo < hi) {
        const int32_t pivot = v[lo + (hi - lo) / 2];
        int i = lo, j = hi;
        while (i <= j) {
            while (v[i] < pivot) i++;
            while (v[j] > pivot) j--;
            if (i <= j) {
                const int32_t t = v[i];
                v[i++] = v[j];
                v[j--] = t;
            }
        }
        if (j - lo < hi - i) { sort(v, lo, j); lo = i; }
        else { sort(v, i, hi); hi = j; }
    }
}

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xffffffffu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xedb88320u & (0u - (c & 1u)));
    }
    return ~c;
}

/* A tokenizer, the kind of work CartOS apps spend most instructions on. */
static uint32_t tokens(const char *s)
{
    uint32_t h = 0;
    while (*s) {
        if (*s == ' ' || *s == ',' || *s == ':') { s++; continue; }
        if (*s == '"') {
            uint32_t n = 0;
            for (s++; *s && *s != '"'; s++) n = n * 33u + (uint8_t)*s;
            if (*s) s++;
            h = mix(h, n);
        } else if ((*s >= '0' && *s <= '9') || *s == '-') {
            int32_t v = 0;
            const int neg = *s == '-';
            for (s += neg; *s >= '0' && *s <= '9'; s++) v = v * 10 + (*s - '0');
            h = mix(h, (uint32_t)(neg ? -v : v));
        } else {
            switch (*s++) {
            case '{': h = mix(h, 1); break;
            case '}': h = mix(h, 2); break;
            case '[': h = mix(h, 3); break;
            case ']': h = mix(h, 4); break;
            case 't': h = mix(h, 5); break;
            case 'f': h = mix(h, 6); break;
            case 'n': h = mix(h, 7); break;
            default: h = mix(h, 8); break;
            }
        }
    }
    return h;
}

static uint32_t arithmetic(uint32_t *s)
{
    static const uint32_t edge[] = { 0, 1, 2, 0x7fffffffu, 0x80000000u, 0x80000001u, 0xffffffffu };
    uint32_t h = 0;
    for (int i = 0; i < 300; i++) {
        const uint32_t a = i < 49 ? edge[i / 7] : next(s), b = i < 49 ? edge[i % 7] : next(s) >> i % 32;
        const int32_t sa = (int32_t)a, sb = (int32_t)b;
        const uint64_t wide = (uint64_t)a << 32 | b, d = (uint64_t)(b | 1u) << i % 30;
        h = mix(h, a * b);
        h = mix(h, (uint32_t)((uint64_t)((int64_t)sa * sb) >> 32));
        h = mix(h, (uint32_t)((uint64_t)((int64_t)sa * (int64_t)b) >> 32));
        h = mix(h, (uint32_t)((uint64_t)a * b >> 32));
        if (b) { h = mix(h, a / b); h = mix(h, a % b); }
        if (b && !(a == 0x80000000u && sb == -1)) {
            h = mix(h, (uint32_t)(sa / sb));
            h = mix(h, (uint32_t)(sa % sb));
        }
        h = mix(h, (uint32_t)(wide / d) ^ (uint32_t)(wide % d >> 32));
        h = mix(h, (uint32_t)(wide >> i % 64) ^ (uint32_t)(wide << i % 64 >> 32));
        h = mix(h, (uint32_t)(sa >> i % 32) + (uint32_t)(sa < sb) * 2u + (a < b));
    }
    return h;
}

uint32_t workload(void)
{
    static int32_t v[256];
    static uint8_t bytes[1024];
    uint32_t s = 0x12345678u, h = 0;

    for (int i = 0; i < 256; i++) v[i] = (int32_t)next(&s);
    sort(v, 0, 255);
    for (int i = 0; i < 256; i++) h = mix(h, (uint32_t)v[i]);

    for (uint32_t i = 0; i < sizeof bytes; i++) bytes[i] = (uint8_t)next(&s);
    h = mix(h, crc32(bytes, sizeof bytes));
    for (uint32_t i = 0; i + 4u <= 64u; i++) { /* every alignment */
        struct { uint32_t word; } copy;
        __builtin_memcpy(&copy, bytes + i, 4);
        h = mix(h, copy.word);
    }
    for (int i = 0; i < 20; i++)
        h = mix(h, tokens("{\"bookId\":\"3300045871\",\"chapters\":[{\"uid\":12,\"words\":4821,"
                          "\"paid\":false},{\"uid\":-7,\"words\":0,\"paid\":true,\"next\":null}]}"));
    return mix(h, arithmetic(&s));
}
